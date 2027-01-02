#!/usr/bin/env python3
"""Validate decision logs and citations, or generate the local decision index.

Read legacy and initiative-wide logs from `plans/*/decisions.md` and
`docs/decisions/*.md`, and phase logs from `plans/*/decisions/<phase>.md`
and `docs/decisions/*/<phase>.md`. See docs/agent-workflow.md for the format.
"""

from __future__ import annotations

import argparse
import posixpath
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

import agent_docs
from genlib import driver
import phases

ROOT = Path(__file__).resolve().parents[1]
INDEX_DIR = 'docs/decisions'
INDEX = f'{INDEX_DIR}/index.generated.md'
COMMAND = 'python tools/decisions.py'

LEGACY_ID = r'D-\d+[a-z]?'
PHASE = r'[A-Z]+[0-9]*[a-z]?'
PHASE_ID = rf'D-{PHASE}-[1-9][0-9]*'
ROW_ID = re.compile(rf'{LEGACY_ID}|{PHASE_ID}')
QUALIFIED = re.compile(rf'(?<![\w/.-])([a-z][a-z0-9_]*)/({ROW_ID.pattern})(?![\w-]|\.\d)')
BARE_ID = re.compile(rf'(?<![\w-])(?:{ROW_ID.pattern})(?![\w-]|\.\d)')
ISO_DATES = re.compile(r'\d{4}-\d{2}-\d{2}(?: and \d{4}-\d{2}-\d{2})*')
SUPERSEDED = re.compile(r'superseded( in part| partly)? by (D-\d+[a-z]?(?:(?:,\s*|,?\s+and\s+)D-\d+[a-z]?)*)',
                        re.IGNORECASE)
PARTLY = re.compile(r'\b(in part|in the part|partly)\b', re.IGNORECASE)
REPLACES = re.compile(rf'(?:^|[.!?]\s+)(?i:(Partly )?Supersedes )({ROW_ID.pattern})(?![\w-]|\.\d)')
TABLE_RULE = re.compile(r':?-+:?')
INLINE_LINK = re.compile(r'(\[([^\]]*)\]\()([^)\s]+)(\))')
SCHEME = re.compile(r'^[a-zA-Z][a-zA-Z0-9+.-]*:|^#')


@dataclass(frozen=True)
class Supersession:
    by: str          # qualified ID of the row that supersedes
    partial: bool


@dataclass
class Row:
    initiative: str
    id: str
    date: str
    area: str
    text: str
    line: int
    superseded_by: list = field(default_factory=list)

    @property
    def qualified(self) -> str:
        return f'{self.initiative}/{self.id}'

    @property
    def status(self) -> str:
        if not self.superseded_by:
            return 'active'
        whole = [s.by for s in self.superseded_by if not s.partial]
        part = [s.by for s in self.superseded_by if s.partial]
        return '; '.join(text for text in (whole and 'superseded by ' + ', '.join(whole),
                                           part and 'partly superseded by ' + ', '.join(part)) if text)


@dataclass
class Log:
    initiative: str
    path: str        # repository-relative, with '/'
    frozen: bool
    rows: list = field(default_factory=list)

    def row(self, ident: str):
        for row in self.rows:
            if row.id == ident:
                return row
        return None


class DecisionLogError(ValueError):
    def __init__(self, path: str, line: int, message: str):
        self.problem = agent_docs.Problem(path, line, message)
        super().__init__(str(self.problem))


# --- Reading the logs ---------------------------------------------------------

def split_cells(line: str) -> list:
    """Accept Markdown rows with or without outer pipes."""
    if not line.startswith('|'):
        line = '|' + line
    if not line.endswith('|') or line.endswith('\\|'):
        line += '|'
    return phases.split_cells(line)


def decision_phase(ident: str) -> str:
    return '' if re.fullmatch(LEGACY_ID, ident) else ident[2:].rsplit('-', 1)[0]


