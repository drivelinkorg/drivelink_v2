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
    """Join pairs into groups: places with the same file and lines are one place.

    A pair whose two copies share their lines (a block that repeats within
    its own lines) joins a place to itself, so it makes no group.
    """
    pairs = [pair for pair in pairs if pair.a != pair.b]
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


def ignored_folders(paths=None):
    """The folders jscpd.json ignores whole (`<folder>/**` with no other wildcard), for validate.py's inputs."""
    config = load_config(paths or Paths())
    return [pattern[:-3] for pattern in config.get('ignore', [])
            if pattern.endswith('/**') and not any(ch in pattern[:-3] for ch in '*?[')]


def scanned_files(paths, config=None, files=None):
    """The tracked files in a scanned format that jscpd.json doesn't ignore."""
    config = load_config(paths) if config is None else config
    ignores = [glob_regex(pattern) for pattern in config.get('ignore', [])]
    files = tracked_files(paths.root) if files is None else files
    return [path for path in files if path.endswith(SCANNED_SUFFIXES)
            and not any(pattern.match(path) for pattern in ignores)]


# --- jscpd and its reports ---------------------------------------------------

def jscpd_program(override=None):
    if override:
        return Path(override)
    sys.path.insert(0, str(ROOT / 'tools'))
    from validation import workspace
    try:
        return workspace.require('dup.jscpd')
    except workspace.WorkspaceError as error:
        raise DupError(str(error)) from None


def run_jscpd(paths, level, program, components):
    """Run jscpd for a level into build/dup/<level>/; the folder of its reports."""
    out = paths.level_dir(level)
    out.mkdir(parents=True, exist_ok=True)
    for name in (JSON_REPORT, SARIF_REPORT):
        (out / name).unlink(missing_ok=True)
    argv = [str(program), '--config', str(paths.config), '--output', str(out), *LEVEL_ARGS[level]]
    if components.skip_isolated():
        argv += ['--skip-isolated', components.skip_isolated()]
    argv.append('.')
    try:
        done = subprocess.run(argv, cwd=paths.root, capture_output=True, text=True, errors='replace')
    except OSError as error:
        raise DupError(f'cannot run {program}: {error}') from None
    if done.returncode != 0 or not (out / JSON_REPORT).is_file() or not (out / SARIF_REPORT).is_file():
        tail = '\n'.join((done.stderr or done.stdout).strip().splitlines()[-10:])
        raise DupError(f'jscpd exited {done.returncode} without its reports in {out}:\n{tail}')
    return out


def sarif_place(location, root):
    physical = location['physicalLocation']
    region = physical['region']
    return Place(normalize(physical['artifactLocation']['uri'], root), int(region['startLine']),
                 int(region['endLine']))


