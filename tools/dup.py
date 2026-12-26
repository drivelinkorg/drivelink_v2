#!/usr/bin/env python3
"""The duplication gate: jscpd's copies against a baseline (tools/dup/README.md).

    python tools/dup.py gate                 exact and renamed copies; exit 1 on new, grown, changed or stale
    python tools/dup.py nightly | deep       adds near-miss (and semantic) copies; reports only
                                             (deep: each group's co-change count and priority score)
    python tools/dup.py update [--init]      refresh the baseline (--init: record today's copies)
    python tools/dup.py accept FILE:LINE --category C --reason TEXT [--measurement TEXT]
                                             [--issue URL --expires WHEN]
    python tools/dup.py issue LEVEL --current FILE [--run-url URL]
                                             the tracking issue's body (and a comment) from a level's reports
    python tools/dup.py mcp                  jscpd's MCP server on the repo, over stdio
    python tools/dup.py jscpd -- ARGS        the pinned jscpd with tools/dup/jscpd.json unless ARGS give a config

Each level writes jscpd's JSON and SARIF reports and this tool's reports
(dup-report.txt, dup-report.json, summary.md) under build/dup/<level>/; the
nightly and deep levels add jscpd's HTML report under html/. jscpd reports a
group of three or more copies as pairs that share one copy, so the pairs are
joined into groups first and the baseline holds one entry per group
(plans/code_duplication/design.md §5, code_duplication/D-23). The baseline has
no line numbers: every command but issue, mcp and jscpd also scans the commit
the change starts from (--base REV, DRIVELINK_DUP_BASE, or where the branch
left origin/main), which has them (code_duplication/D-62).

Python 3 and PyYAML only. Exit 0 when the gate passes, 1 when it fails, 2 when
it cannot run.
"""
import argparse
import collections
import ctypes
import dataclasses
import datetime
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
from concurrent.futures import ThreadPoolExecutor

ROOT = Path(__file__).resolve().parent.parent
DUP_DIR = 'tools/dup'
CONFIG = 'jscpd.json'
COMPONENTS = 'components.yaml'
BASELINE = 'baseline.yaml'
BASELINE_VERSION = 2
BASE_VARIABLE = 'DRIVELINK_DUP_BASE'
BASE_PAIRS = 'pairs.json'         # the base commit's copies, in build/dup/base
BASE_FORMAT = 1                   # raise it when scan_base keeps something else
OUT_DIR = 'build/dup'
REPORT_NAME = 'jscpd-report'      # the level's own jscpd run
GATE_NAME = 'jscpd-gate'          # nightly and deep: the gate's run, for the baseline state
HISTORY_NAME = 'jscpd-history'    # deep: the gate's run over recent commits (--history)
JSON_REPORT = REPORT_NAME + '.json'
SARIF_REPORT = REPORT_NAME + '.sarif'
HTML_DIR = 'html'
KEY = 'jscpdCloneHash/v1'
HISTORY_LIMIT = 30                # commits in the deep level's trend
HISTORY_NOTE = 'jscpd-history.reason.txt'   # deep: why the history pass gave no trend (run_jscpd)

GATE_KINDS = ('exact', 'renamed')
REPORTED_KINDS = ('similar', 'semantic')   # near-miss and semantic: reported, never gated
# The near-miss and semantic presets (code_duplication/D-29). They report, never fail. No gap
# merging: its copies are the gate's, merged (design §12). Similar functions at
# 0.8; semantic copies at 0.6 across languages and 0.825 within one.
LEVEL_ARGS = {
    'gate': [],
    'nightly': ['--similarity=0.8'],
    'deep': ['--similarity=0.8', '--semantic', '--semantic-threshold', '0.6', '--semantic-same-threshold', '0.825'],
}
# jscpd's ast method sizes functions by syntax nodes, not minTokens; the
# reports drop its copies under the gate's 50 tokens (code_duplication/D-22, code_duplication/D-29).
AST_MIN_TOKENS = 50
# The embedding model of the deep level (jscpd 5.4.4's default, code_duplication/D-28): where
# jscpd keeps it and the files a finished download leaves (models.rs).
MODEL_ID = 'nomic-ai/CodeRankEmbed'
MODEL_REVISION = '3c4b60807d71f79b43f3c4363786d9493691f8b1'
MODEL_FILES = ('config.json', 'tokenizer.json', 'model.safetensors', '.verified')
MODEL_MB = 548
CATEGORIES = ('existing', 'per-mcu-hot-path', 'test-arrange', 'coincidental', 'independent-implementation',
              'hardware-sequence', 'disproportionate-cost', 'temporary')
# The fields each category needs besides `reason` (design §6).
CATEGORY_FIELDS = {'per-mcu-hot-path': ('measurement',), 'temporary': ('issue', 'expires')}
OPTIONAL_FIELDS = ('measurement', 'issue', 'expires')
# Files with these suffixes are checked against components.yaml: every
# format jscpd.json scans, a superset of what jscpd reads.
SCANNED_SUFFIXES = ('.c', '.h', '.cpp', '.cc', '.cxx', '.hpp', '.hh', '.hxx', '.py', '.ts', '.mts', '.cts',
                    '.js', '.mjs', '.cjs', '.qml', '.astro')
# changed: this change edited a recorded copy, so its entry needs `update`. out of date: the entry
# was already behind (or missing) on the base commit, so it is not this change's to fix.
STATES = ('new', 'grown', 'changed', 'stale', 'out of date', 'known')
FAILING = ('new', 'grown', 'changed', 'stale')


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
        return f'{self.file}:{self.start}-{self.end}' if self.start else self.file   # 0: lines not known


@dataclasses.dataclass(frozen=True)
class Pair:
    kind: str
    tokens: int
    a: Place
    b: Place
    key: str = ''
    format: str = ''
    similarity: float = None   # near-miss and semantic copies
    method: str = ''           # near-miss: gap or ast


@dataclasses.dataclass
class Group:
    """Copies of one code block: its places and the pairs that join them."""
    places: list
    keys: list            # [(key, i, j)], i < j index places
    kind: str
    tokens: int
    pairs: list = dataclasses.field(default_factory=list)
    # Near-miss and semantic groups only:
    similarity: float = None   # the highest of its pairs
    methods: tuple = ()        # near-miss: gap, ast
    # Deep level only (code_duplication/D-30, code_duplication/D-31):
    cochanges: int = None      # commits that changed two or more of its copies
    score: float = None        # its priority (score_groups)
    reasons: tuple = ()        # the signals behind the score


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
        scores = [pair.similarity for pair in joined if pair.similarity is not None]
        methods = tuple(sorted({pair.method for pair in joined if pair.method}))
        groups.append(Group(places, keys, kind, max(pair.tokens for pair in joined), joined,
                            similarity=max(scores) if scores else None, methods=methods))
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
    critical: tuple = ()   # path prefixes of the critical areas (the deep level's score, code_duplication/D-31)

    def matches(self, path):
        """(depth, name) for each prefix that holds `path`."""
        parts = path.split('/')
        found = []
        for prefix, name in self.prefixes:
            folders = prefix.rstrip('/').split('/')
            if len(parts) <= len(folders):
                continue
            star = None
            for want, have in zip(folders, parts, strict=False):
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
    if not isinstance(data, dict) or set(data) - {'components', 'isolated', 'critical'}:
        raise DupError(f'{where}: expected the keys components, isolated and critical')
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
    critical = data.get('critical') or []
    if not isinstance(critical, list) or not all(isinstance(path, str) and path for path in critical):
        raise DupError(f'{where}: critical must list path prefixes')
    return Components(tuple(prefixes.items()), tuple(isolated), tuple(critical))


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


def repo_files(root):
    """Repo-relative paths of the files git tracks and the new ones it doesn't ignore (jscpd reads
    those too), or of every file outside git."""
    done = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'],
                          cwd=root, capture_output=True)
    if done.returncode == 0:
        return sorted({path for path in done.stdout.decode('utf-8', 'replace').split('\0') if path})
    return sorted(Path(folder, name).relative_to(root).as_posix()
                  for folder, _, names in os.walk(root) for name in names)


def ignored_folders(paths=None):
    """The folders jscpd.json ignores whole (`<folder>/**` with no other wildcard), for validate.py's inputs."""
    config = load_config(paths or Paths())
    return [pattern[:-3] for pattern in config.get('ignore', [])
            if pattern.endswith('/**') and not any(ch in pattern[:-3] for ch in '*?[')]


def scanned_files(paths, config=None, files=None):
    """The files of the repository in a scanned format that jscpd.json doesn't ignore."""
    config = load_config(paths) if config is None else config
    ignores = [glob_regex(pattern) for pattern in config.get('ignore', [])]
    files = repo_files(paths.root) if files is None else files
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


def jscpd_command(paths, program, components, *args):
    """jscpd with this repo's settings: the config, the isolated folders, then `args`."""
    argv = [str(program), '--config', str(paths.config)]
    if components.skip_isolated():
        argv += ['--skip-isolated', components.skip_isolated()]
    return argv + list(args)


def cache_root(environ=None, platform=None):
    """Where jscpd keeps its models and vectors: JSCPD_CACHE_DIR, else the platform's cache folder (cache.rs)."""
    environ = os.environ if environ is None else environ
    platform = sys.platform if platform is None else platform
    if environ.get('JSCPD_CACHE_DIR'):
        return Path(environ['JSCPD_CACHE_DIR'])
    if platform.startswith('win'):
        return Path(environ['LOCALAPPDATA'], 'jscpd', 'cache') if environ.get('LOCALAPPDATA') else None
    if platform == 'darwin':
        return Path(environ['HOME'], 'Library', 'Caches', 'jscpd') if environ.get('HOME') else None
    if environ.get('XDG_CACHE_HOME'):
        return Path(environ['XDG_CACHE_HOME'], 'jscpd')
    return Path(environ['HOME'], '.cache', 'jscpd') if environ.get('HOME') else None


