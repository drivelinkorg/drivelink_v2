#!/usr/bin/env python3
"""Check DriveLink's agent docs (handbook/D-19).

The agent docs are every Markdown file outside the human guide and the
vendored libraries, plus every CLAUDE.md (tools/agent_docs.yaml says which).
A new file that git doesn't track yet and doesn't ignore is checked like a
tracked one, because CI sees it after the commit, and a file deleted on disk is
gone before its deletion is staged. What the docs need (a link's
target, a README, an AGENTS.md, the indexes) must be in git: a new one is
reported until it is added.
The check reports, as `path:line: problem`:

- a relative link or image whose target is not a file or directory in git;
- an `#anchor` into a Markdown file that matches no heading (GitHub's rules)
  and no HTML `id` or `name`; `#L<n>` into any other file is accepted;
- a `blob/main` or `tree/main` link to this repository whose path does not
  exist (commit-pinned links are skipped);
- a CLAUDE.md without an AGENTS.md beside it that git tracks as a symlink to
  CLAUDE.md;
- a component directory without a README.md that is neither exempt nor
  pending, and a stale exempt or pending entry;
- an agent doc that the index (docs/README.md) neither links nor covers with a
  linked folder;
- a file or directory whose name is a Windows reserved device name;
- a decision ID (`D-<n>`) not cited as `<initiative>/D-<n>` (bare, or after
  another `/`) in any text file outside the scan
  exclusions (`decision_scan_exclude`: plans/, vendored libraries, the guide's
  human content and the decision logs), a qualified ID
  (`<initiative>/D-<n>`) whose log or row does not exist, and a stale decision
  index docs/decisions/README.md (tools/decisions.py; handbook/D-20,
  handbook/D-34, handbook/D-35).

Frozen records (plans/*/handoffs.md, plans/*/phase-*.md, docs/decisions/
except its generated index README.md) keep their links as written and are
not link-checked. Files come from
`git ls-files`, so case and symlinks behave the same on every OS.

Usage:
  python tools/agent_docs.py check     report every problem; exit 1 if any
  python tools/agent_docs.py windows-paths  check only reserved device names; needs no PyYAML
  python tools/agent_docs.py compare <rev> [path ...]
      what the agent docs under the paths (default: all) lost since <rev>:
      words per file before and now, and the numbers (with their unit), code
      identifiers, decision IDs and link targets a file no longer has, with
      the file that has them now. For documentation cleanups, whose PR
      explains each loss (handbook/D-48); it judges nothing and exits 0.

Needs PyYAML.
"""

from __future__ import annotations

import argparse
import fnmatch
import posixpath
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]
CONFIG = 'tools/agent_docs.yaml'
REPO_URL = 'https://github.com/drivelinkorg/drivelink_v2/'
SYMLINK_MODE = '120000'
# Windows recognizes the ISO-8859-1 superscript digits in COM and LPT names too.
WINDOWS_DEVICE_NAMES = {
    'CON', 'PRN', 'AUX', 'NUL', 'CONIN$', 'CONOUT$',
    *(f'{prefix}{digit}' for prefix in ('COM', 'LPT') for digit in '123456789¹²³'),
}