def supersessions(initiative: str, text: str) -> list:
    """Every "superseded by D-<n>" in a row's text, each ID qualified with the row's own initiative."""
    found = []
    for match in SUPERSEDED.finditer(text):
        before = text[:match.start()]
        # The words between the start of the sentence (or italic span) and "superseded" name the part.
        clause = re.split(r'[.;:!?]\s+|\*|_', before)[-1]
        sentence_end = re.search(r'[.;!?](\s|$)', text[match.end():])
        after = text[match.end():match.end() + sentence_end.start()] if sentence_end else text[match.end():]
        partial = bool(match.group(1) or PARTLY.search(after) or PARTLY.search(clause) or clause.strip())
        for ident in re.findall(LEGACY_ID, match.group(2)):
            entry = Supersession(f'{initiative}/{ident}', partial)
            if entry not in found:
                found.append(entry)
    return found


def parse_log(initiative: str, path: str, text: str, frozen: bool, phase: str = '') -> Log:
    """The rows of every table in a log whose first column is Id."""
    log = Log(initiative, path, frozen)
    columns, heading_date = None, ''
    first_lines = {}
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if stripped.startswith('#'):
            dates = ISO_DATES.search(stripped)
            heading_date = dates.group(0) if dates else ''
            columns = None
            continue
        if '|' not in stripped:
            columns = None
            continue
        cells = split_cells(stripped)
        if columns is None:
            names = [cell.lower() for cell in cells]
            columns = {name: i for i, name in enumerate(names)} if names and names[0] == 'id' else {}
            continue
        if not columns or not cells or TABLE_RULE.fullmatch(cells[0]):
            continue
        ident = cells[0]
        if not ROW_ID.fullmatch(ident):
            if phase:
                raise DecisionLogError(path, number, f'invalid decision ID {ident!r}; use D-{phase}-<n>')
            continue
        if decision_phase(ident) != phase:
            raise DecisionLogError(path, number, f'decision ID {ident} belongs in a different log')

        def cell(name, columns=columns, cells=cells):
            index = columns.get(name)
            return cells[index] if index is not None and index < len(cells) else ''

        row = Row(initiative, ident, cell('date') or ('' if 'date' in columns else heading_date),
                  cell('area'), cell('decision'), number)
        if row.id in first_lines:
            raise DecisionLogError(path, number, f'duplicate decision ID {row.qualified} '
                                                 f'(first defined on line {first_lines[row.id]})')
        first_lines[row.id] = number
        row.superseded_by = supersessions(initiative, row.text)
        log.rows.append(row)
    return log


def log_paths(root: Path = ROOT) -> list:
    """(initiative, phase or empty string, path, frozen) for each source log."""
    found = []
    for path in sorted((root / 'plans').glob('*/decisions.md')):
        found.append((path.parent.name, '', path.relative_to(root).as_posix(), False))
    for path in sorted((root / 'plans').glob('*/decisions/*.md')):
        found.append((path.parent.parent.name, path.stem, path.relative_to(root).as_posix(), False))
    for path in sorted((root / INDEX_DIR).glob('*.md')):
        if path.name not in ('README.md', PurePosixPath(INDEX).name):
            found.append((path.stem, '', path.relative_to(root).as_posix(), True))
    for path in sorted((root / INDEX_DIR).glob('*/*.md')):
        found.append((path.parent.name, path.stem, path.relative_to(root).as_posix(), True))
    return sorted(found)


def load_logs(root: Path = ROOT) -> dict:
    """{(initiative, phase or empty string): Log}, with supersessions resolved."""
    logs = {}
    for initiative, phase, path, frozen in log_paths(root):
        key = initiative, phase
        if phase and not re.fullmatch(PHASE, phase):
            raise DecisionLogError(path, 0, f'invalid phase name {phase!r}')
        if key in logs:
            scope = f'{initiative}/{phase}' if phase else initiative
            raise DecisionLogError(path, 0, f'two decision logs for {scope}; also in {logs[key].path}')
        text = driver.read_text(root / path)
        logs[key] = parse_log(initiative, path, text, frozen, phase)
    for (initiative, phase), log in logs.items():
        if not phase:
            continue
        for row in log.rows:
            for match in REPLACES.finditer(row.text):
                ident = match.group(2)
                replaced_log = logs.get((initiative, decision_phase(ident)))
                replaced = replaced_log.row(ident) if replaced_log else None
                if replaced is None or replaced is row:
                    raise DecisionLogError(log.path, row.line, f'{row.qualified} supersedes invalid target {ident}')
                entry = Supersession(row.qualified, bool(match.group(1)))
                if entry not in replaced.superseded_by:
                    replaced.superseded_by.append(entry)
    return logs


