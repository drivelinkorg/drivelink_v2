// The state of one run: what its events and its end mean for the panel. The panel itself is behind `View`.

import { ContractError, parseEvent, targetOf } from './contract.ts';
import type { CaseResultEvent, PlanEvent, QuestionEvent, RunEvent } from './contract.ts';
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

const RECOVER_ADVICE = 'If it left a board changed, Recover restores it.';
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
  /** The boards that the run works on: a phase or a case of theirs came, and not yet their end. */
  private readonly open = new Set<string>();
  /** The exit code that the last event gave. */
  private endCode: number | undefined;
  /** Why this extension can't follow the run any more. */
  private lost: string | undefined;
  /** An error that no board's end has explained yet. */
  private lastError: string | undefined;
  private readonly confirmed: ReadonlySet<string> | undefined;

  /** `ids`: the cases that were asked for. `confirmed`: the wired ones among them that the user's yes covers, if there was one. */
  constructor(ids: Iterable<string>, view: View, client: Client, confirmed?: ReadonlySet<string>) {
    this.view = view;
    this.client = client;
    this.confirmed = confirmed;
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
      this.lost = error instanceof ContractError ? error.message : `The panel can't follow this run: ${String(error)}`;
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
      this.view.alert(`The hardware run has ended, but the panel couldn't follow it. ${RECOVER_ADVICE}`, true);
    } else if (this.open.size > 0 || ending.code !== this.endCode) {
      // A crash in the runner still sends `end`: only the board without its own end, or the exit code, tells.
      const code = ending.code === null ? '' : ` (exit code ${ending.code})`;
      this.lastError = [`hil.py broke off${code}.`, this.lastError ?? ending.errors.trim()].filter(Boolean).join('\n');
      this.view.output(`ERROR ${this.lastError}`);
      this.view.alert(`The hardware run broke off${code}. Its output has the reason. ${RECOVER_ADVICE}`, true);
    }
    this.settle([...this.waiting.keys()], this.cut && this.lastError === undefined);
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
        this.checkConfirmed(event);
        break;
      case 'question':
        void this.ask(event);
        break;
      case 'question-closed':
        this.cut ||= event.choice === 'skip' && this.question?.kind !== 'attended';
        this.question = undefined;
        break;
      case 'case-start':
        this.open.add(targetOf(event.case));
        this.view.started(event.case);
        this.view.output(event.case + (event.attempt > 1 ? ` (attempt ${event.attempt})` : ''), event.case);
        break;
      case 'case-result':
        this.result(event);
        break;
      case 'phase':
        this.open.add(event.target);
        this.view.output(event.text);
        break;
      case 'note':
        this.view.output(event.text);
        break;
      case 'error':
        if (!event.text.startsWith('stdin: ')) { // about a line of this extension, not about the run
          this.lastError = event.text;
        }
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
        this.open.delete(event.target);
        break;
      case 'end':
        this.endCode = event.code;
        break;
    }
  }

  /** The user's yes is for the cases that its dialog counted. The list may have changed since. */
  private checkConfirmed(event: PlanEvent): void {
    const others = event.cases.filter(({ id, wired, reasons }) => wired && reasons.length === 0 && this.confirmed?.has(id) === false);
    if (others.length > 0) {
      this.view.alert('The run is being stopped: it has cases that drive pins, and the question about the wiring did not count '
        + `them. Run it again. ${others.map(({ id }) => id).join(', ')}`, false);
      this.stop();
    }
  }

  private async ask(question: QuestionEvent): Promise<void> {
    this.question = question;
    const over = (): boolean => this.question !== question || this.stopping;
    await Promise.resolve(); // the lines that came with this one may close it
    if (over()) {
      return;
    }
    const answer = await this.view.ask(question).catch(() => undefined);
    if (over()) {
      if (answer !== undefined) {
        this.view.output(`"${answer}" came too late: the run went on without an answer to "${question.text}"`);
      }
      return;
    }
    const choice = answer ?? closingChoice(question);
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
      } else if (this.endCode !== undefined && !this.planned.has(id) && this.lastError === undefined) {
        this.skip(id, 'Not run: the runner left it out, as for a board that is not connected. Its notes say why.');
      } else {
        this.waiting.delete(id);
        this.view.bad('errored', id, { message: this.lastError ?? 'The run ended without a result of this case.', file: null, line: null });
      }
    }
  }
}