FENCE = re.compile(r'^\s{0,3}(`{3,}|~{3,})')
INLINE_CODE = re.compile(r'(`+)(?:(?!\1).)+?\1', re.DOTALL)
COMMENT = re.compile(r'<!--.*?-->', re.DOTALL)
# [text](target "title") and ![alt](target): the text may hold one level of brackets.
INLINE_LINK = re.compile(r'!?\[(?:[^\[\]]|\[[^\[\]]*\])*\]\(\s*(<[^>]*>|[^\s)]+)(?:\s+(?:"[^"]*"|\'[^\']*\'))?\s*\)')
REFERENCE = re.compile(r'^\s{0,3}\[[^\]]+\]:\s*(<[^>]*>|\S+)', re.MULTILINE)
HREF = re.compile(r'<a\s[^>]*\bhref="([^"]+)"', re.IGNORECASE)
AUTOLINK = re.compile(r'<(https?://[^>\s]+)>')
BARE_URL = re.compile(r'(?<![(<\w])(https?://[^\s)>\]"\'`]+)')
HEADING = re.compile(r'^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$')
HTML_ANCHOR = re.compile(r'<a\s[^>]*\b(?:id|name)="([^"]+)"', re.IGNORECASE)
# Any decision ID not inside a word; one that is not the ID of a qualified citation is reported.
BARE_ID = re.compile(r'(?<![A-Za-z0-9_-])D-\d+[a-z]?\b')
LINE_ANCHOR = re.compile(r'^L\d+(-L\d+)?$')
SCHEME = re.compile(r'^[a-zA-Z][a-zA-Z0-9+.-]*:')
MAIN_LINK = re.compile(re.escape(REPO_URL) + r'(?:blob|tree)/main/([^?#]*)(?:#(.*))?$')


# What `compare` looks for: a number with its unit, and the words of code spans and fences.
UNIT = r'(?:%|°C|°F|µs|us|ms|s|min|Hz|kHz|MHz|B|KB|KiB|MB|MiB|bits?|bytes?|ticks?|words?|V|mA|rad/s|rad|µT|LSB)'
NUMBER = re.compile(r'(?<![\w.])(?:0x[0-9A-Fa-f]+|\d+(?:[.,]\d+)*)(?:\s*' + UNIT + r'(?![\w/]))?(?!\w)')
CODE_WORD = re.compile(r'[A-Za-z_]\w+')
KINDS = ('numbers', 'identifiers', 'decisions', 'links')


@dataclass(frozen=True)
class Problem:
    path: str
    line: int
    message: str

    def __str__(self):
        return f'{self.path}:{self.line}: {self.message}' if self.line else f'{self.path}: {self.message}'


@dataclass
class Repo:
    """The files of a checkout, tracked or new but not ignored: {path: mode}, and the directories that hold them."""
    root: Path
    modes: dict
    new: set = field(default_factory=set)       # the files git doesn't track yet, and the directories of only such files
    deleted: set = field(default_factory=set)   # the tracked files missing on disk; in no other field
    dirs: set = field(default_factory=set)

    @staticmethod
    def _git(root: Path, *args: str) -> bytes:
        return subprocess.run(
            ['git', '-c', f'safe.directory={root.resolve().as_posix()}', '-C', str(root), *args],
            capture_output=True, check=True,
        ).stdout

    @classmethod
    def load(cls, root: Path) -> 'Repo':
        out = cls._git(root, 'ls-files', '-s', '-z')
        modes = {}
        for entry in out.decode('utf-8', 'surrogateescape').split('\0'):
            if '\t' in entry:
                meta, path = entry.split('\t', 1)
                modes[path] = meta.split()[0]
        def listed(*args):
            out = cls._git(root, 'ls-files', *args, '-z').decode('utf-8', 'surrogateescape')
            return {path for path in out.split('\0') if path}

        deleted = listed('--deleted')
        for path in deleted:
            modes.pop(path, None)
        # `<folder>/` is another repository or worktree
        new = {path for path in listed('--others', '--exclude-standard') if not path.endswith('/')}
        for path in new:
            modes[path] = SYMLINK_MODE if (root / path).is_symlink() else '100644'
        return cls(root, modes, new, deleted)

    def __post_init__(self):
        tracked = self._folders(path for path in self.modes if path not in self.new)
        self.dirs |= self._folders(self.modes)
        self.new = self.new | (self.dirs - tracked)

    @staticmethod
    def _folders(paths) -> set:
        found = set()
        for path in paths:
            parts = path.split('/')
            found.update('/'.join(parts[:i]) for i in range(1, len(parts)))
        return found

    def exists(self, path: str) -> bool:
        return path in self.modes or path in self.dirs or path == ''

    def is_symlink(self, path: str) -> bool:
        return self.modes.get(path) == SYMLINK_MODE

    def text(self, path: str) -> str:
        try:
            return (self.root / path).read_text(encoding='utf-8')
        except UnicodeDecodeError:
            raise ValueError(f'{path}: not UTF-8 text') from None

    def symlink_target(self, path: str) -> str:
        """What a symlink points at, from git if it is tracked (the same with or without OS symlinks)."""
        if path in self.new:
            return (self.root / path).readlink().as_posix()
        out = self._git(self.root, 'cat-file', '-p', f':{path}')
        return out.decode('utf-8').strip()