CACHE_MAGIC = b'JSCPDEM1'
_MASK64 = (1 << 64) - 1
_P32_1, _P32_2, _P32_3 = 0x9E3779B1, 0x85EBCA77, 0xC2B2AE3D
_P64_1, _P64_2, _P64_3 = 0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9
_P64_4, _P64_5 = 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5
_P_MX1, _P_MX2 = 0x165667919E3779F9, 0x9FB21C651E98DF25
_XXH3_SECRET = bytes((
    0xB8, 0xFE, 0x6C, 0x39, 0x23, 0xA4, 0x4B, 0xBE, 0x7C, 0x01, 0x81, 0x2C, 0xF7, 0x21, 0xAD, 0x1C,
    0xDE, 0xD4, 0x6D, 0xE9, 0x83, 0x90, 0x97, 0xDB, 0x72, 0x40, 0xA4, 0xA4, 0xB7, 0xB3, 0x67, 0x1F,
    0xCB, 0x79, 0xE6, 0x4E, 0xCC, 0xC0, 0xE5, 0x78, 0x82, 0x5A, 0xD0, 0x7D, 0xCC, 0xFF, 0x72, 0x21,
    0xB8, 0x08, 0x46, 0x74, 0xF7, 0x43, 0x24, 0x8E, 0xE0, 0x35, 0x90, 0xE6, 0x81, 0x3A, 0x26, 0x4C,
    0x3C, 0x28, 0x52, 0xBB, 0x91, 0xC3, 0x00, 0xCB, 0x88, 0xD0, 0x65, 0x8B, 0x1B, 0x53, 0x2E, 0xA3,
    0x71, 0x64, 0x48, 0x97, 0xA2, 0x0D, 0xF9, 0x4E, 0x38, 0x19, 0xEF, 0x46, 0xA9, 0xDE, 0xAC, 0xD8,
    0xA8, 0xFA, 0x76, 0x3F, 0xE3, 0x9C, 0x34, 0x3F, 0xF9, 0xDC, 0xBB, 0xC7, 0xC7, 0x0B, 0x4F, 0x1D,
    0x8A, 0x51, 0xE0, 0x4B, 0xCD, 0xB4, 0x59, 0x31, 0xC8, 0x9F, 0x7E, 0xC9, 0xD9, 0x78, 0x73, 0x64,
    0xEA, 0xC5, 0xAC, 0x83, 0x34, 0xD3, 0xEB, 0xC3, 0xC5, 0x81, 0xA0, 0xFF, 0xFA, 0x13, 0x63, 0xEB,
    0x17, 0x0D, 0xDD, 0x51, 0xB7, 0xF0, 0xDA, 0x49, 0xD3, 0x16, 0x55, 0x26, 0x29, 0xD4, 0x68, 0x9E,
    0x2B, 0x16, 0xBE, 0x58, 0x7D, 0x47, 0xA1, 0xFC, 0x8F, 0xF8, 0xB8, 0xD1, 0x7A, 0xD0, 0x31, 0xCE,
    0x45, 0xCB, 0x3A, 0x8F, 0x95, 0x16, 0x04, 0x28, 0xAF, 0xD7, 0xFB, 0xCA, 0xBB, 0x4B, 0x40, 0x7E,
))