def read_pairs(out, root=None):
    """jscpd's JSON duplicates joined with their SARIF keys, by file pair and lines."""
    try:
        data = json.loads((Path(out) / JSON_REPORT).read_text(encoding='utf-8'))
        sarif = json.loads((Path(out) / SARIF_REPORT).read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise DupError(f'jscpd reports in {out}: {error}') from None
    keys = {}
    for run in sarif.get('runs', []):
        for result in run.get('results', []):
            if not result.get('locations') or not result.get('relatedLocations'):
                continue
            pair = frozenset((sarif_place(result['locations'][0], root),
                              sarif_place(result['relatedLocations'][0], root)))
            key = (result.get('partialFingerprints') or {}).get(KEY) or \
                (result.get('properties') or {}).get('clone_hash', '')
            keys.setdefault(pair, []).append(key)
    pairs = []
    for duplicate in data.get('duplicates', []):
        first, second = duplicate['firstFile'], duplicate['secondFile']
        a = Place(normalize(first['name'], root), int(first['start']), int(first['end']))
        b = Place(normalize(second['name'], root), int(second['start']), int(second['end']))
        kind = duplicate.get('kind') or 'exact'
        found = keys.get(frozenset((a, b))) or []
        key = found.pop(0) if found else ''
        if not key and kind in GATE_KINDS:
            raise DupError(f'jscpd reports in {out}: no SARIF key for the {kind} copy {a} ~ {b}')
        pairs.append(Pair(kind, int(duplicate.get('tokens', 0)), min(a, b), max(a, b), key,
                          duplicate.get('format', '')))
    return pairs


# --- The baseline ------------------------------------------------------------

def field_problems(category, reason, extra):
    """What a group's category still needs (design §6), as messages."""
    if category not in CATEGORIES:
        return [f'unknown category {category!r} (one of {", ".join(CATEGORIES)})']
    problems = []
    if category != 'existing' and not (reason or '').strip():
        problems.append(f'{category} needs a reason')
    for name in CATEGORY_FIELDS.get(category, ()):
        if not str(extra.get(name) or '').strip():
            problems.append(f'{category} needs {name}')
    for name in extra:
        if name not in CATEGORY_FIELDS.get(category, ()):
            problems.append(f'{category} takes no {name}')
    if category == 'temporary' and extra.get('issue') and not str(extra['issue']).startswith('https://'):
        problems.append('issue must be the tracking issue URL (https://...)')
    return problems


def load_baseline(paths):
    """The baseline's groups, checked; [] when there is no baseline file."""
    if not paths.baseline.is_file():
        return []
    data = load_yaml(paths.baseline)
    where = paths.baseline
    if not isinstance(data, dict) or data.get('version') != 1 or not isinstance(data.get('groups', []), list):
        raise DupError(f'{where}: expected version: 1 and a groups list')
    entries = []
    for number, raw in enumerate(data.get('groups') or []):
        def bad(message):
            return DupError(f'{where}: groups[{number}]: {message}')
        if not isinstance(raw, dict):
            raise bad('not a mapping')
        unknown = set(raw) - {'kind', 'tokens', 'places', 'keys', 'category', 'reason', *OPTIONAL_FIELDS}
        if unknown:
            raise bad(f'unknown fields {", ".join(sorted(unknown))}')
        if raw.get('kind') not in GATE_KINDS:
            raise bad(f'kind must be one of {", ".join(GATE_KINDS)}')
        if not isinstance(raw.get('tokens'), int) or raw['tokens'] <= 0:
            raise bad('tokens must be a positive number')
        places = []
        for place in raw.get('places') or []:
            lines = place.get('lines') if isinstance(place, dict) else None
            if not (isinstance(place, dict) and isinstance(place.get('file'), str) and isinstance(lines, list)
                    and len(lines) == 2 and all(isinstance(line, int) for line in lines) and lines[0] <= lines[1]):
                raise bad(f'a place needs file and lines [start, end]: {place!r}')
            places.append(Place(normalize(place['file']), lines[0], lines[1]))
        if len(places) < 2 or len(set(places)) != len(places):
            raise bad('needs two or more different places')
        keys = []
        for key in raw.get('keys') or []:
            indexes = key.get('places') if isinstance(key, dict) else None
            if not (isinstance(key, dict) and isinstance(key.get('key'), str) and key['key']
                    and isinstance(indexes, list) and len(indexes) == 2
                    and all(isinstance(i, int) and 0 <= i < len(places) for i in indexes) and indexes[0] < indexes[1]):
                raise bad(f'a key needs key and places [i, j] (i < j, indexes into places): {key!r}')
            keys.append((key['key'], indexes[0], indexes[1]))
        if not keys:
            raise bad('needs the keys of its pairs')
        category = raw.get('category', 'existing')
        reason = raw.get('reason') or ''
        extra = {name: str(raw[name]) for name in OPTIONAL_FIELDS if name in raw}
        problems = field_problems(category, reason, extra)
        if problems:
            raise bad('; '.join(problems))
        entries.append(Group(places, sorted(keys), raw['kind'], raw['tokens'], [], category, reason, extra))
    return entries


def quoted(text):
    """A YAML scalar: plain for simple paths, double-quoted (JSON) otherwise."""
    if re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_./+-]*', text) and not re.fullmatch(r'[0-9._+-]+', text) \
            and text.casefold() not in ('true', 'false', 'yes', 'no', 'on', 'off', 'null', 'y', 'n'):
        return text
    return json.dumps(text, ensure_ascii=False)


def sorted_entry(entry):
    """The entry with places sorted, its keys reindexed and sorted."""
    places = sorted(entry.places)
    index = {place: number for number, place in enumerate(places)}
    keys = sorted((key, *sorted((index[entry.places[i]], index[entry.places[j]]))) for key, i, j in entry.keys)
    return dataclasses.replace(entry, places=places, keys=keys)


