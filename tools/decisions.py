#!/usr/bin/env python3
"""DriveLink's decision logs and their index (handbook/D-20, handbook/D-35 and handbook/D-36).

The logs are `plans/*/decisions.md` (live) and `docs/decisions/*.md` other than
README.md (frozen, restored from finished initiatives). A log's initiative is
its folder or file name. A row is a table row whose first cell is an ID,
`D-<n>` with an optional letter after the number; its columns are read by
header name (Id, Date, Area, Decision), and a table without a Date column takes
the date from the heading above it. A row is superseded when its text says
"superseded by D-<n>", partly so when it says "in part", "in the part" or
"partly" or names the part that went ("*Timer superseded by D-<n> and
D-<m>*").

Outside `plans/`, a decision is cited by its qualified ID
`<initiative>/D-<n>` (`multi_controller/D-169`). The citations are read from
every text file outside the scan exclusions in tools/agent_docs.yaml, new files
that git doesn't track yet included (not the ignored ones).
The generated index docs/decisions/README.md lists every row of every log
with the files that cite it (handbook/D-20, handbook/D-35 and handbook/D-36).

Usage:
  python tools/decisions.py           write docs/decisions/README.md
  python tools/decisions.py --check   exit 1 when it is stale; write nothing

tools/agent_docs.py (resolution and staleness) and tools/guide.py prepare
(the site's `decisions` and `initiatives` sections) import this module.
Needs PyYAML.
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
INDEX = f'{INDEX_DIR}/README.md'
COMMAND = 'python tools/decisions.py'

ROW_ID = re.compile(r'D-\d+[a-z]?')
QUALIFIED = re.compile(r'(?<![\w/.-])([a-z][a-z0-9_]*)/(D-\d+[a-z]?)\b')
ISO_DATES = re.compile(r'\d{4}-\d{2}-\d{2}(?: and \d{4}-\d{2}-\d{2})*')
SUPERSEDED = re.compile(r'superseded( in part| partly)? by (D-\d+[a-z]?(?:(?:,\s*|,?\s+and\s+)D-\d+[a-z]?)*)',
                        re.IGNORECASE)
PARTLY = re.compile(r'\b(in part|in the part|partly)\b', re.IGNORECASE)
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


# --- Reading the logs ---------------------------------------------------------

def split_cells(line: str) -> list:
    """The cells of a Markdown table row, stripped; escaped pipes stay in their cell."""
    return phases.split_cells(line)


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
        for ident in ROW_ID.findall(match.group(2)):
            entry = Supersession(f'{initiative}/{ident}', partial)
            if entry not in found:
                found.append(entry)
    return found


def parse_log(initiative: str, path: str, text: str, frozen: bool) -> Log:
    """The rows of every table in a log whose first column is Id."""
    log = Log(initiative, path, frozen)
    columns, heading_date = None, ''
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if stripped.startswith('#'):
            dates = ISO_DATES.search(stripped)
            heading_date = dates.group(0) if dates else ''
            columns = None
            continue
        if not stripped.startswith('|'):
            columns = None
            continue
        cells = split_cells(stripped)
        if columns is None:
            names = [cell.lower() for cell in cells]
            columns = {name: i for i, name in enumerate(names)} if names and names[0] == 'id' else {}
            continue
        if not columns or not cells or not ROW_ID.fullmatch(cells[0]):
            continue

        def cell(name, columns=columns, cells=cells):
            index = columns.get(name)
            return cells[index] if index is not None and index < len(cells) else ''

        row = Row(initiative, cells[0], cell('date') or ('' if 'date' in columns else heading_date),
                  cell('area'), cell('decision'), number)
        row.superseded_by = supersessions(initiative, row.text)
        log.rows.append(row)
    return log


def log_paths(root: Path = ROOT) -> list:
    """(initiative, path, frozen) of every log, sorted by initiative."""
    found = []
    for path in sorted((root / 'plans').glob('*/decisions.md')):
        found.append((path.parent.name, path.relative_to(root).as_posix(), False))
    for path in sorted((root / INDEX_DIR).glob('*.md')):
        if path.name != 'README.md':
            found.append((path.stem, path.relative_to(root).as_posix(), True))
    return sorted(found)


def load_logs(root: Path = ROOT) -> dict:
    """{initiative: Log} for every log under plans/ and docs/decisions/."""
    logs = {}
    for initiative, path, frozen in log_paths(root):
        if initiative in logs:
            raise ValueError(f'two decision logs for {initiative}: {logs[initiative].path} and {path}')
        text = driver.read_text(root / path)
        logs[initiative] = parse_log(initiative, path, text, frozen)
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


def rebase_links(text: str, log: Log) -> str:
    """The row text with its relative links rewritten from the log's folder to the index's.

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
        moved = relative(posixpath.normpath(f'{log_dir}/{path}'), INDEX_DIR)
        return f'{match.group(1)}{moved}{sep}{anchor}{match.group(4)}'

    return INLINE_LINK.sub(rebase, text)


def index_markdown(logs: dict, cited: dict) -> str:
    """The text of docs/decisions/README.md."""
    out = [
        '# Decision index',
        '',
        f'<!-- Generated by `{COMMAND}` from the decision logs; do not edit. -->',
        '',
        'Every row of every decision log, with the files that cite it. Outside',
        '`plans/`, cite a decision by its qualified ID `<initiative>/D-<n>`',
        '(`multi_controller/D-169`); inside an initiative\'s own folder the bare',
        '`D-<n>` stays. A PR that adds or removes a citation runs',
        f'`{COMMAND}`; the `docs` check fails when this file is stale. A live',
        'log is in its initiative\'s `plans/` folder; when the initiative finishes,',
        'its log moves here, frozen (docs/agent-workflow.md).',
        '',
    ]
    for initiative, log in logs.items():
        kind = 'frozen' if log.frozen else 'live'
        out += [f'## {initiative}', '',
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
    """The `decisions` section of guide/src/data/generated.json: one entry per log."""
    logs = logs if logs is not None else load_logs(root)
    cited = cited if cited is not None else citations(root)
    return [{
        'initiative': log.initiative,
        'path': log.path,
        'frozen': log.frozen,
        'rows': [{
            'id': row.qualified,
            'date': row.date,
            'area': row.area,
            'text': row.text,
            'status': 'superseded' if any(not s.partial for s in row.superseded_by)
                      else 'partly superseded' if row.superseded_by else 'active',
            'superseded_by': [{'id': s.by, 'partial': s.partial} for s in row.superseded_by],
            'cited_by': cited.get(row.qualified, []),
        } for row in log.rows],
    } for log in logs.values()]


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

def outputs(root: Path = ROOT) -> dict:
    return {'README.md': index_markdown(load_logs(root), citations(root))}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='fail if the index is stale; write nothing')
    parser.add_argument('--root', type=Path, default=ROOT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    return driver.sync(outputs(args.root), args.root / INDEX_DIR, (), args.check, COMMAND)


if __name__ == '__main__':
    sys.exit(main())