def xxh3_64(data):
    """XXH3 64-bit hash (default secret, seed 0), matching jscpd's xxhash_rust::xxh3::xxh3_64."""
    u32 = lambda buf, off: struct.unpack_from('<I', buf, off)[0]
    u64 = lambda buf, off: struct.unpack_from('<Q', buf, off)[0]
    mul_fold = lambda a, b: ((a * b) ^ ((a * b) >> 64)) & _MASK64
    mix16 = lambda doff, soff: mul_fold((u64(data, doff) ^ u64(_XXH3_SECRET, soff)) & _MASK64,
                                        (u64(data, doff + 8) ^ u64(_XXH3_SECRET, soff + 8)) & _MASK64)

    def avalanche(h):
        h = ((h ^ (h >> 37)) * _P_MX1) & _MASK64
        return (h ^ (h >> 32)) & _MASK64

    def xxh64_avalanche(h):
        h = ((h ^ (h >> 33)) * _P64_2) & _MASK64
        h = ((h ^ (h >> 29)) * _P64_3) & _MASK64
        return (h ^ (h >> 32)) & _MASK64

    def accum(acc, doff, soff):
        for i in range(8):
            val = u64(data, doff + i * 8)
            key = val ^ u64(_XXH3_SECRET, soff + i * 8)
            acc[i ^ 1] = (acc[i ^ 1] + val) & _MASK64
            acc[i] = (acc[i] + (key & 0xFFFFFFFF) * (key >> 32)) & _MASK64

    n = len(data)
    if n == 0:
        return xxh64_avalanche(u64(_XXH3_SECRET, 56) ^ u64(_XXH3_SECRET, 64))
    if n <= 3:
        combined = (data[0] << 16) | (data[n >> 1] << 24) | data[n - 1] | (n << 8)
        return xxh64_avalanche(combined ^ (u32(_XXH3_SECRET, 0) ^ u32(_XXH3_SECRET, 4)))
    if n <= 8:
        inp = (u32(data, n - 4) | (u32(data, 0) << 32)) ^ (u64(_XXH3_SECRET, 8) ^ u64(_XXH3_SECRET, 16))
        h = inp ^ (((inp << 49) | (inp >> 15)) & _MASK64) ^ (((inp << 24) | (inp >> 40)) & _MASK64)
        h = (h * _P_MX2) & _MASK64
        h = ((h ^ (((h >> 35) + n) & _MASK64)) * _P_MX2) & _MASK64
        return (h ^ (h >> 28)) & _MASK64
    if n <= 16:
        lo = u64(data, 0) ^ (u64(_XXH3_SECRET, 24) ^ u64(_XXH3_SECRET, 32))
        hi = u64(data, n - 8) ^ (u64(_XXH3_SECRET, 40) ^ u64(_XXH3_SECRET, 48))
        swapped = int.from_bytes(lo.to_bytes(8, 'little'), 'big')
        return avalanche((n + swapped + hi + mul_fold(lo, hi)) & _MASK64)
    if n <= 128:
        acc = (n * _P64_1) & _MASK64
        for limit, off in ((96, 48), (64, 32), (32, 16), (0, 0)):
            if n > limit:
                acc = (acc + mix16(off, off * 2) + mix16(n - off - 16, off * 2 + 16)) & _MASK64
        return avalanche(acc)
    if n <= 240:
        acc = (n * _P64_1) & _MASK64
        for i in range(8):
            acc = (acc + mix16(16 * i, 16 * i)) & _MASK64
        acc = avalanche(acc)
        for i in range(8, n // 16):
            acc = (acc + mix16(16 * i, 16 * (i - 8) + 3)) & _MASK64
        return avalanche((acc + mix16(n - 16, 119)) & _MASK64)
    acc = [_P32_3, _P64_1, _P64_2, _P64_3, _P64_4, _P32_2, _P64_5, _P32_1]
    stripes_per_block = (len(_XXH3_SECRET) - 64) // 8
    block_len = 64 * stripes_per_block
    nb_blocks = (n - 1) // block_len
    for block in range(nb_blocks):
        for stripe in range(stripes_per_block):
            accum(acc, block * block_len + stripe * 64, stripe * 8)
        for i in range(8):
            acc[i] = ((acc[i] ^ (acc[i] >> 47) ^ u64(_XXH3_SECRET, len(_XXH3_SECRET) - 64 + i * 8)) * _P32_1) & _MASK64
    for stripe in range(((n - 1) - block_len * nb_blocks) // 64):
        accum(acc, nb_blocks * block_len + stripe * 64, stripe * 8)
    accum(acc, n - 64, len(_XXH3_SECRET) - 71)
    result = (n * _P64_1) & _MASK64
    for i in range(4):
        result = (result + mul_fold(acc[2 * i] ^ u64(_XXH3_SECRET, 11 + 16 * i),
                                    acc[2 * i + 1] ^ u64(_XXH3_SECRET, 19 + 16 * i))) & _MASK64
    return avalanche(result)


def canonical_path(path, platform=None):
    """Match Rust's std::fs::canonicalize for jscpd's per-project cache key (cache.rs)."""
    platform = sys.platform if platform is None else platform
    if platform.startswith('win'):
        kernel32 = ctypes.windll.kernel32
        kernel32.CreateFileW.restype = ctypes.c_void_p
        kernel32.GetFinalPathNameByHandleW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32]
        kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel32.CreateFileW(str(path), 0, 7, None, 3, 0x02000000, None)
        if handle and handle != ctypes.c_void_p(-1).value:
            try:
                size = kernel32.GetFinalPathNameByHandleW(handle, None, 0, 0)
                if size:
                    buf = ctypes.create_unicode_buffer(size)
                    if kernel32.GetFinalPathNameByHandleW(handle, buf, size, 0):
                        return buf.value
            finally:
                kernel32.CloseHandle(handle)
    return os.path.realpath(path)


def embeddings_dir(cache, root, canonical=None):
    """jscpd's vector cache folder for scanning `root`: <cache>/embeddings/<slug>-<xxh3_64> (cache.rs)."""
    canon = canonical_path(root) if canonical is None else canonical
    name = re.split(r'[\\/]', canon.rstrip('/\\'))[-1] or 'project'
    slug = ''.join(c if c.isascii() and (c.isalnum() or c in '.-') else '_' for c in name)[:40]
    return Path(cache, 'embeddings', f'{slug}-{xxh3_64(canon.encode("utf-8")):016x}')


def worktree_roots(root):
    """Git worktree roots of `root`'s repository, primary checkout first; [] outside git."""
    if not (Path(root) / '.git').exists():
        return []
    text = git_text(root, 'worktree', 'list', '--porcelain')
    if not text:
        return []
    return [Path(line[9:]) for line in text.splitlines() if line.startswith('worktree ')]


def is_valid_cache_file(path):
    """True when `path` starts with jscpd's JSCPDEM1 header and a non-zero dimension count."""
    try:
        with open(path, 'rb') as handle:
            header = handle.read(12)
    except OSError:
        return False
    return len(header) == 12 and header[:8] == CACHE_MAGIC and struct.unpack_from('<I', header, 8)[0] > 0


def copy_cache_atomic(src, dst):
    """Copy a vector cache file atomically, preserving its mtime."""
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.parent / f'.{dst.name}.{os.getpid()}.{uuid.uuid4().hex[:8]}.tmp'
    try:
        shutil.copy2(src, tmp)
        os.replace(tmp, dst)
    except OSError:
        tmp.unlink(missing_ok=True)
        raise


def seed_embeddings_cache(root, cache, worktrees=None, log=None):
    """Seed missing vector cache files for `root` from sibling git worktrees of the same repo."""
    if cache is None:
        return []
    worktrees = worktree_roots(root) if worktrees is None else list(worktrees)
    if len(worktrees) < 2:
        return []
    target = embeddings_dir(cache, root)
    candidates = {}
    for wt in worktrees:
        if not Path(wt).is_dir():
            continue
        folder = embeddings_dir(cache, wt)
        if folder == target or not folder.is_dir():
            continue
        for src in folder.glob('*.bin'):
            if not is_valid_cache_file(src):
                continue
            try:
                stat = src.stat()
            except OSError:
                continue
            rank = (stat.st_mtime_ns, stat.st_size)
            if src.name not in candidates or rank > candidates[src.name][0]:
                candidates[src.name] = (rank, src)
    seeded = []
    for name, (_, src) in sorted(candidates.items()):
        dst = target / name
        if is_valid_cache_file(dst):
            continue
        try:
            copy_cache_atomic(src, dst)
        except OSError:
            continue
        seeded.append(dst)
        if log is not None:
            print(f'dup deep: seeded {name} from {src.parent.name}', file=log)
    return seeded


def sync_embeddings_cache(root, cache, worktrees=None):
    """Refresh the primary checkout's vector cache from this worktree after a deep run."""
    if cache is None:
        return []
    worktrees = worktree_roots(root) if worktrees is None else list(worktrees)
    if len(worktrees) < 2 or not Path(worktrees[0]).is_dir():
        return []
    target = embeddings_dir(cache, root)
    primary = embeddings_dir(cache, worktrees[0])
    if target == primary or not target.is_dir():
        return []
    synced = []
    for src in sorted(target.glob('*.bin')):
        if not is_valid_cache_file(src):
            continue
        dst = primary / src.name
        try:
            if is_valid_cache_file(dst) and dst.stat().st_mtime_ns >= src.stat().st_mtime_ns:
                continue
            copy_cache_atomic(src, dst)
            synced.append(dst)
        except OSError:
            continue
    return synced


def model_dir(root):
    return Path(root, 'models', MODEL_ID.replace('/', '--'), MODEL_REVISION)


def model_missing(root):
    """True when the deep level's model isn't downloaded (and verified) under `root`."""
    return root is None or not all((model_dir(root) / name).is_file() for name in MODEL_FILES)


def run_pass(paths, argv, out, name):
    """One jscpd run writing `name`.json and .sarif (and any other reporter) into `out`."""
    for suffix in ('.json', '.sarif', '.html'):
        (out / (name + suffix)).unlink(missing_ok=True)
    argv = [*argv, '--output', str(out), '--report-name', name, '.']
    try:
        done = subprocess.run(argv, cwd=paths.root, capture_output=True, text=True, errors='replace')
    except OSError as error:
        raise DupError(f'cannot run {argv[0]}: {error}') from None
    if done.returncode != 0 or not (out / (name + '.json')).is_file():
        tail = '\n'.join((done.stderr or done.stdout).strip().splitlines()[-10:])
        raise DupError(f'jscpd exited {done.returncode} without {name}.json in {out}:\n{tail}')
    return done


def run_jscpd(paths, level, program, components, log=None):
    """Every jscpd run of a level into build/dup/<level>/; the folder of its reports.

    The gate is one run. The nightly and deep levels run the gate's settings
    too (jscpd-gate.*), because their near-miss search merges some exact and
    renamed copies into bigger similar ones, so the baseline state comes from
    the gate's own copies; their own run adds the HTML report. Deep also
    downloads the model when it is missing and runs the gate's settings over
    recent commits for the trend (jscpd-history.json).
    """
    log = log or sys.stdout
    out = paths.level_dir(level)
    out.mkdir(parents=True, exist_ok=True)
    base = jscpd_command(paths, program, components)
    if level == 'gate':
        run_pass(paths, [*base, '--reporters', 'json,sarif'], out, REPORT_NAME)
        return out
    run_pass(paths, [*base, '--reporters', 'json,sarif'], out, GATE_NAME)
    extra = []
    cache = cache_root() if level == 'deep' else None
    if level == 'deep':
        if model_missing(cache):
            where = model_dir(cache) if cache else 'the jscpd cache folder'
            print(f'dup deep: downloading the embedding model {MODEL_ID} ({MODEL_MB} MB) into {where}', file=log)
            extra.append('--semantic-download')
        seed_embeddings_cache(paths.root, cache, log=log)
    run_pass(paths, [*base, '--reporters', 'json,sarif,html', *LEVEL_ARGS[level], *extra], out, REPORT_NAME)
    if level == 'deep':
        sync_embeddings_cache(paths.root, cache)
    html = out / HTML_DIR
    html.mkdir(exist_ok=True)
    if (out / (REPORT_NAME + '.html')).is_file():
        os.replace(out / (REPORT_NAME + '.html'), html / 'index.html')
    if level == 'deep':
        (out / (HISTORY_NAME + '.json')).unlink(missing_ok=True)
        (out / HISTORY_NOTE).unlink(missing_ok=True)
        try:
            run_pass(paths, [*base, '--reporters', 'json', f'--history-limit={HISTORY_LIMIT}', '--history'], out,
                     HISTORY_NAME)
        except DupError as error:   # no history, or a commit jscpd can't check out: the reports go without it
            print(f'dup deep: no trend: {error}', file=log)
            (out / HISTORY_NOTE).write_text(history_reason(error) + '\n', encoding='utf-8', newline='\n')
    return out


def history_reason(error):
    """One line on why the history pass failed: git's `error:` line, else the last line jscpd printed.

    git names the cause in `error:` and ends with a general `fatal:` line.
    """
    text = str(error)
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    code = text.split(' without ', 1)[0].replace('jscpd exited', 'jscpd --history exited', 1) if lines else ''
    printed = lines[1:]
    cause = next((line for line in printed if line.startswith('error: ')), printed[-1] if printed else '')
    reason = f'{code}: {cause}' if cause else (lines[0] if lines else 'jscpd --history failed')
    return reason if len(reason) <= 200 else reason[:197] + '...'


def sarif_place(location, root):
    physical = location['physicalLocation']
    region = physical['region']
    return Place(normalize(physical['artifactLocation']['uri'], root), int(region['startLine']),
                 int(region['endLine']))


def read_pairs(out, root=None, name=REPORT_NAME):
    """jscpd's JSON duplicates joined with their SARIF keys, by file pair and lines."""
    try:
        data = json.loads((Path(out) / (name + '.json')).read_text(encoding='utf-8'))
        sarif = json.loads((Path(out) / (name + '.sarif')).read_text(encoding='utf-8'))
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
        similarity = duplicate.get('similarity')
        pairs.append(Pair(kind, int(duplicate.get('tokens', 0)), min(a, b), max(a, b), key,
                          duplicate.get('format', ''), float(similarity) if similarity is not None else None,
                          duplicate.get('method') or ''))
    return pairs


def read_history_note(out, trend):
    """Why the deep level has no trend; '' when it has one."""
    if trend:
        return ''
    try:
        note = (Path(out) / HISTORY_NOTE).read_text(encoding='utf-8').strip()
    except OSError:
        note = ''
    return note or 'jscpd --history found no commits'


def read_history(out):
    """The deep level's trend: [{commit, date, subject, clones, percentage}], oldest first; [] without one."""
    try:
        data = json.loads((Path(out) / (HISTORY_NAME + '.json')).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return []
    points = []
    for point in (data.get('history') or {}).get('points') or []:
        points.append({'commit': point.get('short') or str(point.get('commit', ''))[:7],
                       'date': point.get('date', ''), 'subject': point.get('subject', ''),
                       'clones': point.get('clones'), 'percentage': round(float(point.get('percentage') or 0), 2)})
    return points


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


@dataclasses.dataclass
class Entry:
    """One copy group the baseline records. It has no lines: the base commit's scan gives them (compare)."""
    files: list           # one per copy, sorted; a file with two copies is listed twice
    keys: list            # the SARIF keys of its pairs, sorted
    kind: str
    tokens: int
    category: str = 'existing'
    reason: str = ''
    extra: dict = dataclasses.field(default_factory=dict)   # measurement, issue, expires

    @property
    def signature(self):
        return tuple(self.files), tuple(self.keys)

    @property
    def review(self):
        return self.category, self.reason, tuple(sorted(self.extra.items()))


def signature(group):
    """What identifies a scanned group in the baseline: its files and its pairs' keys."""
    return tuple(sorted(place.file for place in group.places)), tuple(sorted(key for key, _, _ in group.keys))


def entry_of(group, category='existing', reason='', extra=None):
    files, keys = signature(group)
    return Entry(list(files), list(keys), group.kind, group.tokens, category, reason, dict(extra or {}))


def load_baseline(paths):
    """The baseline's entries, checked; [] when there is no baseline file."""
    if not paths.baseline.is_file():
        return []
    data = load_yaml(paths.baseline)
    where = paths.baseline
    if not isinstance(data, dict) or data.get('version') != BASELINE_VERSION \
            or not isinstance(data.get('groups', []), list):
        raise DupError(f'{where}: expected version: {BASELINE_VERSION} and a groups list')
    entries = []
    for number, raw in enumerate(data.get('groups') or []):
        def bad(message, number=number):
            return DupError(f'{where}: groups[{number}]: {message}')
        if not isinstance(raw, dict):
            raise bad('not a mapping')
        unknown = set(raw) - {'kind', 'tokens', 'files', 'keys', 'category', 'reason', *OPTIONAL_FIELDS}
        if unknown:
            raise bad(f'unknown fields {", ".join(sorted(unknown))}')
        if raw.get('kind') not in GATE_KINDS:
            raise bad(f'kind must be one of {", ".join(GATE_KINDS)}')
        if not isinstance(raw.get('tokens'), int) or raw['tokens'] <= 0:
            raise bad('tokens must be a positive number')
        files, keys = raw.get('files'), raw.get('keys')
        if not (isinstance(files, list) and len(files) >= 2 and all(isinstance(file, str) and file for file in files)):
            raise bad('needs two or more files, one per copy')
        if not (isinstance(keys, list) and keys and all(isinstance(key, str) and key for key in keys)):
            raise bad('needs the keys of its pairs, as strings')
        category = raw.get('category', 'existing')
        reason = raw.get('reason') or ''
        extra = {name: str(raw[name]) for name in OPTIONAL_FIELDS if name in raw}
        problems = field_problems(category, reason, extra)
        if problems:
            raise bad('; '.join(problems))
        entries.append(Entry(sorted(normalize(file) for file in files), sorted(keys), raw['kind'], raw['tokens'],
                             category, reason, extra))
    return entries


def quoted(text):
    """A YAML scalar: plain for simple paths, double-quoted (JSON) otherwise."""
    if re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_./+-]*', text) and not re.fullmatch(r'[0-9._+-]+', text) \
            and text.casefold() not in ('true', 'false', 'yes', 'no', 'on', 'off', 'null', 'y', 'n'):
        return text
    return json.dumps(text, ensure_ascii=False)


def dump_baseline(entries):
    lines = ['# The known copy groups of the duplication gate (tools/dup/README.md).',
             '# Written by tools/dup.py update and accept; edit only categories and their fields.',
             f'version: {BASELINE_VERSION}', 'groups:' if entries else 'groups: []']
    for entry in sorted(entries, key=lambda entry: (entry.signature, entry.review)):
        lines += [f'  - kind: {entry.kind}', f'    tokens: {entry.tokens}', '    files:']
        lines += [f'      - {quoted(file)}' for file in entry.files]
        lines.append('    keys:')
        lines += [f'      - {json.dumps(key)}' for key in entry.keys]
        lines += [f'    category: {entry.category}', f'    reason: {json.dumps(entry.reason, ensure_ascii=False)}']
        lines += [f'    {name}: {json.dumps(entry.extra[name], ensure_ascii=False)}'
                  for name in OPTIONAL_FIELDS if name in entry.extra]
    return '\n'.join(lines) + '\n'


def save_baseline(paths, entries):
    paths.baseline.write_text(dump_baseline(entries), encoding='utf-8', newline='\n')


# --- The base commit (code_duplication/D-62) ----------------------------------------------------

@dataclasses.dataclass
class Base:
    """The commit a change starts from: its copy groups, with their lines, and its baseline."""
    groups: list
    entries: list
    diff: dict = dataclasses.field(default_factory=dict)   # what the change did to its files (read_diff)

    def now(self, place):
        """Where the change left `place`, with any edit of its lines, or None when it is gone.

        An end inside rewritten lines keeps its distance from that end of them.
        """
        file, hunks = self.diff.get(place.file, (place.file, ()))
        start, end, shift = None, None, 0
        for old, count, new, added in hunks:   # git diff -U0: `count` lines from `old` became `added` from `new`
            last = old + count - 1 if count else old
            if start is None and count and old <= place.start <= last:
                start = new + place.start - old if added else new + 1
            elif start is None and place.start <= last:
                start = place.start + shift
            if count and old <= place.end <= last:
                end = new + added - 1 - (last - place.end) if added else new
                break
            if place.end <= last:
                break
            shift += added - count
        start = place.start + shift if start is None else start
        end = place.end + shift if end is None else end
        return Place(file, start, end) if file and start <= end else None


def git_bytes(root, *args, stdin=None):
    """git's output, or None when it fails."""
    try:
        done = subprocess.run(['git', *args], cwd=root, input=stdin, capture_output=True)
    except OSError:
        return None
    return done.stdout if done.returncode == 0 else None


def base_commit(root, rev=None):
    """The commit to compare with, or None without one.

    `rev` or DRIVELINK_DUP_BASE names it (CI: HEAD^1, the branch a PR's merge commit goes into);
    otherwise it is where this branch left origin/main.
    """
    rev = rev or os.environ.get(BASE_VARIABLE)
    top = git_bytes(root, 'rev-parse', '--show-toplevel')
    if top is None or Path(top.decode('utf-8', 'replace').strip()).resolve() != Path(root).resolve():
        if rev:
            raise DupError(f'no base commit {rev}: {root} is not the top folder of a git checkout')
        return None
    if rev:
        commit = git_bytes(root, 'rev-parse', '--verify', '--quiet', f'{rev}^{{commit}}')
        if commit is None:
            raise DupError(f'no base commit {rev} here (a shallow clone needs its parent: fetch-depth 2)')
    else:
        commit = git_bytes(root, 'merge-base', 'origin/main', 'HEAD')
    return commit.decode().strip() if commit else None


def read_diff(text):
    """{old path: (new path or None, [(old line, lines, new line, lines)])} of a `git diff -U0`."""
    files = {}
    old = new = None
    skip = 0               # the lines of the hunk being read, which can look like headers
    for line in text.split('\n'):
        if skip and line[:1] in ('-', '+'):
            skip -= 1
        elif line.startswith('diff --git '):
            old = new = None
        elif line.startswith(('--- a/', 'rename from ')):
            old = line.split(' ', 1)[1][2:] if line.startswith('---') else line[len('rename from '):]
            old = old.rstrip('\t')
        elif line.startswith(('+++ ', 'rename to ')):
            new = line[len('rename to '):] if line.startswith('rename') else line[6:] if line[4:6] == 'b/' else None
            if old:
                files.setdefault(old, (new.rstrip('\t') if new else None, []))
        elif line.startswith('@@ ') and old in files:
            sizes = re.match(r'@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@', line)
            hunk = [int(size) if size else 1 for size in sizes.groups()]
            files[old][1].append(tuple(hunk))
            skip = hunk[1] + hunk[3]
    return files


def write_tree(root, commit, folder):
    """The scanned files, .gitignore files and dup settings of `commit`, written under `folder`."""
    listed = git_bytes(root, 'ls-tree', '-r', '-z', commit)
    if listed is None:
        raise DupError(f'git ls-tree {commit} failed')
    files = []
    for line in listed.decode('utf-8', 'replace').split('\0'):
        if not line:
            continue
        info, path = line.split('\t', 1)
        mode, _, blob = info.split()
        if mode in ('100644', '100755') and (path.endswith(SCANNED_SUFFIXES) or path.startswith(DUP_DIR + '/')
                                             or PurePosixPath(path).name == '.gitignore'):
            files.append((path, blob))
    data = git_bytes(root, 'cat-file', '--batch', stdin=''.join(blob + '\n' for _, blob in files).encode())
    if data is None:
        raise DupError(f'git cat-file failed for {commit}')
    at = 0
    for path, _ in files:   # each object: "<id> blob <size>\n<bytes>\n"
        start = data.index(b'\n', at) + 1
        end = start + int(data[at:start].split()[2])
        target = Path(folder, path)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data[start:end])
        at = end + 1