def dump_baseline(entries):
    lines = ['# The known copy groups of the duplication gate (tools/dup/README.md).',
             '# Written by tools/dup.py update and accept; edit only categories and their fields.',
             'version: 1', 'groups:' if entries else 'groups: []']
    for entry in sorted((sorted_entry(entry) for entry in entries), key=lambda entry: entry.places):
        lines += [f'  - kind: {entry.kind}', f'    tokens: {entry.tokens}', '    places:']
        lines += [f'      - {{file: {quoted(place.file)}, lines: [{place.start}, {place.end}]}}'
                  for place in entry.places]
        lines.append('    keys:')
        lines += [f'      - {{key: {json.dumps(key)}, places: [{i}, {j}]}}' for key, i, j in entry.keys]
        lines += [f'    category: {entry.category}', f'    reason: {json.dumps(entry.reason, ensure_ascii=False)}']
        lines += [f'    {name}: {json.dumps(entry.extra[name], ensure_ascii=False)}'
                  for name in OPTIONAL_FIELDS if name in entry.extra]
    return '\n'.join(lines) + '\n'


def save_baseline(paths, entries):
    paths.baseline.write_text(dump_baseline(entries), encoding='utf-8', newline='\n')


# --- Matching ----------------------------------------------------------------

@dataclasses.dataclass
class Match:
    group: Group
    entries: list          # indexes of the baseline entries it matches
    known: list            # per place of the group: True when an entry holds it
    state: str             # new, grown, out of date or known; 'reported' for near-miss kinds

    @property
    def new_places(self):
        return [place for place, known in zip(self.group.places, self.known) if not known]


@dataclasses.dataclass
class Stale:
    entry: int             # index of the baseline entry
    places: list           # its places nothing matches (all of them: no group matches it)
    whole: bool


def match(groups, entries):
    """(matches, stale): each scanned group against the baseline, place by place (design §5)."""
    by_file = {}
    for e, entry in enumerate(entries):
        for q, place in enumerate(entry.places):
            by_file.setdefault(place.file, []).append((e, q, place))
    by_key = {}
    for e, entry in enumerate(entries):
        for key, i, j in entry.keys:
            by_key.setdefault(key, []).append((e, i, j))
    claimed = set()        # (entry, place index) that something matches
    matches = []
    for group in groups:
        if group.kind not in GATE_KINDS:
            matches.append(Match(group, [], [False] * len(group.places), 'reported'))
            continue
        # A place is held, in this order: by an entry place with its file and
        # lines; by an entry holding the key of one of its pairs (it moved);
        # by an entry place in its file that its lines overlap (it changed).
        holders = [set() for _ in group.places]
        for p, place in enumerate(group.places):
            for e, q, held in by_file.get(place.file, ()):
                if held == place:
                    holders[p].add(e)
                    claimed.add((e, q))
        near = set().union(*holders)
        for key, i, j in group.keys:
            candidates = by_key.get(key, [])
            if len(candidates) > 1:   # one key in several entries: take the one this group already touches
                candidates = [c for c in candidates if c[0] in near]
            if len(candidates) != 1:
                continue
            e, ei, ej = candidates[0]
            for p in (i, j):
                if not holders[p] or e in holders[p]:
                    holders[p].add(e)
            claimed.update(((e, ei), (e, ej)))
        for p, place in enumerate(group.places):
            if holders[p]:
                continue
            for e, q, held in by_file.get(place.file, ()):
                if held.overlaps(place):
                    holders[p].add(e)
                    claimed.add((e, q))
        known = [bool(found) for found in holders]
        matched = sorted(set().union(*holders))
        matches.append(Match(group, matched, known, ''))
    users = {}
    for found in matches:
        for e in found.entries:
            users.setdefault(e, []).append(found)
    for found in matches:
        if found.state:
            continue
        group = found.group
        if not found.entries or not all(found.known):
            found.state = 'new'
        elif group.tokens > max(entries[e].tokens for e in found.entries):
            found.state = 'grown'
        elif (len(found.entries) > 1 or len(users[found.entries[0]]) > 1
              or sorted(entries[found.entries[0]].places) != group.places
              or sorted(key for key, _, _ in entries[found.entries[0]].keys) != sorted(key for key, _, _ in group.keys)
              or entries[found.entries[0]].kind != group.kind):
            found.state = 'out of date'
        else:
            found.state = 'known'
    stale = []
    for e, entry in enumerate(entries):
        lost = [place for q, place in enumerate(entry.places) if (e, q) not in claimed]
        if lost:
            stale.append(Stale(e, lost, len(lost) == len(entry.places)))
    return matches, stale


