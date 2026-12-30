"""Which changed paths need no hardware test: the portable code of the areas marked `free` (simulation/D-24).

A path is free if the table of the base branch, at its tip and where the change began, and that of the change all say so
(simulation/D-93). Doubt keeps the cases.
"""
from __future__ import annotations

import functools
import posixpath
import re

from validation import config, state

from . import areas
from .cmake_names import COMPONENT, FOLDER, LIBRARY, SOURCE, BuildFile, only_names_differ

TABLE = 'tools/hilrun/areas.toml'
SOURCES = ('.c', '.cc', '.cpp', '.h', '.hpp', '.inc')
DEFINITIONS = ('.yaml', '.json')
BUILD_FILE = 'CMakeLists.txt'
BUILT = ('firmware/', 'protocol/', 'hwcaps/', 'aux_controller/', 'vendor/')  # the folders whose build files hold firmware
CODES, CODES_HEADER = 'protocol/defs/diag_codes.yaml', 'protocol/include/drivelink/protocol/gen/diag_codes.hpp'
FLAGS = ('disarms', 'blocks_arm')
_HEADER_CODE = re.compile(r'^inline constexpr Code (\w+)\{\d+, Source::(\w+), (.*), (true|false), (true|false)\};$', re.M)
_HEADER_TYPE = re.compile(r'^(?:struct|enum class) (?:Code|CodeKind|Severity)\b.*?^\};$', re.M | re.S)
_HEADER_SOURCE = re.compile(r'^    (\w+) = (0x\w+),$', re.M)


class Tree:
    """The files of a commit, or of the working tree when `commit` is None."""

    def __init__(self, commit):
        self.commit = commit
        listed = state.git('ls-tree', '-r', '-z', '--name-only', commit) if commit else state.git(
            'ls-files', '-z', '--cached', '--others', '--exclude-standard')
        self.files = {path for path in listed.decode('utf-8', 'replace').split('\0') if path}
        if commit is None:
            self.files = {path for path in self.files if (config.ROOT / path).is_file()}

    def read(self, path):
        """The text of a file, or None if the tree doesn't have it."""
        if path not in self.files:
            return None
        raw = state.git('show', f'{self.commit}:{path}') if self.commit else (config.ROOT / path).read_bytes()
        return raw.decode('utf-8', 'replace').replace('\r\n', '\n')  # as Git has it, also in a checkout with CRLF


def stopping_codes(text):
    """The codes that disarm or block ARM, with everything about them that the firmware acts on."""
    # Here, so that no command of hil.py needs PyYAML for a run or a recovery.
    from genlib.unique_yaml import UniqueKeyLoader
    import yaml
    try:
        data = yaml.load(text, Loader=UniqueKeyLoader)
    except yaml.YAMLError as exc:
        raise ValueError(str(exc)) from exc
    numbers = data['sources']  # without those of the module types, which have their own files
    return {(code['source'], numbers.get(code['source']), code['code']): (
        [bool(code.get(flag)) for flag in FLAGS], code['severity'], code['kind'], bool(code.get('clears')),
        bool(code.get('retired')))
        for code in data['codes'] if any(code.get(flag) for flag in FLAGS)}


def stopping_entries(header):
    """The same from the generated header, which is what the firmware gets, with the types that they are made of."""
    header = re.sub(r'\s*//.*', '', header)
    codes, types, numbers = _HEADER_CODE.findall(header), _HEADER_TYPE.findall(header), dict(_HEADER_SOURCE.findall(header))
    if len(types) != 3 or not codes or len(codes) != header.count('inline constexpr Code '):
        raise ValueError(f'{CODES_HEADER} has another form')
    # Without the slot: it shifts with every new code.
    return types, sorted((source, numbers[source], *rest) for source, *rest in (
        (source, name, *values) for name, source, *values in codes) if 'true' in rest[-2:])