def scan_base(paths, program, rev=None):
    """The base commit's groups and baseline, or None without a base commit.

    The commit is scanned with its own settings in a temporary folder outside the repo, whose
    .gitignore would hide it. build/dup/base/ keeps the reports until the commit or jscpd changes.
    """
    commit = base_commit(paths.root, rev)
    if commit is None:
        return None
    out = paths.level_dir('base')
    found = shutil.which(str(program))
    if found is None:
        raise DupError(f'cannot run {program}: not found')
    stamp = f'{commit} {Path(found).stat().st_size} {BASE_FORMAT}\n'
    kept, settings = out / 'base.txt', out / DUP_DIR
    if not (kept.is_file() and kept.read_text(encoding='utf-8') == stamp):
        out.mkdir(parents=True, exist_ok=True)
        kept.unlink(missing_ok=True)
        with tempfile.TemporaryDirectory(prefix='dup-base-') as folder:
            root = Path(folder).resolve()
            write_tree(paths.root, commit, root)
            tree = Paths(root=root, out=out)
            if not tree.config.is_file():
                return None   # a commit from before the gate
            done = run_jscpd(tree, 'gate', program, load_components(tree))
            pairs = read_pairs(done, root)
            settings.mkdir(parents=True, exist_ok=True)
            (settings / BASELINE).unlink(missing_ok=True)
            if tree.baseline.is_file():
                shutil.copy(tree.baseline, settings / BASELINE)
        save_pairs(out / BASE_PAIRS, pairs)
        kept.write_text(stamp, encoding='utf-8', newline='\n')
    groups = groups_from_pairs([pair for pair in load_pairs(out / BASE_PAIRS) if pair.kind in GATE_KINDS])
    kept_baseline = Paths(root=out)
    if kept_baseline.baseline.is_file() and (load_yaml(kept_baseline.baseline) or {}).get('version') != BASELINE_VERSION:
        entries = []   # the change that moves the baseline to this version
    else:
        entries = load_baseline(kept_baseline)
    diff = git_bytes(paths.root, '-c', 'core.quotepath=off', 'diff', '-U0', '-M', '--no-color', '--no-ext-diff',
                     '--src-prefix=a/', '--dst-prefix=b/', commit)
    if diff is None:
        raise DupError(f'git diff {commit} failed')
    return Base(groups, entries, read_diff(diff.decode('utf-8', 'replace')))


def save_pairs(path, pairs):
    rows = [[pair.kind, pair.tokens, *dataclasses.astuple(pair.a), *dataclasses.astuple(pair.b), pair.key]
            for pair in pairs]
    path.write_text(json.dumps(rows), encoding='utf-8', newline='\n')


def load_pairs(path):
    return [Pair(kind, tokens, Place(*rest[:3]), Place(*rest[3:6]), rest[6])
            for kind, tokens, *rest in json.loads(path.read_text(encoding='utf-8'))]


# --- Matching ----------------------------------------------------------------

@dataclasses.dataclass
class Match:
    group: Group
    entries: list          # indexes of the baseline entries it matches
    known: list            # per place of the group: True when the base commit or an entry holds it
    state: str             # one of STATES; 'reported' for near-miss kinds
    dropped: list = dataclasses.field(default_factory=list)   # its entries on the base that this change took out

    @property
    def new_places(self):
        return [place for place, known in zip(self.group.places, self.known, strict=True) if not known]


@dataclasses.dataclass
class Stale:
    entry: int             # index of the baseline entry
    places: list           # its places that are gone (all of them: no group matches it)
    whole: bool


def assign(edges):
    """{place: (origin, old place)}: every place gets an old place of its own, as many as can be.

    `edges` maps a place to its [(evidence, origin, old place)]; stronger evidence is taken first.
    """
    taken = {}

    def give(p, tried):
        for _, *source in sorted(edges[p], key=lambda edge: -edge[0]):
            source = tuple(source)
            if source not in tried:
                tried.add(source)
                if source not in taken or give(taken[source], tried):
                    taken[source] = p
                    return True
        return False

    for p in sorted(edges, key=lambda p: -max((edge[0] for edge in edges[p]), default=0)):
        give(p, set())
    return {p: source for source, p in taken.items()}


def trace(groups, base, gone, fresh):
    """Which base groups (`gone`: no longer there as they were) each of `groups` comes from, place by place.

    A place comes from an old place that the change left at its lines (evidence 3), that it edited or
    cut (2 plus the share of lines in common), or that moved elsewhere, when its pair has the same key
    (1). An old group counts only when two of its copies are in the new one: a single one doesn't make
    the others copies of it. `fresh` holds the entries this change accepted, {key: [(entry, copies)]}:
    they count by key.
    Returns [{place index: ('base' or 'entry', index, old place)}].
    """
    old = {o: [base.now(place) for place in base.groups[o].places] for o in gone}
    by_file, by_key = {}, {}
    for o, places in old.items():
        for q, place in enumerate(places):
            if place:
                by_file.setdefault(place.file, []).append((o, q, place))
        for key, i, j in base.groups[o].keys:
            by_key.setdefault(key, []).append((o, i, j))
    in_place = {(o, q) for group in groups for place in group.places
                for o, q, held in by_file.get(place.file, ()) if held == place}
    moved = set()          # old places that a copy elsewhere came from
    traced = []
    for group in groups:
        edges = {p: set() for p in range(len(group.places))}
        for p, place in enumerate(group.places):
            for o, q, held in by_file.get(place.file, ()):
                if held.overlaps(place):
                    shared = min(held.end, place.end) - max(held.start, place.start) + 1
                    share = shared / max(held.end - held.start + 1, place.end - place.start + 1)
                    edges[p].add((3 if held == place else 2 + share, ('base', o), q))
        for key, *pair in group.keys:
            for p in pair:
                edges[p].update((1, ('base', o), q) for o, *ends in by_key.get(key, ()) for q in ends
                                if (o, q) not in in_place and (o, q) not in moved)
                edges[p].update((1, ('entry', e), q) for e, copies in fresh.get(key, ()) for q in range(copies))
        while True:
            alone = {origin for places in edges.values() for _, origin, _ in places
                     if sum(any(edge[1] == origin for edge in places) for places in edges.values()) < 2
                     or len({edge[2] for places in edges.values() for edge in places if edge[1] == origin}) < 2}
            if not alone:
                break
            edges = {p: {edge for edge in places if edge[1] not in alone} for p, places in edges.items()}
        found = assign(edges)
        moved.update((origin[1], q) for p, (origin, q) in found.items()
                     if origin[0] == 'base' and old[origin[1]][q] != group.places[p]
                     and not (old[origin[1]][q] and old[origin[1]][q].overlaps(group.places[p])))
        traced.append({p: (*origin, q) for p, (origin, q) in found.items()})
    return traced


def linked_entries(files, keys, entries, by_key):
    """The entries that hold one of `keys`; of several with one key, those that share the most files."""
    found = set()
    for key in keys:
        holders = by_key.get(key, ())
        if len(holders) > 1:
            shared = {e: sum((collections.Counter(files) & collections.Counter(entries[e].files)).values())
                      for e in holders}
            most = max(shared.values())
            holders = [e for e in holders if most and shared[e] == most]
        found.update(holders)
    return found


