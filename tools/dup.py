#!/usr/bin/env python3
"""The duplication gate: jscpd's copies against a baseline (tools/dup/README.md).

    python tools/dup.py gate                 exact and renamed copies; exit 1 on new, grown or stale
    python tools/dup.py nightly | deep       adds near-miss (and semantic) copies; reports only
    python tools/dup.py update [--init]      refresh the baseline (--init: record today's copies)
    python tools/dup.py accept FILE:LINE --category C --reason TEXT [--measurement TEXT]
                                             [--issue URL --expires WHEN]

Each level writes jscpd's JSON and SARIF reports and this tool's reports
(dup-report.txt, dup-report.json, summary.md) under build/dup/<level>/.
jscpd reports a group of three or more copies as pairs that share one copy,
so the pairs are joined into groups first and the baseline holds one entry
per group (plans/code_duplication/design.md §5, D-23).

Python 3 and PyYAML only. Exit 0 when the gate passes, 1 when it fails, 2 when
it cannot run.
"""
import argparse
import dataclasses
import datetime
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
DUP_DIR = 'tools/dup'
CONFIG = 'jscpd.json'
COMPONENTS = 'components.yaml'
BASELINE = 'baseline.yaml'
OUT_DIR = 'build/dup'
JSON_REPORT = 'jscpd-report.json'
SARIF_REPORT = 'jscpd-report.sarif'
KEY = 'jscpdCloneHash/v1'

GATE_KINDS = ('exact', 'renamed')
RULE_KINDS = {'jscpd/duplicate-code': 'exact', 'jscpd/renamed-code': 'renamed'}
# The near-miss and semantic presets, tuned in X1b. They report, never fail.
LEVEL_ARGS = {
    'gate': [],
    'nightly': ['--max-gap-lines', '2', '--similarity'],
    'deep': ['--max-gap-lines', '2', '--similarity', '--semantic'],
}
CATEGORIES = ('existing', 'per-mcu-hot-path', 'test-arrange', 'coincidental', 'independent-implementation',
              'hardware-sequence', 'disproportionate-cost', 'temporary')
# The fields each category needs besides `reason` (design §6).
CATEGORY_FIELDS = {'per-mcu-hot-path': ('measurement',), 'temporary': ('issue', 'expires')}
OPTIONAL_FIELDS = ('measurement', 'issue', 'expires')
# Tracked files with these suffixes are checked against components.yaml: every
# format jscpd.json scans, a superset of what jscpd reads.
SCANNED_SUFFIXES = ('.c', '.h', '.cpp', '.cc', '.cxx', '.hpp', '.hh', '.hxx', '.py', '.ts', '.mts', '.cts',
                    '.js', '.mjs', '.cjs', '.qml', '.astro')
STATES = ('new', 'grown', 'stale', 'out of date', 'known')
FAILING = ('new', 'grown', 'stale')


class DupError(Exception):
    """A setting, report or baseline is wrong, or jscpd cannot run."""


# --- Places, pairs and groups ------------------------------------------------

@dataclasses.dataclass(frozen=True, order=True)
class Place:
    file: str
    start: int
    end: int

    def overlaps(self, other):
        return self.file == other.file and self.start <= other.end and other.start <= self.end

    def covers(self, file, line):
        return self.file == file and self.start <= line <= self.end

    def __str__(self):
        return f'{self.file}:{self.start}-{self.end}'


@dataclasses.dataclass(frozen=True)
class Pair:
    kind: str
    tokens: int
    a: Place
    b: Place
    key: str = ''
    format: str = ''


@dataclasses.dataclass
class Group:
    """Copies of one code block: its places and the pairs that join them."""
    places: list
    keys: list            # [(key, i, j)], i < j index places
    kind: str
    tokens: int
    pairs: list = dataclasses.field(default_factory=list)
    # Baseline entries only:
    category: str = 'existing'
    reason: str = ''
    extra: dict = dataclasses.field(default_factory=dict)   # measurement, issue, expires


def normalize(path, root=None):
    """A report path as repo-relative with forward slashes (Windows paths too)."""
    text = str(path).replace('\\', '/')
    while text.startswith('./'):
        text = text[2:]
    if root is not None:
        base = str(root).replace('\\', '/').rstrip('/') + '/'
        if text.casefold().startswith(base.casefold()):
            text = text[len(base):]
    return text


def groups_from_pairs(pairs):
    """Join pairs into groups: places with the same file and lines are one place."""
    parent = {}

    def find(place):
        parent.setdefault(place, place)
        while parent[place] != place:
            parent[place] = parent[parent[place]]
            place = parent[place]
        return place

    for pair in pairs:
        parent[find(pair.a)] = find(pair.b)
    members = {}
    for pair in pairs:
        members.setdefault(find(pair.a), []).append(pair)
    groups = []
    for joined in members.values():
        places = sorted({place for pair in joined for place in (pair.a, pair.b)})
        index = {place: number for number, place in enumerate(places)}
        keys = sorted((pair.key, *sorted((index[pair.a], index[pair.b]))) for pair in joined)
        kind = 'renamed' if any(pair.kind == 'renamed' for pair in joined) else joined[0].kind
        groups.append(Group(places, keys, kind, max(pair.tokens for pair in joined), joined))
    return sorted(groups, key=lambda group: group.places)