# --- Citations ----------------------------------------------------------------

def scan_files(repo: agent_docs.Repo, config: dict) -> list:
    """Text files outside the scan exclusions: (path, text), sorted by path. Binary files are skipped."""
    found = []
    for path in sorted(repo.modes):
        if repo.modes[path] in (agent_docs.SYMLINK_MODE, '160000'):
            continue
        if agent_docs.matches(path, config.get('decision_scan_exclude', [])):
            continue
        full = repo.root / path
        if not full.is_file():
            continue
        data = full.read_bytes()
        if b'\0' in data[:8192]:
            continue
        try:
            found.append((path, data.decode('utf-8')))
        except UnicodeDecodeError:
            continue
    return found


def find_citations(text: str):
    """(line number, initiative, ID) of every qualified ID in a text."""
    for number, line in enumerate(text.splitlines(), 1):
        for match in QUALIFIED.finditer(line):
            yield number, match.group(1), match.group(2)


def citation_problems(repo: agent_docs.Repo, config: dict, logs: dict):
    """Report missing namespaces and rows, and bare IDs that need qualification."""
    initiatives = {initiative for initiative, _ in logs}
    logs_with = {}
    for (initiative, _), log in logs.items():
        for row in log.rows:
            logs_with.setdefault(row.id, []).append(initiative)
    for path, text in scan_files(repo, config):
        for number, line in enumerate(text.splitlines(), 1):
            qualified = {match.start(2) for match in QUALIFIED.finditer(line)}
            for match in BARE_ID.finditer(line):
                ident = match.group(0)
                found = logs_with.get(ident)
                if match.start() in qualified:
                    continue
                where = f'in {", ".join(found)}' if found else 'in no log'
                yield agent_docs.Problem(path, number, f'bare decision ID {ident} ({where}): '
                                                       f'cite it as <initiative>/{ident}')
        for number, initiative, ident in find_citations(text):
            log = logs.get((initiative, decision_phase(ident)))
            if initiative not in initiatives:
                message = f'no decision log for {initiative}'
            elif log is None:
                message = f'no decision log for phase {decision_phase(ident)}'
            elif log.row(ident) is None:
                message = f'no row {ident} in {log.path}'
            else:
                continue
            yield agent_docs.Problem(path, number, f'{initiative}/{ident}: {message}')


def citations(root: Path = ROOT, repo=None, config=None) -> dict:
    """{qualified ID: sorted list of files that cite it} over the scanned files."""
    repo = repo or agent_docs.Repo.load(root)
    config = config or agent_docs.load_config(root)
    cited = {}
    for path, text in scan_files(repo, config):
        for _, initiative, ident in find_citations(text):
            cited.setdefault(f'{initiative}/{ident}', set()).add(path)
    return {key: sorted(paths) for key, paths in sorted(cited.items())}


# --- The index ----------------------------------------------------------------

def relative(path: str, start: str) -> str:
    """A repository path relative to a repository folder, with '/' on every OS."""
    return posixpath.relpath('/' + path, '/' + start)


def rebase_links(text: str, log: Log, destination: str = INDEX_DIR) -> str:
    """The row text with its relative links rewritten from the log's folder.

    A frozen log's relative links named files of its deleted plans/ folder, so they
    become their plain text.
    """
    log_dir = PurePosixPath(log.path).parent.as_posix()

    def rebase(match):
        target = match.group(3)
        if SCHEME.match(target):
            return match.group(0)
        if log.frozen:
            return match.group(2)
        path, sep, anchor = target.partition('#')
        moved = relative(posixpath.normpath(f'{log_dir}/{path}'), destination)
        return f'{match.group(1)}{moved}{sep}{anchor}{match.group(4)}'

    return INLINE_LINK.sub(rebase, text)