def compare(groups, entries, base=None):
    """(matches, stale, orphans): each scanned group against the base commit and the baseline (design §5).

    The baseline says which copies are accepted: a group with an entry of its own files, keys and
    tokens is known. For any other group the base commit's scan says whether the copy is new, grown
    or changed, since it has every copy's lines. A copy the change left alone passes as long as the
    base's baseline had no entry for it either. Without a base commit only the baseline counts.
    """
    base = base or Base([], [])
    gate = [group for group in groups if group.kind in GATE_KINDS]
    by_key, spare = keyed(entries)
    base_by_key, base_spare = keyed(base.entries)
    recorded = collections.Counter((entry.signature, entry.tokens, entry.review) for entry in base.entries)
    before = set()         # the entries the base had just like this
    for e, entry in enumerate(entries):
        if recorded[entry.signature, entry.tokens, entry.review] > 0:
            recorded[entry.signature, entry.tokens, entry.review] -= 1
            before.add(e)
    # Copies the change left alone: the same files and text on both sides.
    signatures = [signature(group) for group in gate]
    alone = collections.Counter((signature(group), group.tokens) for group in base.groups) & \
        collections.Counter((sign, group.tokens) for sign, group in zip(signatures, gate, strict=True))
    gone = [o for o, group in enumerate(base.groups) if not alone[signature(group), group.tokens]]
    matches, current = [], set()
    for group, sign in zip(gate, signatures, strict=True):   # groups with an entry of their own
        held = spare.get(sign, [])
        own = held.pop(0) if held else None
        matches.append(Match(group, [] if own is None else [own], [own is not None] * len(group.places), ''))
        if own is not None:
            current.add(own)
            low = group.tokens > entries[own].tokens
            matches[-1].state = 'known' if not low else 'out of date' if alone[sign, group.tokens] and own in before else 'grown'
    pending = set()        # entries of groups that changed: update or accept replaces them
    fresh = {}
    for e, entry in enumerate(entries):
        for key in set(entry.keys) if e not in before else ():
            fresh.setdefault(key, []).append((e, len(entry.files)))
    changed = []
    for found, sign in zip(matches, signatures, strict=True):
        if found.state:
            continue
        if not alone[sign, found.group.tokens]:
            changed.append(found)
            continue
        found.known = [True] * len(found.known)
        found.entries = sorted(linked_entries(*sign, entries, by_key) - current)
        had = [base.entries[e] for e in base_spare.get(sign, ())]
        if had:            # only this change can have taken its entry out
            found.dropped, found.state = had[:1], 'changed'
        else:
            found.state = 'out of date'
        pending.update(found.entries)
    claimed = set()
    for found, origins in zip(changed, trace([found.group for found in changed], base, gone, fresh), strict=True):
        group = found.group
        used = sorted({origin[:2] for origin in origins.values()})
        old = [base.groups[number] for kind, number in used if kind == 'base']
        claimed.update((number, q) for kind, number, q in origins.values() if kind == 'base')
        found.known = [p in origins for p in range(len(group.places))]
        found.entries = {number for kind, number in used if kind == 'entry'}
        found.entries |= linked_entries(*signature(group), entries, by_key) - before
        for one in old:
            links = linked_entries(*signature(one), entries, by_key)
            had = linked_entries(*signature(one), base.entries, base_by_key)
            found.entries |= links
            if had and not links:
                found.dropped += [base.entries[e] for e in sorted(had) if base.entries[e] not in found.dropped]
        found.entries = sorted(found.entries)
        limits = [one.tokens for one in old] + [entries[e].tokens for e in found.entries]
        if not all(found.known):
            found.state = 'new'
        elif group.tokens > max(limits):
            found.state = 'grown'
        else:
            found.state = 'changed' if found.entries or found.dropped else 'out of date'
        pending.update(found.entries)
    # What no group holds any more: this change's, unless the base's own copies are all as they were.
    stale, orphans = [], []
    holders = {}
    for o, group in enumerate(base.groups):
        for e in linked_entries(*signature(group), entries, by_key):
            holders.setdefault(e, []).append(o)
    for e, entry in enumerate(entries):
        if e in current:
            continue
        touched = [o for o in holders.get(e, ()) if o in gone]
        lost = [place for o in touched for q, place in enumerate(base.groups[o].places) if (o, q) not in claimed]
        if e in pending:
            if lost and any(entry.signature == signature(base.groups[o]) for o in touched):
                stale.append(Stale(e, lost, False))
        elif e in before and not touched:
            orphans.append(e)
        else:
            stale.append(Stale(e, lost or [Place(file, 0, 0) for file in entry.files], True))
    reported = [Match(group, [], [False] * len(group.places), 'reported') for group in groups
                if group.kind not in GATE_KINDS]
    return matches + reported, stale, orphans


def keyed(entries):
    """({key: entry indexes}, {signature: entry indexes}) of a baseline."""
    by_key, by_signature = {}, {}
    for e, entry in enumerate(entries):
        for key in set(entry.keys):
            by_key.setdefault(key, []).append(e)
        by_signature.setdefault(entry.signature, []).append(e)
    return by_key, by_signature


def reviewed_source(entries):
    """The one entry whose category and reason a joined group takes, or None when reviews differ."""
    reviews = {entry.review: entry for entry in entries if entry.category != 'existing'}
    if len(reviews) > 1:
        return None
    return next(iter(reviews.values()), entries[0])


def same_files(group, entries, candidates):
    files, _ = signature(group)
    return [e for e in candidates if tuple(entries[e].files) == files]


def refreshed(entries, matches, stale, orphans=()):
    """(the baseline after `update`, notes): entries of changed groups rewritten, those without a copy dropped.

    A joined group whose entries were reviewed differently is left for `accept`. An entry whose key is
    lost, so that nothing links it to its copy, goes to the only unrecorded group in its files, if
    there is exactly one of each. A review that may still have its copy is never dropped silently.
    """
    kept = {found.entries[0] for found in matches if found.state == 'known'}
    waiting = {e for found in matches if found.state in ('new', 'grown') for e in found.entries}
    whole = {item.entry for item in stale if item.whole}
    lost = [e for e in (*sorted(whole), *orphans) if e not in waiting]
    unrecorded = [found for found in matches if found.state in ('new', 'out of date') and not found.entries]
    rebuilt, used, notes = [], set(), []
    for found in matches:
        group = found.group
        if found.state not in ('changed', 'out of date', 'new') or found.state == 'new' and found.entries:
            continue
        sources = [entries[e] for e in found.entries] + found.dropped
        if found.state == 'new' or not sources:
            owners = same_files(group, entries, lost)
            rivals = [other for other in unrecorded if signature(other.group)[0] == signature(group)[0]]
            if len(owners) != 1 or len(rivals) != 1 or group.tokens > entries[owners[0]].tokens:
                continue
            used.add(owners[0])
            source = entries[owners[0]]
            notes.append(f'{group.places[0]}: took the {source.category} entry of its files, whose own copy is gone; '
                         'check that its reason still holds')
        else:
            source = reviewed_source(sources)
            if source is None:
                kept.update(found.entries)
                notes.append(f'{group.places[0]}: joins {len(sources)} entries with different reviews; '
                             'left for accept')
                continue
            used.update(found.entries)
        rebuilt.append(entry_of(group, *source.review[:2], source.extra))
    open_files = {signature(found.group)[0] for found in unrecorded}
    kept |= waiting | {e for e in orphans if e not in used and tuple(entries[e].files) in open_files}
    left = {entry.signature for e, entry in enumerate(entries) if e in kept}
    for e, entry in enumerate(entries):
        doubtful = e in orphans or tuple(entry.files) in open_files or entry.signature in left
        if e not in kept and e not in used and entry.category != 'existing' and doubtful:
            notes.append(f'dropped the {entry.category} entry of {" ~ ".join(dict.fromkeys(entry.files))}, which no '
                         f'copy matches: {json.dumps(entry.reason, ensure_ascii=False)}')
    return [entry for e, entry in enumerate(entries) if e in kept] + rebuilt, notes


# --- Co-change history (deep level, design §8, code_duplication/D-30) -----------------------

COCHANGE_TOP = 10


def git_text(root, *args):
    """git's output in `root`, or None when git can't run there."""
    try:
        done = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True, errors='replace')
    except OSError:
        return None
    return done.stdout if done.returncode == 0 else None


def place_commits(root, place):
    """The commits that changed `place`'s lines, following them back with `git log -L`, without the oldest.

    The oldest is the commit that added the lines, so copies added together don't
    count as changed together. git follows the lines as HEAD has them; a place it
    can't follow (an untracked file, lines past HEAD's end) has none.
    """
    text = git_text(root, 'log', '--no-merges', '-s', '--format=%H', f'-L{place.start},{place.end}:{place.file}')
    return set((text or '').split()[:-1])


def distinct_copies(places):
    """`places` as copies: places that overlap in one file are one copy, [[place, ...], ...]."""
    copies = []
    for place in sorted(places):
        for copy in copies:
            if any(place.overlaps(other) for other in copy):
                copy.append(place)
                break
        else:
            copies.append([place])
    return copies


def cochange_count(group, commits):
    """Commits that changed two or more of `group`'s copies; copies that overlap in one file count as one."""
    copies = [set().union(*(commits[place] for place in copy)) for copy in distinct_copies(group.places)]
    seen = {}
    for found in copies:
        for commit in found:
            seen[commit] = seen.get(commit, 0) + 1
    return sum(1 for number in seen.values() if number > 1)


def add_cochanges(root, groups, jobs=None):
    """Set each group's co-change count from git's history; '' when set, else why not."""
    shallow = git_text(root, 'rev-parse', '--is-shallow-repository')
    if shallow is None:
        return 'not a git checkout'
    if shallow.strip() == 'true':
        return 'the checkout\'s history is shallow'
    places = sorted({place for group in groups for place in group.places})
    with ThreadPoolExecutor(jobs or os.cpu_count() or 4) as pool:
        commits = dict(zip(places, pool.map(lambda place: place_commits(root, place), places), strict=True))
    for group in groups:
        group.cochanges = cochange_count(group, commits)
    return ''


def cochange_text(count):
    return f'changed together {count} time{"" if count == 1 else "s"}'


# --- The priority score (deep level, design §11, code_duplication/D-31) -----------------------

TEST_RE = re.compile(r'(^|/)tests?/|(^|/)test_[^/]*$|_test\.[a-z]+$')
BOARD_RE = re.compile(r'^(?:firmware/(platforms|targets)|aux_controller/(targets))/([^/]+)/|/(backend)/([^/]+)/')
PLATFORM_TARGETS = {'stm32': 'stm32', 'esp_idf': 'esp32'}   # a platform and one of its own targets are not two boards
LANGUAGES = {'.c': 'C/C++', '.h': 'C/C++', '.cpp': 'C/C++', '.cc': 'C/C++', '.cxx': 'C/C++', '.hpp': 'C/C++',
             '.hh': 'C/C++', '.hxx': 'C/C++', '.py': 'Python', '.ts': 'TypeScript', '.mts': 'TypeScript',
             '.cts': 'TypeScript', '.js': 'JavaScript', '.mjs': 'JavaScript', '.cjs': 'JavaScript',
             '.qml': 'QML', '.astro': 'Astro'}
SIDES = {'firmware': 'device', 'aux_controller': 'device', 'host': 'host', 'protocol': 'protocol'}
SCORE_TOP = 10


def is_test(path):
    return bool(TEST_RE.search(path))


def board_of(path):
    """(kind, name) for the platform, target or backend folder a path sits under, or None."""
    found = BOARD_RE.search(path)
    if not found:
        return None
    return (found.group(1) or found.group(2) or found.group(4), found.group(3) or found.group(5))


def boards_of(files):
    """Distinct board/backend names across `files`, collapsing a platform when one of its own targets is present."""
    found = {board for path in files if (board := board_of(path))}
    targets = {name for kind, name in found if kind == 'targets'}
    out = set()
    for kind, name in found:
        if kind == 'platforms':
            prefix = PLATFORM_TARGETS.get(name)
            if prefix and any(target.startswith(prefix) for target in targets):
                continue
        out.add(name)
    return sorted(out)


INCLUDE_RE = re.compile(r'["</]([\w.-]+)\.(?:h|hpp|hh)\b|\bfrom ([\w.]+) import ([\w, ]+)|\bimport ([\w.]+)'
                        r'|\b(\w+)\.py\b')
LOCAL_INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+\.(?:h|hpp|hh))"', re.M)
CPP_IMPL_SUFFIXES = ('.c', '.cpp', '.cc', '.cxx')


