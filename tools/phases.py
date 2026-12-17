#!/usr/bin/env python3
"""Phase state of the initiatives under plans/, derived from their PRs.

    python tools/phases.py list                          # initiatives and their state
    python tools/phases.py status <initiative>           # each phase's state and the next phase
    python tools/phases.py status <initiative> --offline # from status.md alone
    python tools/phases.py sync <initiative> [--write]   # mark merged rows, fill in PR links

An initiative is a folder plans/<name>/ with a workflow.md whose front matter
names its branch prefix, base and state (docs/agent-workflow.md). Its
status.md holds the phase table. A phase's PR is found by the links in its
row, or else by its branch <branch_prefix>-phase-<id>. Rows already marked
merged or paused are trusted and not looked up. Standard library only; GitHub
is read with the gh CLI.
"""
import argparse
from dataclasses import dataclass, field
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PR_LINK = re.compile(r'\[[^\]]*\]\((https://github\.com/[^)\s]+/pull/(\d+))\)')
DONE = ('merged', 'closed')


@dataclass
class Initiative:
    folder: str
    path: Path
    settings: dict

    @property
    def name(self):
        return self.settings.get('name', self.folder)

    @property
    def branch_prefix(self):
        return self.settings.get('branch_prefix', self.folder)

    @property
    def state(self):
        return self.settings.get('state', 'active')


@dataclass
class Row:
    line: int                 # index into the status.md lines
    cells: list               # the cells as written, stripped
    columns: dict             # column name (lowercase) -> cell index
    prs: list = field(default_factory=list)   # [(number, url)] linked in the row
    derived: str = ''
    found: list = field(default_factory=list)  # PR dicts from gh

    def get(self, column):
        index = self.columns.get(column)
        return self.cells[index] if index is not None and index < len(self.cells) else ''

    def set(self, column, value):
        self.cells[self.columns[column]] = value

    @property
    def phase(self):
        return re.sub(r'[`*]', '', self.get('phase')).strip()

    @property
    def state(self):
        return self.get('state').strip().lower()

    @property
    def depends(self):
        text = re.sub(r'[`*]', '', self.get('depends on'))
        return [token for token in re.split(r'[,\s]+', text) if token and token not in ('-', '—', 'and')]


def front_matter(text):
    """The flat key: value pairs between the leading --- lines."""
    lines = text.splitlines()
    if not lines or lines[0].strip() != '---':
        return {}
    settings = {}
    for line in lines[1:]:
        if line.strip() == '---':
            return settings
        key, sep, value = line.partition(':')
        if sep and key.strip() and not line.startswith((' ', '\t', '#')):
            settings[key.strip()] = value.strip().strip('"\'')
    raise ValueError('workflow.md front matter has no closing ---')


def discover(root=ROOT):
    found = []
    for workflow in sorted((root / 'plans').glob('*/workflow.md')):
        settings = front_matter(workflow.read_text(encoding='utf-8'))
        found.append(Initiative(workflow.parent.name, workflow.parent, settings))
    return found


def find(name, root=ROOT):
    initiatives = discover(root)
    for initiative in initiatives:
        if name in (initiative.folder, initiative.branch_prefix):
            return initiative
    known = ', '.join(i.folder for i in initiatives) or 'none'
    raise SystemExit(f'no initiative {name!r} with a workflow.md under plans/ (known: {known})')


def split_cells(line):
    cells = re.split(r'(?<!\\)\|', line.strip())
    return [cell.strip() for cell in cells[1:-1]]


def parse_status(text):
    """The rows of the first table whose header has Phase and State columns."""
    lines = text.splitlines()
    rows = []
    columns = None
    for index, line in enumerate(lines):
        if not line.lstrip().startswith('|'):
            if rows:
                break
            columns = None
            continue
        cells = split_cells(line)
        if columns is None:
            names = [cell.lower() for cell in cells]
            if 'phase' in names and 'state' in names:
                columns = {name: i for i, name in enumerate(names)}
            continue
        if all(re.fullmatch(r':?-+:?', cell) for cell in cells if cell):
            continue
        row = Row(index, cells, columns)
        row.prs = [(int(number), url) for url, number in PR_LINK.findall(row.get('pr'))]
        rows.append(row)
    if columns is None:
        raise ValueError('status.md has no table with Phase and State columns')
    return lines, rows


def gh(*args):
    done = subprocess.run(['gh', *args], capture_output=True, text=True, cwd=ROOT)
    if done.returncode != 0:
        raise RuntimeError(f'gh {" ".join(args)} failed: {done.stderr.strip()}')
    return json.loads(done.stdout or 'null')


FIELDS = 'number,state,isDraft,url,mergedAt,baseRefName'


def lookup(row, initiative, run=gh):
    """The PRs of one row: its links, or else the ones from its branch."""
    if row.prs:
        return [run('pr', 'view', str(number), '--json', FIELDS) for number, _ in row.prs]
    branch = f'{initiative.branch_prefix}-phase-{row.phase.lower()}'
    return run('pr', 'list', '--head', branch, '--state', 'all', '--json', FIELDS) or []


def pr_state(pr):
    state = pr['state'].upper()
    if state == 'MERGED':
        return 'merged'
    if state == 'CLOSED':
        return 'closed'
    return 'draft' if pr.get('isDraft') else 'ready'


def derive(rows, initiative, offline=False, run=gh):
    """Fill in each row's derived state."""
    for row in rows:
        if row.state.startswith('merged'):
            row.derived = 'merged'
        elif row.state.startswith('paused'):
            row.derived = 'paused'
        elif offline:
            row.derived = row.state or 'planned'
        else:
            row.found = lookup(row, initiative, run)
            states = [pr_state(pr) for pr in row.found]
            open_states = [s for s in states if s not in DONE]
            if open_states:
                row.derived = 'draft' if 'draft' in open_states else 'ready'
            elif 'merged' in states:
                row.derived = 'merged'
            elif states:
                row.derived = 'closed' if row.state != 'in progress' else 'in progress'
            else:
                row.derived = row.state or 'planned'
    return rows