def matches(path: str, patterns) -> bool:
    """fnmatch with `**` for any depth and `*` within one path segment."""
    for pattern in patterns:
        regex = re.escape(pattern).replace(r'\*\*', '.*').replace(r'\*', '[^/]*').replace(r'\?', '[^/]')
        if re.fullmatch(regex, path):
            return True
    return False


def load_config(root: Path) -> dict:
    import yaml
    with open(root / CONFIG, encoding='utf-8') as handle:
        data = yaml.safe_load(handle)
    for key in ('exempt', 'pending'):
        data[key] = data.get(key) or {}
    return data


def agent_docs(repo: Repo, config: dict) -> list:
    """The agent docs: Markdown outside not_agent_docs, plus every CLAUDE.md; symlinks excluded."""
    docs = []
    for path in sorted(repo.modes):
        if not path.endswith('.md') or repo.is_symlink(path):
            continue
        if PurePosixPath(path).name == 'CLAUDE.md' or not matches(path, config['not_agent_docs']):
            docs.append(path)
    return docs


# --- Markdown reading ---------------------------------------------------------

def lines_outside_fences(text: str):
    """Yield line numbers and original text outside fenced code blocks."""
    fence = None
    for number, line in enumerate(text.splitlines(), 1):
        opening = FENCE.match(line)
        if fence:
            if (opening and opening.group(1)[0] == fence[0]
                    and len(opening.group(1)) >= len(fence)
                    and not line[opening.end():].strip()):
                fence = None
            continue
        if opening:
            marker = opening.group(1)
            if marker[0] == '~' or '`' not in line[opening.end():]:
                fence = marker
                continue
        yield number, line


def slug(heading: str) -> str:
    """GitHub's anchor for a heading: links to their text, markup and punctuation dropped, spaces to hyphens."""
    text = re.sub(r'!?\[([^\]]*)\]\([^)]*\)', r'\1', heading)
    text = re.sub(r'<[^>]+>', '', text)
    text = text.replace('`', '').strip().lower()
    text = re.sub(r'[^\w\- ]', '', text)
    return text.replace(' ', '-')


def anchors(text: str) -> set:
    """Every anchor a Markdown file offers: its headings (with -1, -2 for repeats) and HTML ids and names."""
    found, seen = set(), {}
    for _, line in lines_outside_fences(text):
        heading = HEADING.match(line)
        if heading:
            base = slug(heading.group(2))
            count = seen.get(base, 0)
            seen[base] = count + 1
            found.add(base if count == 0 else f'{base}-{count}')
        found.update(HTML_ANCHOR.findall(line))
    return found


def _keep_newlines(match: re.Match) -> str:
    return '\n' * match.group(0).count('\n')


def _paragraphs(text: str):
    """Groups of consecutive non-blank lines outside fences, as [(line_number, line), ...]."""
    group, prev = [], None
    for number, line in lines_outside_fences(text):
        if not line.strip() or (prev is not None and number != prev + 1):
            if group:
                yield group
                group = []
            if not line.strip():
                prev = None
                continue
        group.append((number, line))
        prev = number
    if group:
        yield group