def refreshed(entries, matches, stale):
    """The baseline after `update`: stale places dropped, out-of-date entries rebuilt."""
    rebuilt = []
    replaced = set()
    notes = []
    for found in matches:
        if found.state not in ('known', 'out of date'):
            continue
        sources = [entries[e] for e in found.entries]
        source = sources[0]
        if len({(entry.category, entry.reason) for entry in sources}) > 1:
            notes.append(f'{found.group.places[0]}: joined {len(sources)} entries; kept the category of the first '
                         f'({source.category})')
        group = found.group
        rebuilt.append(Group(list(group.places), list(group.keys), group.kind, group.tokens, [],
                             source.category, source.reason, dict(source.extra)))
        replaced.update(found.entries)
    lost = {(item.entry, place) for item in stale for place in item.places}
    for e, entry in enumerate(entries):
        if e in replaced:
            continue
        places = [place for place in entry.places if (e, place) not in lost]
        if len(places) < 2:
            continue
        keys = [(key, i, j) for key, i, j in entry.keys if entry.places[i] in places and entry.places[j] in places]
        if not keys:
            continue
        index = {place: number for number, place in enumerate(places)}
        keys = [(key, index[entry.places[i]], index[entry.places[j]]) for key, i, j in keys]
        rebuilt.append(dataclasses.replace(entry, places=places, keys=sorted(keys)))
    return [sorted_entry(entry) for entry in rebuilt], notes


# --- Levels ------------------------------------------------------------------

@dataclasses.dataclass
class Result:
    level: str
    groups: list
    entries: list
    matches: list
    stale: list
    components: Components
    out: Path = None
    paths: Paths = None

    def counts(self):
        counts = {state: 0 for state in (*STATES, 'reported')}
        for found in self.matches:
            counts[found.state] += 1
        counts['stale'] = len(self.stale)
        return counts

    @property
    def failed(self):
        counts = self.counts()
        return self.level == 'gate' and any(counts[state] for state in FAILING)


def scan(paths, level, program):
    """Run jscpd for `level` and match its groups against the baseline."""
    components = load_components(paths)
    entries = load_baseline(paths)
    out = run_jscpd(paths, level, program, components)
    return evaluate(paths, level, read_pairs(out, paths.root), entries, components, out)


def evaluate(paths, level, pairs, entries, components, out=None):
    gate_pairs = [pair for pair in pairs if pair.kind in GATE_KINDS]
    other_pairs = [pair for pair in pairs if pair.kind not in GATE_KINDS]
    groups = groups_from_pairs(gate_pairs) + groups_from_pairs(other_pairs)
    for group in groups:
        for place in group.places:
            components.of(place.file)   # every copy belongs to a component
    matches, stale = match(groups, entries)
    return Result(level, groups, entries, matches, stale, components, out, paths)


def accept_command(place):
    return (f'python tools/dup.py accept {place.file}:{place.start} --category <category> --reason "<why>" '
            '(tools/dup/README.md lists the categories), or remove the copy')


def gate_lines(result):
    """What the gate prints: each failing copy with its places and its fix."""
    lines = []
    for found in result.matches:
        group = found.group
        if found.state == 'new':
            places = found.new_places if found.entries else group.places
            what = 'a new place of a known copy' if found.entries else 'a new copy'
            lines.append(f'new: {what}, {group.kind}, {group.tokens} tokens')
            lines += [f'  {place}{"  (new)" if place in places and found.entries else ""}' for place in group.places]
            lines.append(f'  fix: {accept_command(places[0])}')
        elif found.state == 'grown':
            recorded = max(result.entries[e].tokens for e in found.entries)
            lines.append(f'grown: {group.kind}, {group.tokens} tokens (recorded {recorded})')
            lines += [f'  {place}' for place in group.places]
            lines.append(f'  fix: shrink the copy, or {accept_command(group.places[0])}')
    for item in result.stale:
        entry = result.entries[item.entry]
        what = 'no copy matches this baseline entry' if item.whole else 'baseline places no copy matches'
        lines.append(f'stale: {what} ({entry.category})')
        lines += [f'  {place}' for place in item.places]
        lines.append('  fix: python tools/dup.py update (a removed copy leaves the baseline in the same change)')
    return lines