def index_markdown(logs: dict, cited: dict) -> str:
    """The text of the local decision index."""
    out = [
        '# Decision index',
        '',
        f'<!-- Generated by `{COMMAND}` from the decision logs; do not edit. -->',
        '',
        'Every decision and the files that cite it. See the',
        '[decision citation rules](../agent-workflow.md#decision-citations).',
        '',
    ]
    for (initiative, phase), log in logs.items():
        kind = 'frozen' if log.frozen else 'live'
        title = f'{initiative} / {phase}' if phase else initiative
        out += [f'## {title}', '',
                f'Log: [{log.path}]({relative(log.path, INDEX_DIR)}) ({kind}).', '']
        if not log.rows:
            out += ['No numbered decisions.', '']
            continue
        out += ['| Id | Date | Area | Decision | Status | Cited by |', '|---|---|---|---|---|---|']
        for row in log.rows:
            files = ', '.join(f'[{path}]({relative(path, INDEX_DIR)})' for path in cited.get(row.qualified, []))
            out.append(f'| {row.qualified} | {row.date} | {row.area} | {rebase_links(row.text, log)} '
                       f'| {row.status} | {files} |')
        out.append('')
    return '\n'.join(out)


# --- The site data (tools/guide.py prepare) -----------------------------------

def site_decisions(root: Path = ROOT, logs=None, cited=None) -> list:
    """The guide's `decisions` section, with one entry per initiative."""
    logs = logs if logs is not None else load_logs(root)
    cited = cited if cited is not None else citations(root)
    grouped = {}
    for log in logs.values():
        entry = grouped.setdefault(log.initiative, {
            'initiative': log.initiative, 'path': log.path, 'frozen': log.frozen, 'rows': [],
        })
        destination = PurePosixPath(entry['path']).parent.as_posix()
        for row in log.rows:
            entry['rows'].append({
                'id': row.qualified,
                'date': row.date,
                'area': row.area,
                'text': row.text if log.frozen or log.path == entry['path']
                        else rebase_links(row.text, log, destination),
                'status': 'superseded' if any(not s.partial for s in row.superseded_by)
                          else 'partly superseded' if row.superseded_by else 'active',
                'superseded_by': [{'id': s.by, 'partial': s.partial} for s in row.superseded_by],
                'cited_by': cited.get(row.qualified, []),
            })
    return list(grouped.values())


def site_initiatives(root: Path = ROOT) -> list:
    """The `initiatives` section: each initiative's settings and phase table, from status.md alone."""
    found = []
    for initiative in phases.discover(root):
        status = initiative.path / 'status.md'
        rows = []
        if status.is_file():
            _, rows = phases.parse_status(status.read_text(encoding='utf-8'))
            phases.derive(rows, initiative, offline=True)
        found.append({
            'name': initiative.folder,
            'title': initiative.name,
            'state': initiative.state,
            'base': initiative.settings.get('base', 'main'),
            'phases': [{
                'id': row.phase,
                'scope': row.get('scope'),
                'depends': row.depends,
                'difficulty': row.get('d'),
                'importance': row.get('i'),
                'state': row.derived,
                'prs': [url for _, url in row.prs],
            } for row in rows],
        })
    return found


# --- Command line -------------------------------------------------------------

def check(repo: agent_docs.Repo, config: dict) -> list:
    try:
        logs = load_logs(repo.root)
    except DecisionLogError as error:
        return [error.problem]
    return list(citation_problems(repo, config, logs))


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='validate logs and citations without writing the index')
    parser.add_argument('--root', type=Path, default=ROOT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if args.check:
        problems = check(agent_docs.Repo.load(args.root), agent_docs.load_config(args.root))
        for problem in problems:
            print(problem, file=sys.stderr)
        return int(bool(problems))
    try:
        output = index_markdown(load_logs(args.root), citations(args.root))
    except DecisionLogError as error:
        print(error, file=sys.stderr)
        return 1
    return driver.sync({PurePosixPath(INDEX).name: output}, args.root / INDEX_DIR, (), False, COMMAND)


if __name__ == '__main__':
    sys.exit(main())