def links(text: str):
    """(line number, target) of every link in the prose of a Markdown file."""
    for group in _paragraphs(text):
        para = '\n'.join(line for _, line in group)
        cleaned = COMMENT.sub(_keep_newlines, INLINE_CODE.sub(_keep_newlines, para))
        matches_found = [(m.start(), m.group(1)) for m in INLINE_LINK.finditer(cleaned)]
        matches_found += [(m.start(), m.group(1)) for m in REFERENCE.finditer(cleaned)]
        matches_found += [(m.start(), m.group(1)) for m in HREF.finditer(cleaned)]
        matches_found += [(m.start(), m.group(1)) for m in AUTOLINK.finditer(cleaned)]
        # A bare URL matters only when it names a file on this repository's main.
        bare = AUTOLINK.sub(_keep_newlines, HREF.sub(_keep_newlines, INLINE_LINK.sub(_keep_newlines, cleaned)))
        matches_found += [(m.start(), m.group(1).rstrip('.,;:'))
                          for m in BARE_URL.finditer(bare) if m.group(1).startswith(REPO_URL)]
        matches_found.sort(key=lambda item: item[0])
        for pos, target in matches_found:
            if target.startswith('<') and target.endswith('>'):
                target = target[1:-1]
            yield group[cleaned.count('\n', 0, pos)][0], target


# --- The checks ---------------------------------------------------------------

def windows_path_problems(repo: Repo) -> list[Problem]:
    """Check every file and its parent directories by name only. A file that Windows can't
    check out counts too: git lists it as deleted there."""
    problems = []
    for path in sorted(repo.modes.keys() | repo.dirs | repo.deleted | repo._folders(repo.deleted)):
        name = path.rpartition('/')[2]
        stem = name.partition('.')[0].rstrip(' ').upper()
        if stem in WINDOWS_DEVICE_NAMES:
            problems.append(Problem(path, 0, f'reserved Windows device name {stem}; rename this path'))
    return problems