def summary_line(result):
    counts = result.counts()
    known = len([found for found in result.matches if found.group.kind in GATE_KINDS])
    text = (f'dup {result.level}: {known} copy groups; {counts["new"]} new, {counts["grown"]} grown, '
            f'{counts["stale"]} stale, {counts["out of date"]} out of date, {counts["known"]} known')
    if counts['reported']:
        text += f'; {counts["reported"]} near-miss groups reported'
    return text


def expired(entries, today=None):
    """Temporary entries whose expiry date has passed (an event never expires here)."""
    today = today or datetime.date.today()
    found = []
    for entry in entries:
        when = entry.extra.get('expires', '') if entry.category == 'temporary' else ''
        try:
            if when and datetime.date.fromisoformat(when.strip()) < today:
                found.append(entry)
        except ValueError:
            continue
    return found


# --- Reports (design §7, D-21) -----------------------------------------------

TEXT_REPORT = 'dup-report.txt'
JSON_OUT = 'dup-report.json'
SUMMARY = 'summary.md'
CROSS = '(cross-component)'


def line_counts(paths):
    """{file: lines} for the scanned files, for the duplicated-line percentages."""
    counts = {}
    for path in scanned_files(paths):
        try:
            data = (paths.root / path).read_bytes()
        except OSError:
            continue
        counts[path] = data.count(b'\n') + (1 if data and not data.endswith(b'\n') else 0)
    return counts


def group_components(result, group):
    return sorted({result.components.of(place.file) for place in group.places})


def entry_category(result, found):
    return result.entries[found.entries[0]].category if found.entries else ''


def report_rows(result):
    """(components, cross, found) for each group, cross-component first, then by component and place."""
    rows = []
    for found in result.matches:
        names = group_components(result, found.group)
        rows.append((names, len(names) > 1, found))
    return sorted(rows, key=lambda row: (not row[1], row[0], row[2].group.places))


def text_line(found, category):
    group = found.group
    places = ' ~ '.join(f'{place}{"*" if place in found.new_places and found.entries else ""}'
                        for place in group.places)
    tail = f' [{category}]' if category else ''
    return f'  {places}  {group.kind} {group.tokens}t  {found.state}{tail}'


def render_text(result):
    """The agents' report: one line per group, grouped by component, cross-component first."""
    lines = [summary_line(result),
             'Each line: places (file:lines, * = a new place of a known copy) ~ ..., kind, tokens, state '
             '[baseline category]. Cross-component copies usually belong in a shared library.']
    section = None
    for names, cross, found in report_rows(result):
        heading = f'## cross-component: {" ~ ".join(names)}' if cross else f'## {names[0]}'
        if heading != section:
            lines += ['', heading]
            section = heading
        lines.append(text_line(found, entry_category(result, found)))
    if result.stale:
        lines += ['', '## stale baseline places (run python tools/dup.py update)']
        for item in result.stale:
            entry = result.entries[item.entry]
            lines.append(f'  {" ~ ".join(str(place) for place in item.places)}  {entry.kind} {entry.tokens}t  '
                         f'stale [{entry.category}]')
    return '\n'.join(lines) + '\n'


def place_json(result, place):
    return {'file': place.file, 'lines': [place.start, place.end], 'component': result.components.of(place.file)}


def render_json(result):
    """Every group with kind, tokens, places, components, cross-component flag, state and category."""
    groups = []
    for names, cross, found in report_rows(result):
        entry = result.entries[found.entries[0]] if found.entries else None
        item = {'kind': found.group.kind, 'tokens': found.group.tokens,
                'places': [place_json(result, place) for place in found.group.places],
                'components': names, 'cross_component': cross, 'state': found.state,
                'category': entry.category if entry else None,
                'keys': [{'key': key, 'places': [i, j]} for key, i, j in found.group.keys]}
        if found.entries and found.new_places:
            item['new_places'] = [place_json(result, place) for place in found.new_places]
        if entry and entry.reason:
            item['reason'] = entry.reason
        groups.append(item)
    stale = [{'places': [place_json(result, place) for place in item.places], 'whole_entry': item.whole,
              'kind': result.entries[item.entry].kind, 'category': result.entries[item.entry].category}
             for item in result.stale]
    data = {'level': result.level, 'counts': result.counts(), 'groups': groups, 'stale': stale}
    if result.level != 'gate':
        data['expired'] = [{'places': [place_json(result, place) for place in entry.places],
                            'issue': entry.extra.get('issue'), 'expires': entry.extra.get('expires')}
                           for entry in expired(result.entries)]
    return json.dumps(data, indent=1) + '\n'


