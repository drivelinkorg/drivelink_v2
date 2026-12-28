// The panel's tree, from `hil.py list --json`: board, group, case (hw_tests/D-93).

import type { Case, LastRun, List } from './contract.ts';

export const GENERIC = 'generic';

export interface Node {
  /** Of a case, its ID in the list. */
  id: string;
  kind: 'board' | 'group' | 'case';
  label: string;
  description: string;
  tags: string[];
  children: Node[];
  /** Set for a case only. */
  case?: Case;
}

/** Python's rounding: a half goes to the even number. */
function round(value: number): number {
  const down = Math.floor(value);
  return value - down === 0.5 ? down + down % 2 : Math.round(value);
}

/** The words of `hil.py list` (tools/hilrun/listing.py). */
export function duration(seconds: number): string {
  return seconds < 90 ? `${round(seconds)} s` : `${round(seconds / 60)} min`;
}

function age(last: LastRun): string {
  const back = last.behind === null ? ', not in this checkout' : last.behind ? `, ${last.behind} commits back` : '';
  return `${last.date} at ${last.commit.slice(0, 8)}${last.dirty ? '+' : ''}${back}`;
}

function caseNode(found: Case): Node {
  const tags = [...(found.wired ? ['wired'] : []), ...(found.attended ? ['attended'] : [])];
  const words = [
    ...tags,
    ...(found.full_only ? ['only in everything'] : []),
    ...(found.typical_s === null ? [] : [duration(found.typical_s)]),
    found.last ? `${found.last.verdict} ${age(found.last)}` : 'never ran',
  ];
  return {
    id: found.id, kind: 'case', label: found.node.slice(found.node.indexOf('::') + 2), description: words.join(' · '),
    tags, children: [], case: found,
  };
}

/** A node for each board. Each case is in it once: under its group, or on the generic image in a node of its own. */
export function tree(list: List): Node[] {
  return list.targets.map(({ target, title, groups, cases }) => {
    const group = (name: string, label: string, holds: string, held: Case[]): Node => ({
      id: `${target} ${name}`, kind: 'group', label, description: holds, tags: [], children: held.map(caseNode),
    });
    const children = groups
      .map(({ name, holds }) => group(name, name, holds, cases.filter((found) => found.group === name && found.image !== GENERIC)));
    children.push(group(`@${GENERIC}`, 'generic image', 'The cases of the normal image, on the generic S3 image',
      cases.filter((found) => found.image === GENERIC)));
    return {
      id: target, kind: 'board', label: target, description: title, tags: [],
      children: children.filter((node) => node.children.length > 0),
    };
  });
}

export function casesOf(node: Node): Case[] {
  return node.case ? [node.case] : node.children.flatMap(casesOf);
}