class Checker:
    def __init__(self, repo: Repo, config: dict):
        self.repo = repo
        self.config = config
        self.docs = agent_docs(repo, config)
        self._anchors = {}
        self._not_added = set()
        self._texts = {}
        self.problems = []

    def report(self, path, line, message):
        self.problems.append(Problem(path, line, message))

    def text(self, path: str) -> str:
        """A Markdown file's text; one that isn't UTF-8 is reported once and counts as empty."""
        if path not in self._texts:
            try:
                self._texts[path] = self.repo.text(path)
            except ValueError:
                self._texts[path] = ''
                self.report(path, 0, 'not UTF-8 text')
        return self._texts[path]

    def needs(self, path: str, source: str):
        """Report, once, a path that `source` needs and git doesn't have yet."""
        if path in self.repo.new and path not in self._not_added:
            self._not_added.add(path)
            self.report(path, 0, f'not in git yet, and {source} needs it: run `git add`')

    def anchors_of(self, path: str) -> set:
        if path not in self._anchors:
            real = path
            for _ in range(10):
                if not self.repo.is_symlink(real):
                    break
                real = self.resolve(real, self.repo.symlink_target(real))
                if real is None or real not in self.repo.modes:
                    self._anchors[path] = set()
                    return self._anchors[path]
            self._anchors[path] = anchors(self.text(real)) if not self.repo.is_symlink(real) else set()
        return self._anchors[path]

    def resolve(self, source: str, target: str):
        """The repo-relative path a relative link names, or None if it leaves the repo."""
        unquoted = unquote(target)
        if unquoted.startswith('/'):
            return None
        base = PurePosixPath(source).parent
        parts = []
        for part in (base / unquoted).parts:
            if part in ('', '.'):
                continue
            if part == '..':
                if not parts:
                    return None
                parts.pop()
            else:
                parts.append(part)
        return '/'.join(parts)

    def check_target(self, source: str, line: int, path: str, anchor: str, shown: str):
        if not self.repo.exists(path):
            self.report(source, line, f'link target does not exist: {shown}')
            return
        self.needs(path, source)
        if not anchor:
            return
        if path.endswith('.md') and path in self.repo.modes:
            if anchor not in self.anchors_of(path) and anchor.lower() not in self.anchors_of(path):
                self.report(source, line, f'no heading or anchor #{anchor} in {path}: {shown}')
        elif path in self.repo.modes and not LINE_ANCHOR.match(anchor):
            self.report(source, line, f'anchor #{anchor} into a file that is not Markdown: {shown}')

    def check_links(self):
        for doc in self.docs:
            if matches(doc, self.config['frozen']) and not matches(doc, self.config.get('not_frozen', [])):
                continue
            for line, target in links(self.text(doc)):
                main = MAIN_LINK.match(target)
                if main:
                    path = unquote(main.group(1)).rstrip('/')
                    self.check_target(doc, line, path, main.group(2) or '', target)
                    continue
                if SCHEME.match(target) or target.startswith('//'):
                    continue
                path, _, anchor = target.partition('#')
                if not path:
                    self.check_target(doc, line, doc, anchor, target)
                    continue
                if path.startswith('/'):
                    self.report(doc, line, f'link must be relative, not root-relative: {target}')
                    continue
                resolved = self.resolve(doc, path.split('?', 1)[0])
                if resolved is None:
                    self.report(doc, line, f'link leaves the repository: {target}')
                    continue
                self.check_target(doc, line, resolved.rstrip('/'), anchor, target)

    def check_symlinks(self):
        for path in sorted(self.repo.modes):
            if PurePosixPath(path).name != 'CLAUDE.md':
                continue
            agents = str(PurePosixPath(path).with_name('AGENTS.md'))
            if agents not in self.repo.modes:
                self.report(agents, 0, f'missing: add AGENTS.md as a symlink to CLAUDE.md beside {path}')
            elif not self.repo.is_symlink(agents):
                self.report(agents, 0, 'a plain file: git must track it as a symlink to CLAUDE.md')
            elif self.repo.symlink_target(agents) != 'CLAUDE.md':
                self.report(agents, 0, f'points at {self.repo.symlink_target(agents)}, not CLAUDE.md')
            else:
                self.needs(agents, path)

    def components(self) -> list:
        found = []
        for pattern in self.config['components']:
            depth = pattern.count('/')
            found += [d for d in self.repo.dirs if d.count('/') == depth and fnmatch.fnmatchcase(d, pattern)]
        return sorted(set(found))

    def check_components(self):
        exempt, pending = self.config['exempt'], self.config['pending']
        components = self.components()
        for directory in components:
            readme = f'{directory}/README.md'
            has_readme = readme in self.repo.modes
            if directory not in exempt:
                self.needs(readme, directory)
            if directory in pending:
                if has_readme:
                    self.report(CONFIG, 0, f'{directory} has a README now: remove it from pending')
            elif directory not in exempt and not has_readme:
                self.report(directory, 0, 'component without a README.md (or list it in '
                                          f'{CONFIG} as exempt with a reason)')
        for key in ('exempt', 'pending'):
            for directory in self.config[key]:
                if directory not in components:
                    self.report(CONFIG, 0, f'{key} entry {directory} is not a component directory: remove it')
        for directory in sorted(set(exempt) & set(pending)):
            if directory in components:
                self.report(CONFIG, 0, f'{directory} is both exempt and pending')

    def check_index(self):
        index = self.config['index']
        if index not in self.repo.modes:
            self.report(index, 0, 'the agent-doc index is missing')
            return
        self.needs(index, 'the `docs` check')
        listed = set()
        for _, target in links(self.text(index)):
            if SCHEME.match(target):
                continue
            resolved = self.resolve(index, target.partition('#')[0])
            if resolved:
                listed.add(resolved.rstrip('/'))
        for doc in self.docs:
            if doc == index or doc in listed:
                continue
            if any(doc.startswith(folder + '/') for folder in listed if folder in self.repo.dirs):
                continue
            self.report(index, 0, f'does not list {doc} (add a line, or link a folder that holds it)')

    def check_decisions(self):
        """Bare and unresolved decision IDs, and the decision index (only when the config has its exclusions)."""
        if 'decision_scan_exclude' not in self.config:
            return
        import decisions
        logs = decisions.load_logs(self.repo.root)
        logs_with = {}
        for name, log in logs.items():
            for row in log.rows:
                logs_with.setdefault(row.id, []).append(name)
        cited = {}
        for path, text in decisions.scan_files(self.repo, self.config):
            for number, line in enumerate(text.splitlines(), 1):
                qualified = {m.start(2) for m in decisions.QUALIFIED.finditer(line)}
                for match in BARE_ID.finditer(line):
                    if match.start() in qualified:
                        continue
                    ident = match.group(0)
                    found = logs_with.get(ident)
                    where = f'in {", ".join(found)}' if found else 'in no log'
                    self.report(path, number, f'bare decision ID {ident} ({where}): cite it as <initiative>/{ident}')
            for number, initiative, ident in decisions.find_citations(text):
                if initiative not in logs:
                    self.report(path, number, f'{initiative}/{ident}: no decision log for {initiative}')
                elif logs[initiative].row(ident) is None:
                    self.report(path, number, f'{initiative}/{ident}: no row {ident} in {logs[initiative].path}')
                cited.setdefault(f'{initiative}/{ident}', set()).add(path)
        expected = decisions.index_markdown(logs, {key: sorted(paths) for key, paths in sorted(cited.items())})
        current = self.repo.root / decisions.INDEX
        if decisions.INDEX not in self.repo.modes or not current.is_file() or \
                current.read_text(encoding='utf-8').replace('\r\n', '\n') != expected:
            self.report(decisions.INDEX, 0, f'stale or missing: run `{decisions.COMMAND}` and commit the result')
        else:
            self.needs(decisions.INDEX, 'the `docs` check')

    def run(self) -> list:
        self.problems.extend(windows_path_problems(self.repo))
        self.check_links()
        self.check_symlinks()
        self.check_components()
        self.check_index()
        self.check_decisions()
        return self.problems


