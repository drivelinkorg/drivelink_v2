// What tools/hil.py writes: `list --json`, and the events of `run --events` (host/test/hil/README.md).

export const LIST_VERSION = 2;
export const EVENTS_VERSION = 1;

/** Output of the runner that this extension can't read. The message says what to do. */
export class ContractError extends Error {}

export interface LastRun {
  verdict: string;
  date: string;
  commit: string;
  dirty: boolean;
  /** How many commits HEAD is ahead of it; null for a commit that this checkout doesn't have. */
  behind: number | null;
}

export interface Case {
  /** `TARGET NODE@IMAGE`, which `run --ids` takes. */
  id: string;
  node: string;
  image: string;
  group: string;
  wired: boolean;
  attended: boolean;
  /** From the repository root, with `/`. */
  file: string;
  /** From 1. */
  line: number;
  typical_s: number | null;
  last: LastRun | null;
  /** Only `everything` and the board run it, not its group (hw_tests T8). Missing: false. */
  full_only?: boolean;
}

export interface Group {
  name: string;
  holds: string;
}

export interface Target {
  target: string;
  title: string;
  groups: Group[];
  cases: Case[];
}

export interface List {
  targets: Target[];
  notes: string[];
}

export interface PlannedCase {
  id: string;
  wired: boolean;
  attended: boolean;
  /** Why it won't run; empty when it does. */
  reasons: string[];
}

export interface PlanEvent {
  event: 'plan';
  cases: PlannedCase[];
}

/** What a dialog shows of a harness before the user confirms its wiring (hw_tests/D-90). */
export interface Harness {
  harness: string;
  lines: { board: string; pin: string; role: string; to: string }[];
  /** The harnesses whose confirmation a yes takes back. */
  withdraws: string[];
  hours: number;
}

export interface QuestionEvent {
  event: 'question';
  id: number;
  kind: string;
  text: string;
  choices: string[];
  case: string | null;
  /** Of the kind `wiring` only. */
  harness: Harness | null;
}

export interface QuestionClosedEvent {
  event: 'question-closed';
  id: number;
  choice: string | null;
}

export interface PhaseEvent {
  event: 'phase';
  target: string;
  text: string;
}

export interface CaseStartEvent {
  event: 'case-start';
  case: string;
  attempt: number;
}

export interface CaseResultEvent {
  event: 'case-result';
  case: string;
  attempt: number;
  verdict: 'pass' | 'fail' | 'error' | 'deferred' | 'stopped';
  final: boolean;
  duration_s: number;
  message: string | null;
  file: string | null;
  line: number | null;
}

export interface TextEvent {
  event: 'note' | 'error';
  text: string;
}

export interface RunEndEvent {
  event: 'run-end';
  target: string;
  verdict: string;
  report: string;
  /** null: the run never touched the board. */
  restored: boolean | null;
  stopped: { reason: string; phase: string } | null;
}

export interface EndEvent {
  event: 'end';
  code: number;
}

export type RunEvent = PlanEvent | QuestionEvent | QuestionClosedEvent | PhaseEvent | CaseStartEvent | CaseResultEvent
  | TextEvent | RunEndEvent | EndEvent;

const ADVICE = 'The extension and tools/hil.py come from different commits. Run "Developer: Reload Window", which loads '
  + 'the extension of this checkout. If that changes nothing, .vscode/extensions/drivelink-tests has to follow the runner.';

function parsed(text: string, what: string): Record<string, unknown> {
  let value: unknown;
  try {
    value = JSON.parse(text);
  } catch {
    value = null;
  }
  if (typeof value !== 'object' || value === null || Array.isArray(value)) {
    throw new ContractError(`${what} is no JSON object: ${text.slice(0, 200)}`);
  }
  return value as Record<string, unknown>;
}

export function parseList(text: string): List {
  const list = parsed(text, 'The output of hil.py list --json');
  if (list.version !== LIST_VERSION) {
    throw new ContractError(`hil.py list --json has version ${list.version}, and the panel reads version `
      + `${LIST_VERSION}. ${ADVICE}`);
  }
  return list as unknown as List;
}

/** One line of a run. An event that this extension doesn't know passes: only `v` says that a reader would break. */
export function parseEvent(line: string): RunEvent {
  const event = parsed(line, 'A line of the run');
  if (event.v !== EVENTS_VERSION) {
    throw new ContractError(`The events of hil.py run have version ${event.v}, and the panel reads version `
      + `${EVENTS_VERSION}. ${ADVICE}`);
  }
  return event as unknown as RunEvent;
}

/** The board of a case ID. */
export function targetOf(id: string): string {
  return id.slice(0, id.indexOf(' '));
}