# --- Settings ----------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Paths:
    root: Path = ROOT
    dup_dir: Path = None    # default: root / tools/dup
    out: Path = None        # default: root / build/dup

    @property
    def settings(self):
        return self.dup_dir or self.root / DUP_DIR

    @property
    def config(self):
        return self.settings / CONFIG

    @property
    def components(self):
        return self.settings / COMPONENTS

    @property
    def baseline(self):
        return self.settings / BASELINE

    def level_dir(self, level):
        return (self.out or self.root / OUT_DIR) / level


def load_yaml(path):
    import yaml  # PyYAML, a tool dependency (tools/requirements-dev.txt)
    try:
        text = Path(path).read_text(encoding='utf-8')
    except OSError as error:
        raise DupError(f'{path}: {error}') from None
    try:
        return yaml.safe_load(text)
    except yaml.YAMLError as error:
        raise DupError(f'{path}: {error}') from None


def load_config(paths):
    try:
        return json.loads(paths.config.read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise DupError(f'{paths.config}: {error}') from None


@dataclasses.dataclass(frozen=True)
class Components:
    prefixes: tuple   # ((prefix, name), ...); a `*` folder in either
    isolated: tuple   # ((folder, folder, reason), ...)

    def matches(self, path):
        """(depth, name) for each prefix that holds `path`."""
        parts = path.split('/')
        found = []
        for prefix, name in self.prefixes:
            folders = prefix.rstrip('/').split('/')
            if len(parts) <= len(folders):
                continue
            star = None
            for want, have in zip(folders, parts):
                if want == '*':
                    star = have
                elif want != have:
                    break
            else:
                found.append((len(folders), name.replace('*', star) if star is not None else name))
        return found

    def of(self, path):
        """The component of a repo-relative path: its longest matching prefix."""
        found = self.matches(path)
        if not found:
            raise DupError(f'{path} belongs to no component; add its folder to {DUP_DIR}/{COMPONENTS}')
        return max(found)[1]

    def skip_isolated(self):
        return ','.join(f'{a}|{b}' for a, b, _ in self.isolated)


def load_components(paths):
    data = load_yaml(paths.components) or {}
    where = paths.components
    if not isinstance(data, dict) or set(data) - {'components', 'isolated'}:
        raise DupError(f'{where}: expected the keys components and isolated')
    prefixes = data.get('components') or {}
    if not isinstance(prefixes, dict) or not prefixes:
        raise DupError(f'{where}: components must map path prefixes to names')
    for prefix, name in prefixes.items():
        if not isinstance(prefix, str) or not prefix.endswith('/') or not isinstance(name, str) or not name:
            raise DupError(f'{where}: {prefix!r}: a prefix ends in / and names a component')
        if '*' in name and '*' not in prefix:
            raise DupError(f'{where}: {prefix}: a * in the name needs a * folder in the prefix')
    isolated = []
    for number, pair in enumerate(data.get('isolated') or []):
        folders = pair.get('folders') if isinstance(pair, dict) else None
        reason = pair.get('reason') if isinstance(pair, dict) else None
        if not (isinstance(folders, list) and len(folders) == 2 and all(isinstance(f, str) and f for f in folders)
                and isinstance(reason, str) and reason.strip()):
            raise DupError(f'{where}: isolated[{number}] needs folders (two) and a reason')
        isolated.append((folders[0].rstrip('/'), folders[1].rstrip('/'), reason.strip()))
    return Components(tuple(prefixes.items()), tuple(isolated))


def glob_regex(pattern):
    """A jscpd ignore glob as a regex over repo-relative paths (** spans folders)."""
    out = ''
    index = 0
    while index < len(pattern):
        if pattern.startswith('**/', index):
            out += '(?:.*/)?'
            index += 3
        elif pattern.startswith('**', index):
            out += '.*'
            index += 2
        elif pattern[index] == '*':
            out += '[^/]*'
            index += 1
        elif pattern[index] == '?':
            out += '[^/]'
            index += 1
        else:
            out += re.escape(pattern[index])
            index += 1
    return re.compile(out + r'\Z')


def tracked_files(root):
    """Repo-relative paths of the files git tracks, or of every file outside git."""
    done = subprocess.run(['git', 'ls-files', '-z'], cwd=root, capture_output=True)
    if done.returncode == 0:
        return sorted(path for path in done.stdout.decode('utf-8', 'replace').split('\0') if path)
    return sorted(Path(folder, name).relative_to(root).as_posix()
                  for folder, _, names in os.walk(root) for name in names)


def scanned_files(paths, config=None, files=None):
    """The tracked files in a scanned format that jscpd.json doesn't ignore."""
    config = load_config(paths) if config is None else config
    ignores = [glob_regex(pattern) for pattern in config.get('ignore', [])]
    files = tracked_files(paths.root) if files is None else files
    return [path for path in files if path.endswith(SCANNED_SUFFIXES)
            and not any(pattern.match(path) for pattern in ignores)]