# --- Comparing with a revision (handbook/D-48) --------------------------------

def tokens(path: str, text: str) -> dict:
    """{kind: set} of what a cleanup must not lose from a Markdown file unnoticed."""
    import decisions
    found = {kind: set() for kind in KINDS}
    for _, target in links(text):
        if SCHEME.match(target):
            found['links'].add(target)
            continue
        name, _, anchor = unquote(target).partition('#')
        # A link to the file's own heading survives as long as the heading does.
        if name:
            where = posixpath.normpath(posixpath.join(posixpath.dirname(path), name))
            found['links'].add(f'{where}#{anchor}' if anchor else where)
    outside = {number for number, _ in lines_outside_fences(text)}
    fenced = '\n'.join(line for number, line in enumerate(text.splitlines(), 1) if number not in outside)
    prose = '\n'.join(line for _, line in lines_outside_fences(text))
    # Link targets and decision IDs hold digits that are no facts of the text.
    prose = COMMENT.sub(' ', prose)
    prose = re.sub(r'\]\(\s*(?:<[^>]*>|[^\s)]+)[^)]*\)', '] ', prose)
    found['decisions'].update(m.group(0) for m in decisions.QUALIFIED.finditer(prose))
    prose = decisions.QUALIFIED.sub(' ', prose)
    code = [m.group(0) for m in INLINE_CODE.finditer(prose)] + [fenced]
    found['identifiers'].update(word for span in code for word in CODE_WORD.findall(span))
    found['numbers'].update(re.sub(r'\s+', ' ', m.group(0)) for m in NUMBER.finditer(prose + '\n' + fenced))
    return found