def duplicated_lines(places):
    """Lines covered by `places`, overlaps counted once."""
    covered = {}
    for place in places:
        covered.setdefault(place.file, set()).update(range(place.start, place.end + 1))
    return sum(len(lines) for lines in covered.values())


def render_summary(result, counts):
    """The job summary: per component, groups, duplicated lines, existing entries and the change."""
    totals = result.counts()
    gate = [found for found in result.matches if found.group.kind in GATE_KINDS]
    lines = [f'### Duplication ({result.level})', '']
    verdict = ('**Fails**' if result.failed else 'Passes') if result.level == 'gate' else 'Reports only'
    lines.append(f'{verdict}: {totals["new"]} new, {totals["grown"]} grown, {totals["stale"]} stale; '
                 f'{len(gate)} copy groups ({totals["known"]} known, {totals["out of date"]} out of date, '
                 f'{len(result.entries)} in the baseline).')
    if totals['reported']:
        lines[-1] += f' {totals["reported"]} near-miss groups reported.'
    all_lines = sum(counts.values())
    if all_lines:
        share = 100 * duplicated_lines([place for found in gate for place in found.group.places]) / all_lines
        lines[-1] += f' {share:.1f}% of {all_lines} scanned lines are in copies.'
    rows = {}

    def row(name):
        return rows.setdefault(name, {'groups': 0, 'places': [], 'existing': 0, 'change': {}})

    for found in gate:
        names = group_components(result, found.group)
        for name in names:
            item = row(name)
            item['groups'] += 1
            item['places'] += [place for place in found.group.places if result.components.of(place.file) == name]
            if found.state != 'known':
                item['change'][found.state] = item['change'].get(found.state, 0) + 1
        if len(names) > 1:
            item = row(CROSS)
            item['groups'] += 1
            if found.state != 'known':
                item['change'][found.state] = item['change'].get(found.state, 0) + 1

    def names_of(places):
        names = sorted({result.components.of(place.file) for place in places})
        return names + [CROSS] if len(names) > 1 else names

    for entry in result.entries:
        if entry.category == 'existing':
            for name in names_of(entry.places):
                row(name)['existing'] += 1
    for item in result.stale:
        for name in names_of(result.entries[item.entry].places):
            change = row(name)['change']
            change['stale'] = change.get('stale', 0) + 1
    per_component = {}
    for file, number in counts.items():
        try:
            name = result.components.of(file)
        except DupError:
            continue
        per_component[name] = per_component.get(name, 0) + number
    lines += ['', '| Component | Copy groups | Duplicated lines | `existing` | Change against the baseline |',
              '|---|---:|---:|---:|---|']
    order = sorted(rows, key=lambda name: (name != CROSS, -rows[name]['groups'], name))
    for name in order:
        item = rows[name]
        dup_lines = duplicated_lines(item['places'])
        total = per_component.get(name)
        share = f'{dup_lines} ({100 * dup_lines / total:.1f}%)' if total else (str(dup_lines) if dup_lines else '')
        change = ', '.join(f'{number} {state}' for state, number in sorted(item['change'].items())) or 'none'
        lines.append(f'| {name} | {item["groups"]} | {share} | {item["existing"] or ""} | {change} |')
    if result.level != 'gate':
        for entry in expired(result.entries):
            lines += ['', f'Expired temporary entry: {entry.places[0]} ({entry.extra.get("issue")}, '
                      f'expires {entry.extra.get("expires")})']
    lines += ['', 'Details: `dup-report.txt` and `dup-report.json` in the dup reports artifact '
              '(`build/dup/<level>/` locally).']
    return '\n'.join(lines) + '\n'