def own_header_stems(root, path):
    """Header stems a C/C++ implementation includes from its own folder or sibling include/priv_include."""
    pure = PurePosixPath(path)
    if pure.suffix not in CPP_IMPL_SUFFIXES:
        return set()
    try:
        text = (root / path).read_text(encoding='utf-8', errors='replace')[:4000]
    except OSError:
        return set()
    bases = [pure.parent]
    if 'src' in pure.parts:
        idx = len(pure.parts) - 1 - pure.parts[::-1].index('src')
        package = PurePosixPath(*pure.parts[:idx])
        bases += [package / 'include', package / 'priv_include']
    stems = set()
    for header in LOCAL_INCLUDE_RE.findall(text):
        if any((root / (base / header).as_posix()).is_file() for base in bases):
            stems.add(PurePosixPath(header).stem)
    return stems


def tested_files(paths, files):
    """The files of `files` that some test includes, imports, or names (`test_<stem>` / own header)."""
    names = set()
    for path in scanned_files(paths):
        if not is_test(path):
            continue
        stem = PurePosixPath(path).stem
        if stem.startswith('test_') and len(stem) > 5 and stem[5:] != 'main':
            names.add(stem[5:])
        if stem.endswith('_test') and len(stem) > 5 and stem[:-5] != 'main':
            names.add(stem[:-5])
        try:
            text = (paths.root / path).read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        for header, package, imported, module, script in INCLUDE_RE.findall(text):
            names.update(part for part in (header, script) if part)
            names.update(name.rsplit('.', 1)[-1] for name in (package, module) if name)
            names.update(name.strip() for name in imported.split(',') if name.strip())
    return {path for path in files
            if PurePosixPath(path).stem in names or (own_header_stems(paths.root, path) & names)}


def group_score(group, critical, tested):
    """(score, reasons) of one group: the signals of design §11 with their points (code_duplication/D-31)."""
    copies = distinct_copies(group.places)
    files = sorted({place.file for place in group.places})
    source = [path for path in files if not is_test(path)]
    points, reasons = 0, []
    if group.cochanges:
        points += min(group.cochanges, 5)
        reasons.append(cochange_text(group.cochanges))
    if group.kind == 'similar' and group.similarity is not None and 0.8 <= group.similarity < 1.0:
        points += 3 if group.similarity >= 0.9 else 2
        reasons.append(f'drift ~{group.similarity:.2f}')
    boards = boards_of(files)
    if len(boards) > 1:
        points += 3
        reasons.append(f'per board ({", ".join(boards)})')
    sides = {SIDES.get(path.split('/')[0]) for path in source} - {None}
    languages = {LANGUAGES.get(PurePosixPath(path).suffix, PurePosixPath(path).suffix) for path in source}
    if 'device' in sides and len(sides) > 1:
        points += 3
        reasons.append('device and host' if 'host' in sides else 'device and protocol')
    elif len(languages) > 1:
        points += 3
        reasons.append(f'{" and ".join(sorted(languages))}')
    if any(path.startswith(critical) for path in files):
        points += 3
        reasons.append('critical area')
    if len(copies) > 2:
        points += min(len(copies) - 2, 3)
        reasons.append(f'{len(copies)} copies')
    if not source:
        reasons.append('test code only (halved)')
        return points / 2, tuple(reasons)
    covered = [path in tested for path in source]
    if any(covered) and not all(covered):
        points += 2
        reasons.append('test gap')
    return points, tuple(reasons)


def score_groups(paths, groups, components):
    """Set each group's priority score and its reasons (deep level)."""
    files = {place.file for group in groups for place in group.places if not is_test(place.file)}
    tested = tested_files(paths, files) if groups else set()
    for group in groups:
        group.score, group.reasons = group_score(group, tuple(components.critical), tested)


def points_text(group):
    """`score 9 (reasons)` for a scored group; '' otherwise."""
    if group.get('score') is None:
        return ''
    return f'score {group["score"]:g}' + (f' ({", ".join(group["reasons"])})' if group.get('reasons') else '')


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
    trend: list = dataclasses.field(default_factory=list)   # deep: read_history()
    trend_note: str = ''      # deep: why there is no trend (read_history_note)
    cochange_note: str = ''   # deep: why the groups have no co-change counts (add_cochanges)
    orphans: list = dataclasses.field(default_factory=list)   # entries with no copy on the base commit either
    based: bool = True        # False: there was no base commit to compare with

    def counts(self):
        counts = {state: 0 for state in (*STATES, 'reported')}
        for found in self.matches:
            counts[found.state] += 1
        counts['stale'] = len(self.stale)
        return counts

    def places_of(self, entry):
        """An entry's copies: with lines when a scanned group holds it, else the files alone."""
        for found in self.matches:
            if any(self.entries[e] is entry for e in found.entries):
                return found.group.places
        return [Place(file, 0, 0) for file in entry.files]

    @property
    def failed(self):
        counts = self.counts()
        return self.level == 'gate' and any(counts[state] for state in FAILING)


def reported_pairs(pairs):
    """The level run's near-miss and semantic pairs, without ast copies under AST_MIN_TOKENS."""
    return [pair for pair in pairs if pair.kind not in GATE_KINDS
            and not (pair.method == 'ast' and pair.tokens < AST_MIN_TOKENS)]


def scan(paths, level, program, base_rev=None):
    """Run jscpd for `level` and match its groups against the base commit and the baseline."""
    components = load_components(paths)
    entries = load_baseline(paths)
    base = scan_base(paths, program, base_rev)
    out = run_jscpd(paths, level, program, components)
    pairs = read_pairs(out, paths.root)
    if level != 'gate':   # the gate's kinds from the gate's run, the others from the level's (run_jscpd)
        pairs = [pair for pair in read_pairs(out, paths.root, GATE_NAME) if pair.kind in GATE_KINDS] + \
            reported_pairs(pairs)
    result = evaluate(paths, level, pairs, entries, components, out, base)
    result.trend = read_history(out) if level == 'deep' else []
    result.trend_note = read_history_note(out, result.trend) if level == 'deep' else ''
    if level == 'deep':
        result.cochange_note = add_cochanges(paths.root, result.groups)
        score_groups(paths, result.groups, result.components)
    return result


def evaluate(paths, level, pairs, entries, components, out=None, base=None):
    gate_pairs = [pair for pair in pairs if pair.kind in GATE_KINDS]
    groups = groups_from_pairs(gate_pairs)
    for kind in sorted({pair.kind for pair in pairs} - set(GATE_KINDS)):   # near-miss and semantic, apart
        groups += groups_from_pairs([pair for pair in pairs if pair.kind == kind])
    for group in groups:
        for place in group.places:
            components.of(place.file)   # every copy belongs to a component
    matches, stale, orphans = compare(groups, entries, base)
    return Result(level, groups, entries, matches, stale, components, out, paths, orphans=orphans,
                  based=base is not None)


def accept_command(place):
    return (f'python tools/dup.py accept {place.file}:{place.start} --category <category> --reason "<why>" '
            '(tools/dup/README.md lists the categories), or remove the copy')


NO_BASE = ('no base commit to compare with, so an edited copy shows as new and stale; fetch origin/main or give '
           '--base REV')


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
            recorded = max((result.entries[e].tokens for e in found.entries), default=0)
            lines.append(f'grown: {group.kind}, {group.tokens} tokens (recorded {recorded or "in no entry"})')
            lines += [f'  {place}' for place in group.places]
            lines.append(f'  fix: shrink the copy, or {accept_command(group.places[0])}')
        elif found.state == 'changed':
            what = 'this change took out the entry of a known copy' if found.dropped else 'a known copy was edited'
            lines.append(f'changed: {what}, {group.kind}, {group.tokens} tokens')
            lines += [f'  {place}' for place in group.places]
            if reviewed_source([result.entries[e] for e in found.entries] + found.dropped) is None:
                lines.append(f'  fix: it joins entries with different reasons; {accept_command(group.places[0])}')
            else:
                lines.append('  fix: python tools/dup.py update (it keeps or restores the category and reason)')
    for item in result.stale:
        entry = result.entries[item.entry]
        what = 'no copy matches this baseline entry' if item.whole else 'baseline places no copy matches'
        lines.append(f'stale: {what} ({entry.category})')
        lines += [f'  {place}' for place in item.places]
        lines.append('  fix: python tools/dup.py update (a removed copy leaves the baseline in the same change)')
    if not result.based and result.failed:
        lines.append('note: ' + NO_BASE)
    return lines


def summary_line(result):
    counts = result.counts()
    known = len([found for found in result.matches if found.group.kind in GATE_KINDS])
    text = (f'dup {result.level}: {known} copy groups; {counts["new"]} new, {counts["grown"]} grown, '
            f'{counts["changed"]} changed, {counts["stale"]} stale, {counts["out of date"]} out of date, '
            f'{counts["known"]} known')
    if counts['reported']:
        text += f'; {reported_text(result)} reported'
    if result.orphans:
        text += f'; {orphan_text(result)}'
    return text


def orphan_text(result):
    return (f'{len(result.orphans)} baseline entries matched no copy on the base commit already '
            '(`python tools/dup.py update` repairs or drops them)')


def reported_counts(result):
    """{kind: groups} of the reported (near-miss and semantic) groups."""
    counts = {}
    for found in result.matches:
        if found.state == 'reported':
            counts[found.group.kind] = counts.get(found.group.kind, 0) + 1
    return counts


def reported_text(result):
    names = {'similar': 'near-miss', 'semantic': 'semantic'}
    counts = reported_counts(result)
    return ' and '.join(f'{counts[kind]} {names.get(kind, kind)}' for kind in sorted(counts, key=kind_order)) + \
        ' groups'


def kind_order(kind):
    order = (*GATE_KINDS, *REPORTED_KINDS)
    return (order.index(kind) if kind in order else len(order), kind)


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


# --- Reports (design §7, code_duplication/D-21) -----------------------------------------------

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


def score_text(group):
    """` ~0.91 gap` for a near-miss or semantic group: its highest similarity and how it was found."""
    if group.similarity is None:
        return ''
    return f' ~{group.similarity:.2f}' + (f' {"+".join(group.methods)}' if group.methods else '')


def text_line(found, category):
    group = found.group
    places = ' ~ '.join(f'{place}{"*" if place in found.new_places and found.entries else ""}'
                        for place in group.places)
    tail = f' [{category}]' if category else ''
    together = f' x{group.cochanges}' if group.cochanges else ''
    score = f' score {group.score:g}' if group.score is not None else ''
    return f'  {places}  {group.kind} {group.tokens}t{score_text(group)}{together}{score}  {found.state}{tail}'


def render_text(result):
    """The agents' report: one line per group, grouped by component, cross-component first."""
    together = 'xN commits that changed two or more copies, priority score, ' if result.level == 'deep' else ''
    lines = [summary_line(result),
             'Each line: places (file:lines, * = a new place of a known copy) ~ ..., kind, tokens, '
             f'~similarity and method (near-miss and semantic), {together}'
             'state [baseline category]. Cross-component copies usually belong in a shared library; reported '
             'copies are never gated.']
    if result.cochange_note:
        lines.append(f'No co-change counts: {result.cochange_note}.')
    if result.trend_note:
        lines.append(f'Trend: none ({result.trend_note}).')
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
    if result.orphans:
        lines += ['', '## entries that matched no copy on the base commit already (python tools/dup.py update)']
        lines += [f'  {" ~ ".join(entry.files)}  {entry.kind} {entry.tokens}t  [{entry.category}]'
                  for entry in (result.entries[e] for e in result.orphans)]
    return '\n'.join(lines) + '\n'


