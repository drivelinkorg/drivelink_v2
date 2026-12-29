// What a click starts: its cases and the command. What may run stays the runner's decision.

import { targetOf } from './contract.ts';
import type { Case } from './contract.ts';
import { casesOf } from './tree.ts';
import type { Node } from './tree.ts';

export interface Selection {
  cases: Case[];
  /** Cases of a picked group that only `everything` runs. */
  left: Case[];
  /** The attended case that the user picked, itself and alone. */
  attended: Case | undefined;
}

/**
 * The cases of a click. Without `include` it is Run All.
 *
 * VS Code also puts a case into `include` that nobody picked: the only one in its group for Run All, all that a filter
 * shows, the failed ones for "Rerun Failed Tests". So an attended case counts as picked only when it is all there is.
 */
export function select(boards: Node[], include: Node[] | undefined, exclude: Node[] = []): Selection {
  const excluded = new Set(exclude.map((node) => node.id));
  const cases = new Map<string, Case>();
  const left = new Map<string, Case>();
  const walk = (node: Node, everything: boolean): void => {
    if (excluded.has(node.id)) {
      return;
    }
    if (node.case) {
      (node.case.full_only && !everything ? left : cases).set(node.id, node.case);
    }
    node.children.forEach((child) => walk(child, everything || node.kind === 'board'));
  };
  (include ?? boards).forEach((node) => walk(node, node.kind !== 'group'));
  const only = include?.length === 1 ? include[0]?.case : undefined;
  return {
    cases: [...cases.values()],
    left: [...left.values()].filter((found) => !cases.has(found.id)),
    attended: only?.attended ? only : undefined,
  };
}

/** What a button selected: the runner did, and an attended case among them wasn't picked. */
export function selectionOf(boards: Node[]): Selection {
  return { cases: boards.flatMap(casesOf), left: [], attended: undefined };
}

/** The buttons that let the runner select the cases, with its arguments for that. */
export const BUTTONS = {
  changed: ['all', '--changed', '--worktree'],
  failed: ['all', '--failed'],
  everything: ['all', 'everything'],
} as const;

export type Button = keyof typeof BUTTONS;

export function listArguments(button?: Button): string[] {
  return ['list', ...(button ? BUTTONS[button] : []), '--json'];
}

/**
 * The arguments of `hil.py run`, after the user's yes to a picked attended case. `idsFile` holds the IDs of the cases. For
 * a button the runner selects them itself, again.
 */
export function runArguments({ cases, attended }: Selection, idsFile: string, button?: Button, long = false): string[] {
  const targets = new Set(cases.map((found) => targetOf(found.id)));
  const selected = button ? BUTTONS[button] : [targets.size === 1 ? [...targets].join() : 'all', '--ids', idsFile];
  return ['run', ...selected, '--events', '--client', 'vscode', ...(attended ? ['--attended'] : []), ...(long ? ['--long'] : [])];
}

export interface Command {
  program: string;
  args: string[];
}

/**
 * `tools/hil.py` in the bench environment, from the repository root.
 *
 * `devenv.py` in between matters on Windows: Node ends its direct child when the extension host ends. The runner is that
 * child's child. It lives on, sees its stdin close, and restores the board.
 */
export function command(args: string[], platform: NodeJS.Platform = process.platform): Command {
  const python = platform === 'linux' ? 'python3' : 'python';
  return { program: python, args: ['tools/devenv.py', 'bench', '--', python, 'tools/hil.py', ...args] };
}