def compare(root: Path, config: dict, rev: str, paths=()) -> list:
    """The lines of the `compare` report. Raises ValueError for a revision or path that names nothing."""
    repo = Repo.load(root)
    listed = subprocess.run(['git', '-C', str(root), 'ls-tree', '-r', '-z', '--full-tree', rev],
                            capture_output=True)
    if listed.returncode:
        raise ValueError(f'unknown revision {rev}')
    modes = {}
    for entry in listed.stdout.decode('utf-8', 'surrogateescape').split('\0'):
        if entry:
            meta, path = entry.split('\t', 1)
            modes[path] = meta.split()[0]
    before, now = agent_docs(Repo(root, modes), config), agent_docs(repo, config)
    wanted = [path.replace('\\', '/').rstrip('/') for path in paths]
    selected = sorted(doc for doc in {*before, *now}
                      if not wanted or any(doc == path or doc.startswith(path + '/') for path in wanted))
    if not selected:
        raise ValueError('no agent doc under ' + ', '.join(paths))
    old = {doc: Repo._git(root, 'show', f'{rev}:{doc}').decode('utf-8') for doc in selected if doc in before}
    new = {doc: repo.text(doc) for doc in now}
    has = {doc: tokens(doc, text) for doc, text in new.items()}

    lines = [f'{"before":>7} {"now":>7}  file']
    totals = [0, 0]
    for doc in selected:
        counts = [len(text.get(doc, '').split()) for text in (old, new)]
        totals = [total + count for total, count in zip(totals, counts, strict=True)]
        lines.append(f'{counts[0]:>7} {counts[1]:>7}  {doc}')
    lines.append(f'{totals[0]:>7} {totals[1]:>7}  total')
    for doc in selected:
        if doc not in old:
            continue
        was, left = tokens(doc, old[doc]), has.get(doc, {kind: set() for kind in KINDS})
        lost = {kind: sorted(was[kind] - left[kind]) for kind in KINDS}
        if not any(lost.values()):
            continue
        lines += ['', doc]
        for kind in KINDS:
            for token in lost[kind]:
                # A number means nothing without its text, so no other file is named for one.
                elsewhere = [] if kind == 'numbers' else \
                    [other for other in selected if other != doc and token in has.get(other, {}).get(kind, ())]
                lines.append(f'  {kind[:-1]}: {token}' + (f'  (now in {elsewhere[0]})' if elsewhere else ''))
    return lines


def check(root: Path = ROOT) -> list:
    return Checker(Repo.load(root), load_config(root)).run()


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('check', help='report every problem; exit 1 if any')
    commands.add_parser('windows-paths', help='check tracked paths for reserved Windows device names')
    comparing = commands.add_parser('compare', help='what the agent docs lost since a revision')
    comparing.add_argument('rev', help='the revision to compare with')
    comparing.add_argument('paths', nargs='*', metavar='path', help='files or folders (default: every agent doc)')
    args = parser.parse_args(argv)
    if args.command == 'compare':
        try:
            report = compare(ROOT, load_config(ROOT), args.rev, args.paths)
        except ValueError as error:
            print(error, file=sys.stderr)
            return 2
        sys.stdout.reconfigure(encoding='utf-8')
        print('\n'.join(report))
        return 0
    paths_only = args.command == 'windows-paths'
    problems = windows_path_problems(Repo.load(ROOT)) if paths_only else check()
    label = 'Windows paths' if paths_only else 'agent docs'
    for problem in problems:
        print(problem)
    if problems:
        print(f'{label}: {len(problems)} problem(s)', file=sys.stderr)
        return 1
    if paths_only:
        print('Windows paths: no reserved device names')
    else:
        print('agent docs: links, symlinks, component READMEs, the index, decision IDs and Windows paths are in order')
    return 0


if __name__ == '__main__':
    sys.exit(main())