def place_json(result, place):
    lines = [place.start, place.end] if place.start else None
    return {'file': place.file, 'lines': lines, 'component': result.components.of(place.file)}


def gate_counts(result, counts=None):
    """The gate's numbers: groups, baseline entries, `existing` entries, states, and the duplicated share."""
    totals = result.counts()
    gate = [found for found in result.matches if found.group.kind in GATE_KINDS]
    data = {'groups': len(gate), 'baseline': len(result.entries),
            'existing': sum(1 for entry in result.entries if entry.category == 'existing'),
            'new': totals['new'], 'grown': totals['grown'], 'changed': totals['changed'], 'stale': totals['stale'],
            'out_of_date': totals['out of date'], 'orphans': len(result.orphans)}
    all_lines = sum((counts or {}).values())
    if all_lines:
        share = duplicated_lines([place for found in gate for place in found.group.places]) / all_lines
        data['percentage'] = round(100 * share, 2)
        data['scanned_lines'] = all_lines
    return data


def render_json(result, counts=None):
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
        if found.group.similarity is not None:
            item['similarity'] = round(found.group.similarity, 3)
        if found.group.methods:
            item['methods'] = list(found.group.methods)
        if found.group.cochanges is not None:
            item['cochanges'] = found.group.cochanges
        if found.group.score is not None:
            item['score'] = found.group.score
            item['reasons'] = list(found.group.reasons)
        groups.append(item)
    stale = [{'places': [place_json(result, place) for place in item.places], 'whole_entry': item.whole,
              'kind': result.entries[item.entry].kind, 'category': result.entries[item.entry].category}
             for item in result.stale]
    data = {'level': result.level, 'counts': result.counts(), 'gate': gate_counts(result, counts),
            'groups': groups, 'stale': stale,
            'orphans': [{'files': result.entries[e].files, 'category': result.entries[e].category}
                        for e in result.orphans]}
    if result.level != 'gate':
        data['reported'] = {kind: number for kind, number in sorted(reported_counts(result).items())}
        data['expired'] = [{'places': [place_json(result, Place(file, 0, 0)) for file in entry.files],
                            'issue': entry.extra.get('issue'), 'expires': str(entry.extra.get('expires'))}
                           for entry in expired(result.entries)]
    if result.level == 'deep':
        data['trend'] = result.trend
        data['cochange_note'] = result.cochange_note
        data['trend_note'] = result.trend_note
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
    lines.append(f'{verdict}: {totals["new"]} new, {totals["grown"]} grown, {totals["changed"]} changed, {totals["stale"]} stale; '
                 f'{len(gate)} copy groups ({totals["known"]} known, {totals["out of date"]} out of date, '
                 f'{len(result.entries)} in the baseline).')
    if result.orphans:
        lines[-1] += f' {orphan_text(result)}.'
    if totals['reported']:
        lines[-1] += f' {reported_text(result)} reported.'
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

    def names_of(files):
        names = sorted({result.components.of(file) for file in files})
        return names + [CROSS] if len(names) > 1 else names

    for entry in result.entries:
        if entry.category == 'existing':
            for name in names_of(entry.files):
                row(name)['existing'] += 1
    for item in result.stale:
        for name in names_of(result.entries[item.entry].files):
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
        lines += reported_table(result)
        for entry in expired(result.entries):
            lines += ['', f'Expired temporary entry: {result.places_of(entry)[0]} ({entry.extra.get("issue")}, '
                      f'expires {entry.extra.get("expires")})']
    if result.level == 'deep':
        lines += priority_table(result) + (trend_table(result.trend) if result.trend else
                                           ['', f'Trend: none ({result.trend_note or "no reason recorded"}).'])
    files = '`dup-report.txt`, `dup-report.json` and jscpd\'s HTML report (`html/`)' if result.level != 'gate' \
        else '`dup-report.txt` and `dup-report.json`'
    lines += ['', f'Details: {files} in the dup reports artifact (`build/dup/<level>/` locally).']
    return '\n'.join(lines) + '\n'


def reported_table(result, top=None):
    """Markdown: the reported (near-miss and semantic) groups per component, cross-component first."""
    kinds = sorted(reported_counts(result), key=kind_order)
    found = [(group_components(result, item.group), item.group.kind) for item in result.matches
             if item.state == 'reported']
    return [''] + kind_table(found, kinds, top) if kinds else []


def priority_rank(groups, score, cross, tokens):
    """The SCORE_TOP `groups` with the highest score above 0, then cross-component, then largest."""
    picked = [group for group in groups if score(group)]
    return sorted(picked, key=lambda group: (-score(group), not cross(group), -tokens(group)))[:SCORE_TOP]


def priority_table(result):
    """Markdown: the copy groups with the highest priority score, with its reasons (deep)."""
    lines = ['', f'Co-change counts: none ({result.cochange_note}).'] if result.cochange_note else []
    top = priority_rank([found.group for found in result.matches], lambda group: group.score,
                        lambda group: len(group_components(result, group)) > 1, lambda group: group.tokens)
    if not top:
        return lines + ['', 'Priority: no copy group scored above 0.']
    lines += ['', f'Highest priority copy groups (score and reasons, design §11; top {len(top)}):', '',
              '| Score | Reasons | Copies | Kind | Tokens |', '|---:|---|---|---|---:|']
    for group in top:
        lines.append(f'| {group.score:g} | {", ".join(group.reasons)} | '
                     f'{" ~ ".join(f"`{place}`" for place in group.places)} | {group.kind} | {group.tokens} |')
    return lines


def kind_table(found, kinds, top=None):
    """Markdown: groups of `kinds` per component, cross-component first; `found` holds (components, kind)."""
    rows = {}
    for names, kind in found:
        for name in names + ([CROSS] if len(names) > 1 else []):
            row = rows.setdefault(name, {})
            row[kind] = row.get(kind, 0) + 1
    order = sorted(rows, key=lambda name: (name != CROSS, -sum(rows[name].values()), name))[:top]
    titles = {'similar': 'Near-miss groups', 'semantic': 'Semantic groups'}
    lines = ['| Component | ' + ' | '.join(titles.get(kind, kind) for kind in kinds) + ' |',
             '|---|' + '---:|' * len(kinds)]
    return lines + [f'| {name} | ' + ' | '.join(str(rows[name].get(kind, '')) for kind in kinds) + ' |'
                    for name in order]


def trend_table(trend, last=10):
    """Markdown: the duplicated share of the gate's kinds over the newest commits."""
    if not trend:
        return []
    lines = ['', f'Trend (exact and renamed copies, newest {min(last, len(trend))} of {len(trend)} commits):', '',
             '| Commit | Date | Copies (pairs) | Duplicated lines |', '|---|---|---:|---:|']
    for point in trend[-last:]:
        lines.append(f'| {point["commit"]} | {point["date"]} | {point["clones"]} | {point["percentage"]:.2f}% |')
    first, final = trend[0], trend[-1]
    change = final['percentage'] - first['percentage']
    lines += ['', f'Since {first["commit"]} ({first["date"]}): {first["percentage"]:.2f}% to '
              f'{final["percentage"]:.2f}% ({change:+.2f} points).']
    return lines


def write_reports(result, counts=None):
    """dup-report.txt, dup-report.json and summary.md beside jscpd's JSON and SARIF reports."""
    counts = line_counts(result.paths) if counts is None else counts
    for name, text in ((TEXT_REPORT, render_text(result)), (JSON_OUT, render_json(result, counts)),
                       (SUMMARY, render_summary(result, counts))):
        (result.out / name).write_text(text, encoding='utf-8', newline='\n')


# --- The tracking issue (design §8, code_duplication/D-27) ------------------------------------

ISSUE_BODY = 'issue-body.md'
ISSUE_COMMENT = 'issue-comment.md'
ISSUE_LEVELS = ('nightly', 'deep')
ISSUE_TOP = 10
STATE_RE = re.compile(r'<!-- dup:state (\{.*?\}) -->')
# The gate's counts a comment reports on; the share changes too often to be news. On main, compared with
# itself, a copy that two merged changes left without its entry is out of date.
STATE_COUNTS = ('groups', 'baseline', 'existing', 'new', 'grown', 'changed', 'stale', 'out_of_date', 'orphans')
ISSUE_INTRO = ('Duplication reports from `.github/workflows/dup.yml` '
               '([design §8](../blob/main/plans/code_duplication/design.md#8-scheduled-runs-d-11-d-26-d-27-d-28)). '
               'Each level\'s run on `main` rewrites its own section. A comment is added only when the gate\'s '
               'counts or the expired temporary entries change; the rest of the reports are artifacts of each run.')
ISSUE_TITLES = {'nightly': 'Nightly: near-miss copies', 'deep': 'Deep: priorities, semantic copies and the trend'}


def section_marks(level):
    return f'<!-- dup:{level}:start -->', f'<!-- dup:{level}:end -->'


def issue_state(body):
    """The state block of an issue body: {'gate': {...}, 'expired': [...]}, or None."""
    found = STATE_RE.search(body or '')
    if not found:
        return None
    try:
        state = json.loads(found.group(1))
    except ValueError:
        return None
    return state if isinstance(state, dict) else None


def state_block(state):
    # `--` can't end the HTML comment early: inside JSON strings it is written -\u002d.
    return '<!-- dup:state ' + json.dumps(state, sort_keys=True).replace('--', '-\\u002d') + ' -->'


def place_text(place):
    return f'{place["file"]}:{place["lines"][0]}-{place["lines"][1]}' if place.get('lines') else place['file']


def group_text(group):
    score = f' ~{group["similarity"]:.2f}' if group.get('similarity') is not None else ''
    methods = f' {"+".join(group["methods"])}' if group.get('methods') else ''
    names = ' ~ '.join(group['components'])
    points = f'; {points_text(group)}' if group.get('score') is not None else ''
    return (f'- `{" ~ ".join(place_text(place) for place in group["places"])}`: {group["kind"]}, '
            f'{group["tokens"]} tokens{score}{methods} ({names}){points}')


def expired_text(entry):
    return f'{place_text(entry["places"][0])} (expires {entry.get("expires")}, {entry.get("issue")})'


def gate_text(gate):
    share = f', {gate["percentage"]:.1f}% of scanned lines' if 'percentage' in gate else ''
    return (f'Gate: {gate["groups"]} copy groups{share}; {gate["baseline"]} baseline entries, {gate["existing"]} '
            f'still `existing`; {gate["new"]} new, {gate["grown"]} grown, {gate["changed"]} '
            f'changed, {gate["stale"]} stale, {gate["out_of_date"]} out of date; {gate["orphans"]} entries without a '
            'copy.')


def component_table(groups, kinds):
    found = [(group['components'], group['kind']) for group in groups if group['kind'] in kinds]
    return kind_table(found, kinds) if found else ['No ' + ' or '.join(kinds) + ' copies.']


def top_groups(groups, keep):
    picked = [group for group in groups if keep(group)]
    return sorted(picked, key=lambda group: (not group['cross_component'], -group['tokens']))[:ISSUE_TOP]


