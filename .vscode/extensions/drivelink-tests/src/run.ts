// The state of one run: what its events and its end mean for the panel. The panel itself is behind `View`.

import { ContractError, parseEvent, targetOf } from './contract.ts';
import type { CaseResultEvent, QuestionEvent, RunEvent } from './contract.ts';
import { duration } from './tree.ts';

export interface Failure {
  message: string;
  /** From the repository root. */
  file: string | null;
  /** From 1. */
  line: number | null;
}

/** What the panel can show. A case ID that isn't in its tree gives output only. */
export interface View {
  enqueued(id: string): void;
  started(id: string): void;
  passed(id: string, seconds: number): void;
  bad(state: 'failed' | 'errored', id: string, failure: Failure, seconds?: number): void;
  skipped(id: string): void;
  /** Lines of output, of a case or of the run. */
  output(text: string, id?: string): void;
  /** Tell the user now. With `recover`, offer that too. */
  alert(text: string, recover: boolean): void;
  /** Show a question. Resolves to the choice, or to undefined when the dialog was closed. */
  ask(question: QuestionEvent): Promise<string | undefined>;
}

/** The runner's stdin. */
export interface Client {
  send(line: object): void;
  /** Close it, which is a stop in every version. */
  close(): void;
}

/** How the process ended. */
export interface Ending {
  code: number | null;
  /** The end of its stderr, or why it didn't start. */
  errors: string;
}

export const STOPPING = 'Stopping: the board is being restored.';

/** What closing the dialog of a question means: an answer, or undefined for a stop of the run. */
export function closingChoice(question: QuestionEvent): string | undefined {
  return question.kind !== 'attended' && question.choices.includes('skip') ? 'skip' : undefined;
}

export class Run {
  private readonly view: View;
  private readonly client: Client;
  /** The cases without a final result, with the first failure of one that waits for its rerun. */
  private readonly waiting = new Map<string, Failure | undefined>();
  private readonly planned = new Set<string>();
  private question: QuestionEvent | undefined;
  private stopping = false;
  /** Whether a stop or a "skip" explains cases without a result. */
  private cut = false;
  private ended = false;
  /** Why this extension can't follow the run any more. */
  private lost: string | undefined;
  private lastError: string | undefined;

  /** `ids`: the cases that were asked for. */
  constructor(ids: Iterable<string>, view: View, client: Client) {
    this.view = view;
    this.client = client;
    for (const id of ids) {
      this.waiting.set(id, undefined);
    }
  }

  /** The user's stop. The run goes on until its board is restored. */
  stop(): void {
    if (!this.stopping) {
      this.stopping = this.cut = true;
      this.view.output(STOPPING);
      this.client.send({ stop: true });
    }
  }

  /** One line of the runner's stdout. */
  line(text: string): void {
    if (this.lost !== undefined) {
      return;
    }
    try {
      this.take(parseEvent(text));
    } catch (error) {
      if (!(error instanceof ContractError)) {
        throw error;
      }
      this.lost = error.message;
      this.view.output(`ERROR ${this.lost}`);
      this.view.alert(this.lost, false);
      this.stop();
      this.client.close();
    }
  }

  /** The runner has ended: every case gets a result. */
  finish(ending: Ending): void {
    if (this.lost !== undefined) {
      this.lastError = this.lost;
    } else if (!this.ended) {
      const code = ending.code === null ? '' : ` (exit code ${ending.code})`;
      this.lastError = [`hil.py ended without its last event${code}.`, ending.errors.trim()].filter(Boolean).join('\n');
      this.view.output(`ERROR ${this.lastError}`);
      this.view.alert(`The hardware run broke off${code}. Its output has the reason. `
        + 'If it left a board changed, Recover restores it.', true);
    }
    this.settle([...this.waiting.keys()], this.ended && this.cut);
  }

  private take(event: RunEvent): void {
    switch (event.event) {
      case 'plan':
        for (const { id, reasons } of event.cases) {
          this.planned.add(id);
          if (reasons.length > 0) {
            this.skip(id, `Not run: ${reasons.join('; ')}`);
          } else {
            this.waiting.set(id, undefined);
            this.view.enqueued(id);
          }
        }
        break;
      case 'question':
        void this.ask(event);
        break;
      case 'question-closed':
        this.cut ||= event.choice === 'skip' && this.question?.kind !== 'attended';
        this.question = undefined;
        break;
      case 'case-start':
        this.view.started(event.case);
        this.view.output(event.case + (event.attempt > 1 ? ` (attempt ${event.attempt})` : ''), event.case);
        break;
      case 'case-result':
        this.result(event);
        break;
      case 'phase':
      case 'note':
        this.view.output(event.text);
        break;
      case 'error':
        this.lastError = event.text;
        this.view.output(`ERROR ${event.text}`);
        break;
      case 'run-end':
        this.view.output(`${event.target}: ${event.verdict}, ${event.report}`);
        if (event.restored === false) {
          this.view.alert(`${event.target}: the board wasn't restored. ${event.report}`, true);
        }
        this.cut ||= event.stopped !== null;
        this.settle([...this.waiting.keys()].filter((id) => targetOf(id) === event.target), event.stopped !== null);
        this.lastError = undefined;
        break;
      case 'end':
        this.ended = true;
        break;
    }
  }

  private async ask(question: QuestionEvent): Promise<void> {
    this.question = question;
    const choice = await this.view.ask(question).catch(() => undefined) ?? closingChoice(question);
    if (this.question !== question || this.stopping) {
      return; // the run went on without the answer
    }
    if (choice === undefined) {
      this.stop();
    } else {
      this.client.send({ answer: question.id, choice });
    }
  }

  private result(event: CaseResultEvent): void {
    const id = event.case;
    const first = this.waiting.get(id);
    const failure = { message: event.message ?? event.verdict, file: event.file, line: event.line };
    const place = event.file === null ? '' : ` (${event.file}:${event.line})`;
    this.view.output(`${event.verdict}, ${duration(event.duration_s)}`
      + (event.message === null ? '' : `: ${event.message}${place}`), id);
    if (!event.final) {
      this.waiting.set(id, failure);
      return;
    }
    if (event.verdict === 'deferred' || event.verdict === 'stopped') {
      this.settle([id], true); // after a first failure, that stands
      return;
    }
    this.waiting.delete(id);
    if (event.verdict === 'pass') {
      if (first) {
        this.view.output(`Passed in the rerun. It failed first: ${first.message}`, id);
      }
      this.view.passed(id, event.duration_s);
    } else {
      this.view.bad(event.verdict === 'fail' ? 'failed' : 'errored', id, failure, event.duration_s);
    }
  }

  private skip(id: string, reason: string): void {
    this.waiting.delete(id);
    this.view.output(reason, id);
    this.view.skipped(id);
  }

  /** Give cases without a final result one: `calm` when it's no surprise that they have none. */
  private settle(ids: string[], calm: boolean): void {
    for (const id of ids) {
      const first = this.waiting.get(id);
      if (first) {
        this.waiting.delete(id);
        this.view.output('Its rerun has no result, so the first failure stands.', id);
        this.view.bad('failed', id, first);
      } else if (calm) {
        this.skip(id, 'Not run to its end: the run was stopped or skipped.');
      } else if (this.ended && !this.planned.has(id) && this.lastError === undefined) {
        this.skip(id, 'Not run: the runner left it out, as for a board that is not connected. Its notes say why.');
      } else {
        this.waiting.delete(id);
        this.view.bad('errored', id, { message: this.lastError ?? 'The run ended without a result of this case.', file: null, line: null });
      }
    }
  }
}