class _Names:
    """What the names in the build files of one tree stand for."""

    def __init__(self, tree, is_free):
        self.tree, self.is_free = tree, is_free
        self.parsed, self.folder_is_free = functools.cache(self._parse), functools.cache(self._folder_is_free)
        self.build_files = {posixpath.dirname(path) for path in tree.files
                            if posixpath.basename(path) == BUILD_FILE and path.startswith(BUILT)}

    @functools.cached_property
    def libraries(self):
        """{library: [(folder of the build file that adds it, the library it is another name for)]}."""
        found = {}
        for folder in sorted(self.build_files):
            for name, other in self.parsed(folder).libraries().items():
                found.setdefault(name, []).append((folder, other))
        return found

    def _parse(self, folder):
        path = f'{folder}/{BUILD_FILE}'
        return BuildFile(path, self.tree.read(path))

    def _folder_is_free(self, folder):
        """Whether all code of a component is free: its files, and the sources that its build file takes from elsewhere."""
        if folder not in self.build_files:
            return False
        table = areas.load()
        held = [path for path in self.tree.files if path.startswith(f'{folder}/') and path != f'{folder}/{BUILD_FILE}'
                and not areas.matches(path, table.ignored) and areas.mains_that_build(path)]
        sources = self.parsed(folder).sources()
        return bool(sources) and all(path in self.tree.files and self.is_free(path) for path in (*held, *sources))

    def library_is_free(self, name, seen=()):
        places = self.libraries.get(name, [])
        return bool(places) and name not in seen and all(
            self.library_is_free(other, (*seen, name)) if other else self.folder_is_free(folder) for folder, other in places)

    def _real_name(self, library):
        """The library behind another name for it."""
        for _ in range(10):
            others = {other for _, other in self.libraries.get(library, [])}
            if len(others) != 1 or None in others:
                break
            library = others.pop()
        return library

    def identify(self, build_file, kind, text):
        """What a word of a build file stands for if that is free code, or None."""
        if kind == LIBRARY:
            return (kind, self._real_name(text)) if self.library_is_free(text) else None
        if kind == COMPONENT:
            folders = [folder for folder in self.build_files if posixpath.basename(folder) == text]
            return (kind, text) if folders and all(map(self.folder_is_free, folders)) else None
        path = build_file.path(text)
        if kind == FOLDER:
            free = path is not None and self.folder_is_free(path)
        else:
            free = kind == SOURCE and path in self.tree.files and path.endswith(SOURCES) and self.is_free(path)
        return (kind, path) if free else None

    def parts(self, path):
        build_file = self.parsed(posixpath.dirname(path))
        return build_file.parts(functools.partial(self.identify, build_file))


class Judge:
    """Says of each changed path why it needs no hardware test, if so."""

    def __init__(self, base, head, tip=None):
        """`base` is where the change began, and `tip` what its base branch holds now, if that is another commit."""
        self.base, self.head, self.tip, self.notes = base, head, tip, []
        self.tables = self._tables()
        self.names = [_Names(tree, self._code) for tree in (base, head)] if self.tables else []

    def _tables(self):
        """The tables of all sides, or none if one of them frees nothing."""
        found = []
        for side, tree in (('base', self.base), ('base branch now', self.tip), ('change', self.head)):
            if tree is None:
                continue
            try:
                found.append(areas.parse(tree.read(TABLE) or ''))
            except ValueError as exc:
                self.notes.append(f'the area table of the {side} can\'t be read, so no path is free: {exc}')
                return []
        return found if all(any(area.free for area in table.areas) for table in found) else []

    def _area(self, path, *, codes=False):
        """The free area that holds a path in both tables as portable code, or None. `codes` looks behind the safety areas."""
        area = None
        for table in self.tables:
            area = next((area for area in table.areas if areas.matches(path, area.paths) and not (codes and area.safety)), None)
            if area is None or area.free is None or areas.matches(path, area.platform):
                return None
        return area

    def _code(self, path):
        """Whether a source or definition file is free by its area alone."""
        return bool(path) and path.endswith((*SOURCES, *DEFINITIONS)) and self._area(path) is not None

    def why(self, path):
        """The reason why a changed path is free, or None."""
        if not self.tables:
            return None
        if self._code(path):
            return f'portable code of {self._area(path).name}'
        if path in (CODES, CODES_HEADER):
            return self._codes(path)
        if posixpath.basename(path) == BUILD_FILE and path.startswith(BUILT):
            return self._build_file(path)
        return None

    def _codes(self, path):
        """The diagnostic codes count as safety code only where one disarms or blocks ARM."""
        area = self._area(path, codes=True)
        if area is None or any(name not in tree.files for name in (CODES, CODES_HEADER) for tree in (self.base, self.head)):
            return None
        try:
            before, after = ((stopping_codes(tree.read(CODES)), stopping_entries(tree.read(CODES_HEADER)))
                             for tree in (self.base, self.head))
        except (ImportError, ValueError, KeyError, TypeError, AttributeError):
            return None
        return f'{area.name}, and no code that disarms or blocks ARM changed' if before == after else None

    def _build_file(self, path):
        if any(path not in tree.files for tree in (self.base, self.head)):
            return None
        # A component with safety code gets no other code without a run. The file of a target also lists the rest.
        if '/targets/' not in path and any((area := table.find(path)) and area.safety for table in self.tables):
            return None
        try:
            before, after = (names.parts(path) for names in self.names)
        except ValueError:
            return None
        return 'only names of free code changed' if only_names_differ(before, after) else None


def judge(base, *, worktree=False):
    """The judge of what changed between the merge base with `base` and HEAD, or the working tree."""
    start, tip = (state.git(*args).decode().strip() for args in (
        ('merge-base', base, 'HEAD'), ('rev-parse', '--verify', f'{base}^{{commit}}')))
    return Judge(Tree(start), Tree(None if worktree else 'HEAD'), None if tip == start else Tree(tip))