def render_section(level, report, run):
    """One level's section of the tracking issue, between its markers."""
    start, end = section_marks(level)
    groups = report.get('groups', [])
    where = f'{run.get("date", "")} on `{run.get("commit", "")}`'
    if run.get('url'):
        where += f' ([run]({run["url"]}))'
    lines = [start, f'## {ISSUE_TITLES[level]}', '', f'Last run: {where}.', gate_text(report['gate']), '']
    if level == 'nightly':
        lines += component_table(groups, ['similar'])
        top = top_groups(groups, lambda group: group['kind'] == 'similar')
        lines += ['', f'Largest near-miss groups (cross-component first, {len(top)} shown):']
        lines += [group_text(group) for group in top] or ['- none']
        expired_entries = report.get('expired', [])
        lines += ['', 'Expired temporary entries:' if expired_entries else 'Expired temporary entries: none.']
        lines += [f'- {expired_text(entry)}' for entry in expired_entries]
    else:
        top = priority_rank(groups, lambda group: group.get('score'), lambda group: group['cross_component'],
                            lambda group: group['tokens'])
        lines += [f'Highest priority copy groups (score and reasons, design §11; {len(top)} shown):']
        lines += [group_text(group) for group in top] or ['- none']
        if report.get('cochange_note'):
            lines.append(f'- no co-change counts ({report["cochange_note"]})')
        lines += [''] + component_table(groups, ['semantic'])
        top = top_groups(groups, lambda group: group['cross_component'])
        lines += ['', f'Largest cross-component copies of every kind ({len(top)} shown):']
        lines += [group_text(group) for group in top] or ['- none']
        trend = report.get('trend') or []
        lines += trend_table(trend) if trend else \
            ['', f'Trend: none ({report.get("trend_note") or "the report gives no reason"}).']
    lines.append(end)
    return '\n'.join(lines)


def issue_update(current, level, report, run):
    """(body, comment or None): the tracking issue with `level`'s section rewritten.

    The other level's section and anything else in the body stay. The comment
    says what changed in the gate's counts or the expired list since the state
    block of `current`; a body without one (a new issue) gets no comment.
    """
    if level not in ISSUE_LEVELS:
        raise DupError(f'issue: the level is one of {", ".join(ISSUE_LEVELS)}')
    body = (current or '').replace('\r\n', '\n')
    previous = issue_state(body)
    body = STATE_RE.sub('', body).rstrip()
    if not body.strip():
        body = ISSUE_INTRO
    section = render_section(level, report, run)
    start, end = section_marks(level)
    if start in body and end in body and body.index(start) < body.index(end):
        body = body[:body.index(start)] + section + body[body.index(end) + len(end):]
    elif level == 'nightly' and section_marks('deep')[0] in body:
        at = body.index(section_marks('deep')[0])
        body = body[:at] + section + '\n\n' + body[at:]
    else:
        body = body.rstrip() + '\n\n' + section
    gate = {name: report['gate'][name] for name in STATE_COUNTS}
    expired_now = sorted(expired_text(entry) for entry in report.get('expired', [])) if level == 'nightly' \
        else (previous or {}).get('expired', [])
    state = {'gate': gate, 'expired': expired_now}
    body = body.rstrip() + '\n\n' + state_block(state) + '\n'
    comment = None
    if previous is not None:
        changes = []
        before = previous.get('gate') or {}
        moved = [f'{name.replace("_", " ")} {before.get(name, "?")} to {gate[name]}' for name in STATE_COUNTS
                 if before.get(name) != gate[name]]
        if moved:
            changes.append('The gate\'s counts changed: ' + ', '.join(moved) + '.')
        old, new = set(previous.get('expired') or []), set(expired_now)
        if new - old:
            changes.append('Newly expired temporary entries:\n' + '\n'.join(f'- {item}' for item in sorted(new - old)))
        if old - new:
            changes.append('No longer expired or gone:\n' + '\n'.join(f'- {item}' for item in sorted(old - new)))
        if changes:
            where = f'The {level} run on `{run.get("commit", "")}` ({run.get("date", "")})'
            if run.get('url'):
                where += f', [run]({run["url"]})'
            comment = where + ':\n\n' + '\n\n'.join(changes) + '\n'
    return body, comment


def shown(path, root):
    """`path` relative to the repo when it is inside it."""
    try:
        return Path(path).relative_to(root).as_posix()
    except ValueError:
        return str(path)


def git_commit(root):
    done = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], cwd=root, capture_output=True, text=True)
    return done.stdout.strip() if done.returncode == 0 else 'unknown'


def write_issue(paths, level, current_file, run_url=''):
    """issue-body.md, and issue-comment.md when the gate's counts or the expired list changed."""
    out = paths.level_dir(level)
    try:
        report = json.loads((out / JSON_OUT).read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise DupError(f'issue: run `python tools/dup.py {level}` first ({out / JSON_OUT}: {error})') from None
    if report.get('level') != level or 'gate' not in report:
        raise DupError(f'issue: {out / JSON_OUT} is not a {level} report from this version; run the level again')
    try:
        current = Path(current_file).read_text(encoding='utf-8') if current_file else ''
    except OSError as error:
        raise DupError(f'issue: {error}') from None
    run = {'commit': os.environ.get('GITHUB_SHA', '')[:7] or git_commit(paths.root),
           'date': datetime.date.today().isoformat(), 'url': run_url}
    body, comment = issue_update(current, level, report, run)
    (out / ISSUE_BODY).write_text(body, encoding='utf-8', newline='\n')
    (out / ISSUE_COMMENT).unlink(missing_ok=True)
    if comment:
        (out / ISSUE_COMMENT).write_text(comment, encoding='utf-8', newline='\n')
    return out / ISSUE_BODY, (out / ISSUE_COMMENT) if comment else None


# --- Agents: the MCP server and the passthrough (design §9, code_duplication/D-25) -----------

MCP_KINDS = 'exact,renamed'   # the gate's kinds, unless a call names others


def mcp_command(paths, program, components):
    """`jscpd --mcp` on the repo root with the repo's config, looking for the gate's kinds by default."""
    return jscpd_command(paths, program, components, '--mcp', '--kind', MCP_KINDS, '.')


def gives_config(args):
    """True when jscpd arguments name their own config file."""
    for arg in args:
        if arg == '--':
            break
        if arg in ('--config', '-c') or arg.startswith('--config=') or (arg.startswith('-c') and len(arg) > 2):
            return True
    return False


def passthrough_command(paths, program, args):
    """jscpd with `args`, adding the repo's config unless they give one."""
    args = list(args)
    return [str(program), *([] if gives_config(args) else ['--config', str(paths.config)]), *args]


def run_attached(argv, cwd=None):
    """Run a program on this process's stdin, stdout and stderr; its exit code."""
    try:
        return subprocess.call(argv, cwd=cwd)
    except OSError as error:
        raise DupError(f'cannot run {argv[0]}: {error}') from None
    except KeyboardInterrupt:
        return 130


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
    open_groups = [found for found in hits if found.state != 'known']
    if not open_groups:
        raise DupError(f'{file}:{line} is a known copy already; nothing to accept')
    found = min(open_groups, key=lambda found: STATES.index(found.state))
    # An entry another changed group still comes from stays until that group has its own (#463).
    needed = {e for other in result.matches if other is not found for e in other.entries}
    replaced = set(found.entries) - needed
    return [entry for e, entry in enumerate(result.entries) if e not in replaced] + \
        [entry_of(found.group, category, reason.strip(), extra)]


def agent_command(argv):
    """`mcp` and `jscpd -- ARGS`: jscpd attached to this terminal; its exit code."""
    command, rest = argv[0], argv[1:]
    paths = Paths(root=ROOT)
    program = None
    if rest[:1] and rest[0].startswith('--jscpd'):   # --jscpd PROGRAM or --jscpd=PROGRAM, as for the levels
        flag = rest.pop(0)
        program = flag.split('=', 1)[1] if '=' in flag else (rest.pop(0) if rest else None)
    try:
        program = jscpd_program(program)
        if command == 'mcp':
            if rest:
                raise DupError('mcp takes no arguments; use `jscpd -- --mcp ...` for other settings')
            return run_attached(mcp_command(paths, program, load_components(paths)), cwd=paths.root)
        if rest[:1] == ['--']:
            rest = rest[1:]
        if not rest:
            raise DupError('jscpd needs arguments after --, for example `jscpd -- --kind ast src/`')
        return run_attached(passthrough_command(paths, program, rest))
    except DupError as error:
        print(f'dup: {error}', file=sys.stderr)
        return 2


def main(argv=None, out=None):
    out = out or sys.stdout
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] in (['mcp'], ['jscpd']):
        return agent_command(argv)
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('command', choices=('gate', 'nightly', 'deep', 'update', 'accept', 'issue', 'mcp', 'jscpd'))
    parser.add_argument('where', nargs='?', help='accept: FILE:LINE of the copy; issue: the level')
    parser.add_argument('--init', action='store_true', help="update: record today's copies as existing")
    parser.add_argument('--category', choices=CATEGORIES)
    parser.add_argument('--reason', default='')
    parser.add_argument('--measurement', default='')
    parser.add_argument('--issue', default='')
    parser.add_argument('--expires', default='')
    parser.add_argument('--current', help='issue: a file holding the issue body now (empty or missing: a new issue)')
    parser.add_argument('--run-url', default='', help="issue: the workflow run's address")
    parser.add_argument('--base', metavar='REV', help=f'the commit the change starts from (default: {BASE_VARIABLE}, '
                                                      'else where the branch left origin/main)')
    parser.add_argument('--jscpd', help='the jscpd program (default: tools/validation/workspace.py finds it)')
    parser.add_argument('--root', type=Path, default=ROOT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    paths = Paths(root=args.root.resolve())
    try:
        if args.command == 'issue':
            if args.where not in ISSUE_LEVELS:
                raise DupError(f'issue needs the level: {" or ".join(ISSUE_LEVELS)}')
            current = args.current if args.current and Path(args.current).exists() else None
            body, comment = write_issue(paths, args.where, current, args.run_url)
            print(f'dup issue: {shown(body, paths.root)}'
                  + (f' and {shown(comment, paths.root)}' if comment else ' (no comment: nothing changed)'), file=out)
            return 0
        if args.command == 'accept' and (not args.where or not args.category):
            raise DupError('accept needs FILE:LINE and --category')
        if args.command == 'update' and args.init and paths.baseline.exists():
            raise DupError(f'{paths.baseline} exists; update --init records only the first baseline')
        level = args.command if args.command in LEVEL_ARGS else 'gate'
        result = scan(paths, level, jscpd_program(args.jscpd), args.base)
        if args.command == 'update':
            if args.init:
                entries = [entry_of(found.group) for found in result.matches if found.group.kind in GATE_KINDS]
                notes = []
            else:
                if not result.based and result.failed:   # it would drop the entries of edited copies
                    raise DupError(NO_BASE)
                entries, notes = refreshed(result.entries, result.matches, result.stale, result.orphans)
            save_baseline(paths, entries)
            for note in notes:
                print(f'note: {note}', file=out)
            counts = result.counts()
            print(f'dup update: {len(entries)} groups in {paths.baseline.relative_to(paths.root).as_posix()} '
                  f'({counts["changed"]} changed, {counts["stale"]} stale, {counts["out of date"]} out of date; '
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
                print(f'expired: temporary since {entry.extra["expires"]}: {result.places_of(entry)[0]} ({entry.extra["issue"]})',
                      file=out)
        print(summary_line(result), file=out)
        print(f'reports: {result.out.relative_to(paths.root).as_posix()}/', file=out)
        return 1 if result.failed else 0
    except DupError as error:
        print(f'dup: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