def write_reports(result, counts=None):
    """dup-report.txt, dup-report.json and summary.md beside jscpd's JSON and SARIF reports."""
    counts = line_counts(result.paths) if counts is None else counts
    for name, text in ((TEXT_REPORT, render_text(result)), (JSON_OUT, render_json(result)),
                       (SUMMARY, render_summary(result, counts))):
        (result.out / name).write_text(text, encoding='utf-8', newline='\n')


# --- Commands ----------------------------------------------------------------

def parse_place(text, root):
    file, _, line = text.rpartition(':')
    if not file or not line.isdigit():
        raise DupError(f'{text}: expected FILE:LINE')
    return normalize(file, root), int(line)


def accept(paths, result, where, category, reason, extra):
    """The baseline with the failing group at `where` recorded under `category`."""
    if category == 'existing':
        raise DupError('accept refuses existing: give the copy a real category (tools/dup/README.md)')
    extra = {name: value for name, value in extra.items() if value}
    problems = field_problems(category, reason, extra)
    if problems:
        raise DupError('; '.join(problems))
    file, line = parse_place(where, paths.root)
    hits = [found for found in result.matches if any(place.covers(file, line) for place in found.group.places)
            and found.group.kind in GATE_KINDS]
    if not hits:
        raise DupError(f'{file}:{line} is in no copy the gate finds')
    failing = [found for found in hits if found.state in ('new', 'grown')]
    if not failing:
        raise DupError(f'{file}:{line} is a known copy already ({hits[0].state}); nothing to accept')
    found = failing[0]
    group = found.group
    kept = [entry for e, entry in enumerate(result.entries) if e not in found.entries]
    kept.append(Group(list(group.places), list(group.keys), group.kind, group.tokens, [], category,
                      reason.strip(), extra))
    return [sorted_entry(entry) for entry in kept]


def main(argv=None, out=None):
    out = out or sys.stdout
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('command', choices=('gate', 'nightly', 'deep', 'update', 'accept'))
    parser.add_argument('where', nargs='?', help='accept: FILE:LINE of the copy')
    parser.add_argument('--init', action='store_true', help="update: record today's copies as existing")
    parser.add_argument('--category', choices=CATEGORIES)
    parser.add_argument('--reason', default='')
    parser.add_argument('--measurement', default='')
    parser.add_argument('--issue', default='')
    parser.add_argument('--expires', default='')
    parser.add_argument('--jscpd', help='the jscpd program (default: tools/validation/workspace.py finds it)')
    parser.add_argument('--root', type=Path, default=ROOT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    paths = Paths(root=args.root.resolve())
    try:
        if args.command == 'accept' and (not args.where or not args.category):
            raise DupError('accept needs FILE:LINE and --category')
        if args.command == 'update' and args.init and paths.baseline.exists():
            raise DupError(f'{paths.baseline} exists; update --init records only the first baseline')
        level = args.command if args.command in LEVEL_ARGS else 'gate'
        result = scan(paths, level, jscpd_program(args.jscpd))
        if args.command == 'update':
            if args.init:
                entries = [sorted_entry(found.group) for found in result.matches if found.group.kind in GATE_KINDS]
                notes = []
            else:
                entries, notes = refreshed(result.entries, result.matches, result.stale)
            save_baseline(paths, entries)
            for note in notes:
                print(f'note: {note}', file=out)
            counts = result.counts()
            print(f'dup update: {len(entries)} groups in {paths.baseline.relative_to(paths.root).as_posix()} '
                  f'({counts["out of date"]} refreshed, {counts["stale"]} stale dropped; '
                  f'{counts["new"]} new and {counts["grown"]} grown left for accept)', file=out)
            return 0
        if args.command == 'accept':
            entries = accept(paths, result, args.where, args.category, args.reason,
                             {'measurement': args.measurement, 'issue': args.issue, 'expires': args.expires})
            save_baseline(paths, entries)
            print(f'dup accept: recorded {args.where} as {args.category}', file=out)
            return 0
        write_reports(result)
        for line in gate_lines(result) if level == 'gate' else []:
            print(line, file=out)
        if level != 'gate':
            for entry in expired(result.entries):
                print(f'expired: temporary since {entry.extra["expires"]}: {entry.places[0]} ({entry.extra["issue"]})',
                      file=out)
        print(summary_line(result), file=out)
        print(f'reports: {result.out.relative_to(paths.root).as_posix()}/', file=out)
        return 1 if result.failed else 0
    except DupError as error:
        print(f'dup: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
