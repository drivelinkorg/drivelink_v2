// What the tests share: the recordings of the runner's own tests, and a view that keeps what a run shows.

import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import { parseList } from '../src/contract.ts';
import type { Case, List, QuestionEvent } from '../src/contract.ts';
import type { Failure, View } from '../src/run.ts';
import { tree } from '../src/tree.ts';
import type { Node } from '../src/tree.ts';

export const ROOT = join(import.meta.dirname, '..', '..', '..', '..');
const RECORDINGS = join(ROOT, 'tools', 'tests', 'hil');
export const LIST_TEXT = readFileSync(join(RECORDINGS, 'list.json'), 'utf8');
export const EVENTS_TEXT = readFileSync(join(RECORDINGS, 'events.jsonl'), 'utf8');

/** The recorded list, with these cases marked as full-only, as T8 will. */
export function list(...fullOnly: string[]): List {
  const found = parseList(LIST_TEXT);
  found.targets.flatMap((target) => target.cases).filter((held) => fullOnly.includes(held.id)).forEach((held) => {
    held.full_only = true;
  });
  return found;
}

export function allCases(found: List): Case[] {
  return found.targets.flatMap((target) => target.cases);
}

export function find(nodes: Node[], id: string): Node {
  const all = (node: Node): Node[] => [node, ...node.children.flatMap(all)];
  const node = nodes.flatMap(all).find((held) => held.id === id);
  if (!node) {
    throw new Error(`no node ${id}`);
  }
  return node;
}

export function boards(...fullOnly: string[]): Node[] {
  return tree(list(...fullOnly));
}

/** Keeps every call as [name, ...arguments], without undefined at the end. */
export class Recorder implements View {
  readonly calls: unknown[][] = [];
  /** What a question gets. */
  answer: (question: QuestionEvent) => Promise<string | undefined> = async (question) => question.choices[0];

  private keep(...call: unknown[]): void {
    this.calls.push(call.at(-1) === undefined ? call.slice(0, -1) : call);
  }

  enqueued(id: string): void { this.keep('enqueued', id); }
  started(id: string): void { this.keep('started', id); }
  passed(id: string, seconds: number): void { this.keep('passed', id, seconds); }
  bad(state: string, id: string, failure: Failure, seconds?: number): void { this.keep(state, id, failure, seconds); }
  skipped(id: string): void { this.keep('skipped', id); }
  output(text: string, id?: string): void { this.keep('output', text, id); }
  alert(text: string, recover: boolean): void { this.keep('alert', text, recover); }

  ask(question: QuestionEvent): Promise<string | undefined> {
    this.keep('ask', question.id);
    return this.answer(question);
  }

  /** The calls that give a case its state, without the output. */
  states(): unknown[][] {
    return this.calls.filter(([name]) => !['output', 'alert', 'ask'].includes(name as string));
  }

  of(name: string): unknown[][] {
    return this.calls.filter((call) => call[0] === name);
  }

  /** All output, or that of one case. */
  text(id?: string): string {
    return this.of('output').filter((call) => id === undefined || call[2] === id).map((call) => call[1]).join('\n');
  }
}