def other_state(root):
    """Resolve '<initiative>:<id>' from that initiative's status.md text, or None."""
    def resolve(dep):
        folder, _, phase = dep.partition(':')
        status = root / 'plans' / folder / 'status.md'
        if not phase or not status.is_file():
            return None
        _, rows = parse_status(status.read_text(encoding='utf-8'))
        for row in rows:
            if row.phase.lower() == phase.lower():
                return 'merged' if row.state.startswith('merged') else row.state or 'planned'
        return None
    return resolve


def next_phases(rows, resolve=None):
    """Rows not yet done whose dependencies have all merged, and unknown dependencies.

    A dependency in another initiative is written '<initiative>:<id>'; resolve
    gives its state from that initiative's status.md text.
    """
    by_id = {row.phase.lower(): row for row in rows}
    ready, unknown = [], set()
    for row in rows:
        if row.derived in ('merged', 'paused', 'closed'):
            continue
        blocked = False
        for dep in row.depends:
            target = by_id.get(dep.lower())
            state = target.derived if target else (resolve(dep) if resolve else None)
            if state is None:
                unknown.add(dep)
            elif state != 'merged':
                blocked = True
        if not blocked:
            ready.append(row)
    return ready, sorted(unknown)


def sync(lines, rows):
    """Rows whose PR merged become merged, with their links. Returns the changed rows."""
    changed = []
    for row in rows:
        if row.derived != 'merged' or row.state.startswith('merged'):
            continue
        row.set('state', 'merged')
        if 'pr' in row.columns and not row.prs and row.found:
            row.set('pr', ', '.join(f'[#{pr["number"]}]({pr["url"]})' for pr in row.found if pr_state(pr) == 'merged'))
        lines[row.line] = '| ' + ' | '.join(row.cells) + ' |'
        changed.append(row)
    return changed


def load(initiative, offline=False, run=gh):
    status = initiative.path / 'status.md'
    text = status.read_text(encoding='utf-8')
    lines, rows = parse_status(text)
    derive(rows, initiative, offline=offline, run=run)
    return status, text, lines, rows


def print_status(initiative, rows, resolve=None):
    print(f'{initiative.name} ({initiative.folder}): {initiative.state}, base {initiative.settings.get("base", "main")}')
    width = max((len(row.phase) for row in rows), default=5)
    for row in rows:
        links = ', '.join(f'#{pr["number"]}' for pr in row.found) or ', '.join(f'#{n}' for n, _ in row.prs)
        print(f'  {row.phase:<{width}}  {row.derived:<11}  {links}')
    ready, unknown = next_phases(rows, resolve)
    started = [row for row in ready if row.derived in ('in progress', 'draft', 'ready')]
    waiting = [row for row in ready if row not in started]
    if initiative.state != 'active':
        print(f'Initiative is {initiative.state}.')
    if started:
        print('Started: ' + ', '.join(f'{row.phase} ({row.derived})' for row in started))
    if waiting:
        print('Next: ' + ', '.join(row.phase for row in waiting))
    elif not started:
        print('Next: none (every phase is merged, paused, or waits for one that is not merged)')
    if unknown:
        print('Dependencies not in this table (check by hand): ' + ', '.join(unknown))


def main(argv=None, root=ROOT, run=gh):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('list', help='initiatives and their state')
    status = commands.add_parser('status', help="each phase's state and the next phase")
    status.add_argument('initiative')
    status.add_argument('--offline', action='store_true', help='use status.md alone')
    status.add_argument('--json', action='store_true', help='print JSON')
    sync_cmd = commands.add_parser('sync', help='mark merged rows and fill in PR links')
    sync_cmd.add_argument('initiative')
    sync_cmd.add_argument('--write', action='store_true', help='write status.md (default: print the changes)')
    args = parser.parse_args(argv)

    if args.command == 'list':
        for initiative in discover(root):
            _, rows = parse_status((initiative.path / 'status.md').read_text(encoding='utf-8'))
            merged = sum(row.state.startswith('merged') for row in rows)
            print(f'{initiative.folder:<24} {initiative.state:<9} base {initiative.settings.get("base", "main"):<16} '
                  f'{merged}/{len(rows)} rows merged  {initiative.name}')
        return 0

    initiative = find(args.initiative, root)
    if args.command == 'status':
        _, _, _, rows = load(initiative, offline=args.offline, run=run)
        if args.json:
            ready, unknown = next_phases(rows, other_state(root))
            print(json.dumps({'initiative': initiative.folder, 'state': initiative.state,
                              'phases': [{'phase': r.phase, 'state': r.derived, 'depends': r.depends,
                                          'prs': [pr['number'] for pr in r.found] or [n for n, _ in r.prs]}
                                         for r in rows],
                              'next': [r.phase for r in ready], 'unknown_dependencies': unknown}, indent=2))
        else:
            print_status(initiative, rows, other_state(root))
        return 0

    path, text, lines, rows = load(initiative, run=run)
    changed = sync(lines, rows)
    for row in changed:
        print(f'{row.phase}: merged {row.get("pr")}')
    if not changed:
        print('status.md is up to date')
    elif args.write:
        eol = '\r\n' if '\r\n' in text else '\n'
        path.write_text(eol.join(lines) + (eol if text.endswith('\n') else ''), encoding='utf-8', newline='')
        print(f'wrote {path.relative_to(root)}')
    else:
        print('dry run: pass --write to change status.md')
    return 0


if __name__ == '__main__':
    sys.exit(main())
