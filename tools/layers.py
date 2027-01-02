#!/usr/bin/env python3
"""Check the firmware's layers and its banned calls against tools/layers.yaml.

    python tools/layers.py            # every finding, exit 1 when there is one
    python tools/layers.py --pairs    # the same-layer dependencies, with their headers

It reads the table and the sources: the tracked files and the new ones that git
doesn't ignore. It needs no compiler. The rules are in firmware/README.md
("Layers") and the decisions in static_analysis/D-9 to static_analysis/D-15,
static_analysis/D-37, static_analysis/D-38 and static_analysis/D-40.

A finding is `file:line: rule: message`. Needs PyYAML.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass, field
from fnmatch import fnmatchcase
import itertools
from pathlib import Path
import posixpath
import re
import subprocess
import sys

import yaml

ROOT = Path(__file__).resolve().parents[1]
TABLE = 'tools/layers.yaml'
DOC = 'firmware/README.md#layers'
HEADERS = ('.h', '.hh', '.hpp', '.hxx', '.inc', '.inl', '.ipp', '.tpp')
SOURCES = ('.c', '.cc', '.cpp', '.cxx', '.s', '.S', *HEADERS)
# Every folder directly below one of these has a row, whatever its name. `*` is one folder.
ROW_PARENTS = ('firmware', 'firmware/components', 'firmware/platforms/*', 'firmware/targets', 'aux_controller',
               'aux_controller/targets')
SHARED_LIBRARIES = ('protocol', 'hwcaps')
PLATFORMS = 'firmware/platforms/'
PLATFORM_LAYER = 6
INCLUDE_FOLDERS = ('include', 'priv_include')
TESTS = 'test'  # the folder of a component's own tests; it is not in the graph


@dataclass(frozen=True, order=True)
class Finding:
    file: str
    line: int
    rule: str
    message: str

    def __str__(self):
        return f'{self.file}:{self.line}: {self.rule}: {self.message}'


class TableError(Exception):
    """The table can't be read at all."""


# -- The table -----------------------------------------------------------------------------


class _Loader(yaml.SafeLoader):
    """Mappings carry the line they start on, as `__line__`."""


def _mapping(loader, node):
    values = {}
    for key_node, value_node in node.value:
        key = loader.construct_object(key_node, deep=True)
        if key in values:
            raise TableError(f'{TABLE}:{key_node.start_mark.line + 1}: table: {key} is there twice')
        values[key] = loader.construct_object(value_node, deep=True)
        if isinstance(values[key], dict):
            values[key]['__line__'] = key_node.start_mark.line + 1
    values.setdefault('__line__', node.start_mark.line + 1)
    return values


_Loader.add_constructor(yaml.resolver.BaseResolver.DEFAULT_MAPPING_TAG, _mapping)


def _items(mapping):
    return [(key, value) for key, value in (mapping or {}).items() if key != '__line__']


@dataclass(frozen=True)
class Node:
    """One place in the graph: a component, or a component's backend in a platform folder."""
    name: str
    layer: int
    component: str               # what it counts as in the search for cycles (static_analysis/D-37)
    platform: str | None = None  # the platform folder it lies in
    kind: str = 'component'      # component, backend, target or adapter


@dataclass
class Row:
    folder: str
    line: int
    node: Node | None = None                                       # None: not a component, or split
    parts: list[tuple[Node, list[str]]] = field(default_factory=list)  # a folder that serves several
    platform: str | None = None
    include: list[str] = field(default_factory=list)               # include folders beside include/, priv_include/
    sdk: list[str] = field(default_factory=list)                   # headers that stand in for an SDK's

    def node_of(self, path):
        """The node of a file in this folder; None when the row gives it none."""
        if not self.parts:
            return self.node
        inner = path[len(self.folder) + 1:]
        for node, patterns in self.parts:
            if any(fnmatchcase(inner, pattern) for pattern in patterns):
                return node
        return None


def name_of(folder):
    for prefix in ('firmware/components/', PLATFORMS, 'firmware/'):
        if folder.startswith(prefix):
            return folder[len(prefix):]
    return folder


def platform_of(folder):
    return folder[len(PLATFORMS):].split('/')[0] if folder.startswith(PLATFORMS) else None


class Table:
    def __init__(self, path):
        try:
            data = yaml.load(path.read_text(encoding='utf-8'), Loader=_Loader)
        except (OSError, yaml.YAMLError) as error:
            raise TableError(f'{TABLE}:1: table: {error}') from None
        self.findings = []
        self.rows = {}
        self.layers = {number: text for number, text in _items(data.get('layers'))}
        for folder, entry in _items(data.get('folders')):
            self._row(folder, entry)
        self.nodes = {}
        for row in self.rows.values():
            for node in [row.node, *(part for part, _ in row.parts)]:
                if node:
                    self.nodes[node.name] = node
        self.supplied = {name: entry for name, entry in _items(data.get('supplied_headers'))}
        self.outside = {group: entry for group, entry in _items(data.get('outside_headers'))}
        self.matched = set()  # the patterns of outside_headers that some header matched
        self.exceptions = data.get('exceptions') or []
        self.cmake = data.get('cmake') or {}
        self.banned = data.get('banned_calls') or []
        self._keys(data)
        self._check()

    def _keys(self, data):
        """An unknown key is a finding: a misspelled one would switch its rule off without a word."""
        self._known(data, 'the table', ('layers', 'folders'),
                    ('supplied_headers', 'outside_headers', 'exceptions', 'cmake', 'banned_calls'))
        for name, entry in self.supplied.items():
            self._known(entry, f'the supplied header {name}', ('owner', 'providers'), ('generated',))
        for group, entry in self.outside.items():
            self._known(entry, f'the outside group {group}', ('headers',), ('allowed_in',))
        for entry in self.exceptions:
            self._known(entry, f'the exception {entry.get("from")} -> {entry.get("to")}', ('from', 'to'),
                        ('headers', 'build_only', 'reason'))
        self._known(self.cmake, 'cmake', (), ('read', 'includes', 'functions', 'targets', 'variables', 'outside'))
        for ban in self.banned:
            self._known(ban, f'the banned call {ban.get("pattern")}', ('pattern', 'where', 'instead', 'document'),
                        ('allowed',))

    def _known(self, entry, what, needed, optional):
        keys = {key for key, _ in _items(entry)}
        line = entry.get('__line__', 1)
        if set(needed) - keys:
            raise TableError(f'{TABLE}:{line}: table: {what} needs {", ".join(sorted(set(needed) - keys))}')
        unknown = keys - set(needed) - set(optional)
        if unknown:
            self.problem(line, f'{what} has an unknown key: {", ".join(sorted(map(str, unknown)))}')

    def problem(self, line, message):
        self.findings.append(Finding(TABLE, line, 'table', message))

    def _row(self, folder, entry):
        line = entry['__line__']
        row = Row(folder, line, platform=platform_of(folder), include=list(entry.get('include') or []),
                  sdk=list(entry.get('sdk_headers') or []))
        self.rows[folder] = row
        unknown = {key for key, _ in _items(entry)} - {'layer', 'kind', 'backend_of', 'not_a_component', 'parts',
                                                       'include', 'sdk_headers'}
        if unknown:
            self.problem(line, f'{folder} has an unknown key: {", ".join(sorted(unknown))}')
        kinds = [key for key in ('layer', 'backend_of', 'not_a_component', 'parts') if key in entry]
        if len(kinds) != 1:
            self.problem(line, f'{folder} needs one of layer, backend_of, parts or not_a_component')
            return
        if kinds == ['layer']:
            if entry['layer'] not in self.layers:
                self.problem(line, f'{folder} names layer {entry["layer"]}, which the table does not list')
            row.node = Node(name_of(folder), entry['layer'], name_of(folder), row.platform,
                            entry.get('kind', 'component'))
        elif kinds == ['backend_of']:
            row.node = self._backend(row, entry['backend_of'])
        elif kinds == ['parts']:
            for part in entry['parts']:
                self._known(part, f'a part of {folder}', ('backend_of', 'files'), ())
            row.parts = [(self._backend(row, part['backend_of']), list(part['files'])) for part in entry['parts']]
        elif not str(entry['not_a_component'] or '').strip():
            self.problem(line, f'{folder} needs the reason why it is not a component')

    def _backend(self, row, component):
        return Node(f'{row.platform}/{component}', PLATFORM_LAYER, component, row.platform, 'backend')

    def _check(self):
        """What the table alone can tell."""
        for row in self.rows.values():
            for node in [row.node, *(part for part, _ in row.parts)]:
                if node and node.kind == 'backend':
                    if node.component not in self.nodes:
                        self.problem(row.line, f'{row.folder} is the backend of {node.component}, which has no row')
                    if not row.platform:
                        self.problem(row.line, f'{row.folder} is a backend outside {PLATFORMS}')
        seen = set()
        for entry in self.exceptions:
            line, pair = entry['__line__'], (entry.get('from'), entry.get('to'))
            text = f'the exception {pair[0]} -> {pair[1]}'
            if pair in seen:
                self.problem(line, f'{text} is there twice')
            seen.add(pair)
            missing = [name for name in pair if name not in self.nodes]
            if missing:
                self.problem(line, f'{text} names {", ".join(map(str, missing))}, which has no row')
                continue
            if not str(entry.get('reason') or '').strip():
                self.problem(line, f'{text} has no reason')
            source, target = (self.nodes[name] for name in pair)
            apart = separated(source, target)
            if apart:
                self.problem(line, f'{text}: {apart}, and no exception can allow it')
            elif source.layer != target.layer:
                self.problem(line, f'{text} joins two layers; an exception is only for one layer')
        for name, entry in self.supplied.items():
            owner = entry.get('owner')
            if owner not in self.nodes and owner not in self.platforms():
                self.problem(entry['__line__'], f'the owner of {name}, {owner}, has no row')
            for provider in entry.get('providers') or []:
                if provider not in self.nodes:
                    self.problem(entry['__line__'], f'a provider of {name}, {provider}, has no row')

    def platforms(self):
        return {row.platform for row in self.rows.values() if row.platform}

    def exception(self, source, target):
        for entry in self.exceptions:
            if (entry.get('from'), entry.get('to')) == (source.name, target.name):
                return entry
        return None

    def row_of(self, path):
        """The row whose folder holds a path: the innermost one."""
        while path:
            if path in self.rows:
                return self.rows[path]
            path = posixpath.dirname(path)
        return None

    def group_of(self, header):
        for group, entry in self.outside.items():
            for pattern in entry.get('headers') or []:
                if fnmatchcase(header, pattern):
                    self.matched.add((group, pattern))
                    return group
        return None


def separated(source, target):
    """Why two places may never depend on each other, or None."""
    if source.platform and target.platform and source.platform != target.platform:
        return f'{source.name} and {target.name} are in two platforms'
    if source.kind == target.kind == 'target':
        return f'{source.name} and {target.name} are two targets'
    if source.kind == target.kind == 'adapter':
        return f'{source.name} and {target.name} are two adapters of the aux runtime'
    return None


# -- Sources -------------------------------------------------------------------------------

_TOKENS = re.compile(r'''
    //(?:\\\r?\n|[^\n])*
  | /\*.*?\*/
  | \b(?:u8|[uUL])?R"(?P<tag>[^()\\\s]{0,16})\(.*?\)(?P=tag)"
  | (?:\b(?:u8|[uUL]))?"(?:\\.|[^"\\\n])*"
  | \b\d(?:'?[\w.])*
  | (?:\b(?:u8|[uUL]))?'(?:\\.|[^'\\\n])+'
''', re.VERBOSE | re.DOTALL)
_GAP = r'(?:[ \t]|\\\r?\n)*'  # a backslash joins the next line
_INCLUDE = re.compile(rf'^[ \t]*(?:\#|%:){_GAP}(?:include(?:_next)?|import)\b{_GAP}(.*)$', re.MULTILINE)

_STANDARD = re.compile(r'[a-z_]+')  # a header of the C++ standard library


def blank(text):
    """The source with its comments and the contents of its strings blanked, every offset kept."""
    def replace(match):
        token = match.group(0)
        if token[0].isdigit():
            return token
        blanked = re.sub(r'[^\n]', ' ', token)
        return blanked if token.startswith(('//', '/*')) else '"' + blanked[1:-1] + '"'
    return _TOKENS.sub(replace, text)


def line_at(text, offset):
    return text.count('\n', 0, offset) + 1


def includes(text, code):
    """(line, header, quoted) of each #include; header is None when a macro names it."""
    for match in _INCLUDE.finditer(code):
        written = text[match.start(1):match.end(1)]
        name = re.match(r'"([^"]+)"|<([^>]+)>', written)
        yield (line_at(code, match.start(1)), (name.group(1) or name.group(2)) if name else None,
               bool(name and name.group(1)))


@dataclass
class Dependency:
    source: Node
    target: Node
    file: str
    line: int
    header: str | None  # None: from a CMake file
    text: str


class Tree:
    """The files of the repository, and which header names each folder offers."""

    def __init__(self, root, table):
        self.root, self.table = root, table
        self.files = sorted(self._list())
        self.known = set(self.files)
        self.offers = defaultdict(dict)  # header name -> {row folder: [paths]}
        for path in self.files:
            row = table.row_of(path)
            if row and path.endswith(HEADERS):
                for name in self._names(row, path):
                    self.offers[name].setdefault(row.folder, []).append(path)

    def _list(self):
        roots = sorted({folder.split('/')[0] for folder in self.table.rows} | {'firmware', 'aux_controller'})
        run = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard', '--', *roots],
                             cwd=self.root, capture_output=True, text=True, encoding='utf-8', check=True)
        return {path for path in run.stdout.split('\0') if path and (self.root / path).is_file()}

    @staticmethod
    def _names(row, path):
        """The names a header has from the include folders of its row."""
        inner = path[len(row.folder) + 1:]
        parts = inner.split('/')
        for index in range(len(parts)):
            folder = '/'.join(parts[:index])
            if (parts[index - 1] in INCLUDE_FOLDERS if index else False) or \
                    any(fnmatchcase(folder or '.', pattern) for pattern in row.include):
                yield '/'.join(parts[index:])

    def read(self, path):
        return (self.root / path).read_text(encoding='utf-8', errors='replace')


# -- CMake ---------------------------------------------------------------------------------

_CMAKE = re.compile(r'''
    (?P<comment>\#\[(?P<eq>=*)\[.*?\](?P=eq)\] | \#[^\n]*)
  | (?P<bracket>\[(?P<beq>=*)\[.*?\](?P=beq)\])
  | (?P<string>"(?:\\.|[^"\\])*")
  | (?P<open>\() | (?P<close>\))
  | (?P<word>(?:\\.|\$\{[^}]*\}|\$<|[^\s()"\#\\])+)
''', re.VERBOSE | re.DOTALL)
_VARIABLE = re.compile(r'\$\{([\w.-]+)\}')
_SCOPE = {'PUBLIC', 'PRIVATE', 'INTERFACE', 'STATIC', 'SHARED', 'OBJECT', 'MODULE', 'SYSTEM', 'BEFORE', 'AFTER',
          'EXCLUDE_FROM_ALL', 'IMPORTED', 'GLOBAL', 'LINK_PUBLIC', 'LINK_PRIVATE', 'WHOLE_ARCHIVE'}
THIS_COMPONENT = '<this component>'
_IDF_KEYS = {'SRCS', 'SRC_DIRS', 'EXCLUDE_SRCS', 'INCLUDE_DIRS', 'PRIV_INCLUDE_DIRS', 'LDFRAGMENTS', 'REQUIRES',
             'PRIV_REQUIRES', 'REQUIRED_IDF_TARGETS', 'EMBED_FILES', 'EMBED_TXTFILES', 'KCONFIG',
             'KCONFIG_PROJBUILD', 'WHOLE_ARCHIVE'}
MAX_VALUES = 64
# The commands that declare no dependency. One that is neither here nor in CMakeFile.one() is a finding.
_HARMLESS = {'add_custom_command', 'cmake_minimum_required', 'cmake_parse_arguments', 'configure_file',
             'drivelink_require_assigned_usb_id', 'drivelink_warnings', 'else',
             'elseif', 'find_package', 'include_guard', 'install', 'message', 'option', 'project', 'return',
             'target_compile_definitions', 'target_compile_features', 'write_basic_package_version_file'}
# Where the commands that compute a value name the variable they set; None: they set none.
_RESULT = {'file': {'READ': 2, 'STRINGS': 2, 'SHA256': 2, 'GLOB': 1, 'GLOB_RECURSE': 1, 'WRITE': None},
           'string': {'APPEND': 1, 'JSON': 1, 'LENGTH': 2, 'REGEX MATCH': 3, 'REGEX REPLACE': 4, 'TOLOWER': 2,
                      'TOUPPER': 2},
           'list': {'FILTER': 1, 'GET': -1, 'JOIN': -1, 'LENGTH': 2, 'REMOVE_DUPLICATES': 1, 'REMOVE_ITEM': 1,
                    'SORT': 1, 'TRANSFORM': 1},
           'math': {'EXPR': 1}}
_OPTIONS = {'add_compile_options', 'add_link_options', 'target_compile_options', 'target_link_options'}
# An option that adds an include folder, a header or a library.
_DEPENDS_OPTION = re.compile(r'(?:^|[\s;:,])-(?:I|l|i(?:dirafter|macros|nclude|prefix|quote|system))|\.a(?:$|[\s;>])')
_PROPERTIES = {'CMAKE_CONFIGURE_DEPENDS', 'COMPILE_DEFINITIONS', 'CXX_EXTENSIONS', 'EXPORT_NAME', 'LINK_DEPENDS',
               'OUTPUT_NAME', 'POSITION_INDEPENDENT_CODE', 'STRINGS', 'SUFFIX'}
# Variables that CMake or ESP-IDF turns into dependencies by itself.
_DEPENDS_VARIABLE = re.compile(r'COMPONENT_\w+|(?:CMAKE_)?\w*(?:_LIBRARIES|INCLUDE_DIRECTORIES|INCLUDE_CURRENT_DIR)')


@dataclass
class Command:
    name: str
    line: int
    words: list[str]


def cmake_commands(text):
    """The commands of a CMake file; raises ValueError(line, what) on one it can't read."""
    commands, current, depth, name = [], None, 0, None
    position = 0
    while position < len(text):
        if text[position].isspace():
            position += 1
            continue
        match = _CMAKE.match(text, position)
        if not match:
            raise ValueError(line_at(text, position), 'text that is no CMake')
        position = match.end()
        token, line = match.group(0), line_at(text, match.start())
        if match.group('comment'):
            continue
        if depth == 0:
            if match.group('word') and name is None:
                name = (token.lower(), line)
            elif match.group('open') and name:
                current, depth = Command(name[0], name[1], []), 1
            else:
                raise ValueError(line, f'{token!r} outside a command')
        elif match.group('open'):
            depth += 1
        elif match.group('close'):
            depth -= 1
            if depth == 0:
                commands.append(current)
                current, name = None, None
        elif match.group('string'):
            current.words.append(re.sub(r'\\(.)', r'\1', token[1:-1], flags=re.DOTALL))
        else:
            current.words.append(token)
    if depth or name:
        raise ValueError(line_at(text, len(text)), 'a command without its end')
    return commands


class CMakeFile:
    """The dependencies one CMake file declares: links, requirements and paths.

    Every branch of an if() counts. A variable that a branch changes keeps each of its
    values. One that the file doesn't set must be in the table's `cmake.variables`. A
    command, a property or a value that this class doesn't know is a finding.
    """

    def __init__(self, checker, path):
        self.checker, self.path = checker, path
        self.table = checker.table
        self.folder = posixpath.dirname(path)
        self.row = self.table.row_of(path)
        self.local = checker.defined.get(path, {})  # the targets this file defines -> their places
        self.values = {'CMAKE_CURRENT_LIST_DIR': [[self.folder]], 'CMAKE_CURRENT_SOURCE_DIR': [[self.folder]],
                       'CMAKE_CURRENT_BINARY_DIR': [['<build>']], 'CMAKE_BINARY_DIR': [['<build>']],
                       'COMPONENT_LIB': [[THIS_COMPONENT]], 'DRIVELINK_ROOT': [['.']]}
        self.depth = 0
        self.function = None

    def fail(self, line, message):
        self.checker.found(self.path, line, 'cmake', message)

    def expand(self, word, line, partial=False):
        """Every value of a word, each a list of words; a variable it can't know is an error.

        With `partial`, an unknown variable stays, as `<NAME>`: a path whose start
        already names a folder of the table needs no more.
        """
        results = ['']
        position = 0
        for match in _VARIABLE.finditer(word):
            name = match.group(1)
            values = self.values.get(name)
            if values is None:
                if name in self.checker.variables:
                    self.checker.used_names['variables'].add(name)
                    values = [self.checker.variables[name]]
                elif name in self.checker.shared:
                    values = self.checker.shared[name]
                elif partial:
                    values = [[f'<{name}>']]
                else:
                    self.fail(line, f"can't tell what ${{{name}}} holds; list it under cmake.variables in {TABLE}")
                    return []
            texts = {';'.join(value) for value in values}
            results = [f'{start}{word[position:match.start()]}{text}' for start in results for text in sorted(texts)]
            position = match.end()
        results = [start + word[position:] for start in results]
        if len(results) > MAX_VALUES:
            self.fail(line, f'{word} has more than {MAX_VALUES} values')
        return [item for result in results[:MAX_VALUES] for item in result.split(';') if item]

    def words(self, command, partial=False):
        return [item for word in command.words for item in self.expand(word, command.line, partial)]

    def run(self):
        try:
            commands = cmake_commands(self.checker.tree.read(self.path))
        except ValueError as error:
            self.fail(error.args[0], f"can't read {error.args[1]}")
            return
        self.block(commands)
        if self.row and self.row.node and self.row.node.kind == 'target':
            for name, values in self.values.items():
                known = self.checker.shared.setdefault(name, [])
                known += [value for value in values if value not in known]

    def block(self, commands):
        index = 0
        while index < len(commands):
            command = commands[index]
            if command.name == 'foreach':
                end = self.end_of(commands, index, 'foreach', 'endforeach')
                self.loop(command, commands[index + 1:end])
                index = end
            elif command.name in ('function', 'macro'):
                end = self.end_of(commands, index, command.name, f'end{command.name}')
                outer, self.function = dict(self.values), command.words[0]
                self.values.update({name: [[f'<{name}>']] for name in command.words[1:]})
                self.block(commands[index + 1:end])
                self.values, self.function = outer, None
                index = end
            elif command.name == 'if':
                self.depth += 1
            elif command.name == 'endif':
                self.depth -= 1
            else:
                self.one(command)
            index += 1

    @staticmethod
    def end_of(commands, index, start, end):
        depth = 0
        for at in range(index, len(commands)):
            depth += (commands[at].name == start) - (commands[at].name == end)
            if depth == 0:
                return at
        return len(commands)

    def loop(self, command, body):
        name, rest = command.words[0], command.words[1:]
        items = []
        if rest and rest[0] == 'IN':
            for word in rest[1:]:
                if word in ('ITEMS', 'LISTS'):
                    mode = word
                elif mode == 'ITEMS':
                    items += self.expand(word, command.line, partial=True)
                else:
                    items += self.expand(f'${{{word}}}', command.line, partial=True)
        else:
            items = [item for word in rest for item in self.expand(word, command.line, partial=True)]
        self.values[name] = [[item] for item in items] or [[]]
        self.block(body)

    def assign(self, name, value):
        if self.depth:
            self.values.setdefault(name, [])
            if value not in self.values[name]:
                self.values[name] = [*self.values[name], value]
        else:
            self.values[name] = [value]

    def one(self, command):
        words = command.words
        if command.name in ('set', 'list') and words and not self.settable(command):
            return
        if command.name == 'set' and words:
            value = list(itertools.takewhile(lambda word: word not in ('CACHE', 'PARENT_SCOPE'), words[1:]))
            self.assign(words[0], [item for word in value for item in self.expand(word, command.line, partial=True)])
        elif command.name == 'list' and len(words) > 1 and words[0] in ('APPEND', 'PREPEND'):
            added = [item for word in words[2:] for item in self.expand(word, command.line, partial=True)]
            self.values[words[1]] = [*self.values.get(words[1], []), added]
        elif command.name in _RESULT and words:
            self.computed(command)
        elif command.name in ('find_program', 'idf_build_get_property') and words:
            self.assign(words[0], [f'<{words[0]}>'])
        elif command.name == 'get_filename_component' and len(words) > 2:
            if words[2] in ('ABSOLUTE', 'REALPATH'):
                self.assign(words[0], [self.place(item) for item in self.expand(words[1], command.line, partial=True)])
            else:
                self.assign(words[0], [f'<{words[0]}>'])
        elif command.name == 'idf_component_register':
            self.idf_component(command)
        elif command.name in ('add_library', 'add_executable', 'target_sources'):
            if 'ALIAS' not in words:
                self.sources(command)
        elif command.name in ('target_include_directories', 'include_directories'):
            start = 1 if command.name.startswith('target') else 0
            sources = self.owners(words[0], command.line) if start else [self.default()]
            for item in self.words(Command(command.name, command.line, words[start:]), partial=True):
                for source in sources if item not in _SCOPE else ():
                    self.path_to(source, item, command.line)
        elif command.name == 'add_subdirectory' and words:
            for item in self.expand(words[0], command.line, partial=True):
                self.adds(item, command.line)
        elif command.name == 'include' and words:
            self.include(command)
        elif command.name == 'target_link_libraries' and words:
            self.links(command)
        elif command.name in _OPTIONS:
            for item in self.words(command, partial=True):
                self.option(item, command.line)
        elif command.name in ('set_property', 'set_source_files_properties', 'set_target_properties'):
            self.properties(command)
        elif command.name in self.checker.functions:
            self.call(command)
        elif command.name not in _HARMLESS:
            self.fail(command.line, f"can't read {command.name}(); write it another way, or teach it to "
                                    'tools/layers.py')

    def settable(self, command):
        """False for a variable that is a dependency by itself; set() and list() alike."""
        name = command.words[0] if command.name == 'set' else command.words[1] if len(command.words) > 1 else ''
        if _DEPENDS_VARIABLE.fullmatch(name):
            self.fail(command.line, f"can't read a dependency from {name}; name it in the command that has the target")
            return False
        if name.startswith('CMAKE_'):
            for item in self.words(command, partial=True):
                self.option(item, command.line)
        return True

    def computed(self, command):
        """A command that computes a variable: its value is unknown from here on."""
        words = command.words
        mode = ' '.join(words[:2]) if words[0] == 'REGEX' else words[0]
        if mode not in _RESULT[command.name]:
            self.fail(command.line, f"can't read {command.name}({mode}); teach it to tools/layers.py")
            return
        at = _RESULT[command.name][mode]
        if at is not None and at < len(words):
            self.values[words[at]] = [[f'<{words[at]}>']]

    def option(self, item, line):
        if _DEPENDS_OPTION.search(item):
            self.fail(line, f'the option {item} adds a header or a library; use target_include_directories or '
                            'target_link_libraries')

    def properties(self, command):
        words = command.words
        if command.name == 'set_property':
            names = words[words.index('PROPERTY') + 1:][:1] if 'PROPERTY' in words else []
        else:
            names = words[words.index('PROPERTIES') + 1::2] if 'PROPERTIES' in words else []
        for name in names:
            if name not in _PROPERTIES:
                self.fail(command.line, f"can't read the property {name}; use the command for it, or teach it to "
                                        'tools/layers.py')

    def include(self, command):
        for item in self.expand(command.words[0], command.line, partial=True):
            place = self.place(item)
            if self.checker.listed('includes', item) or self.checker.listed('includes', place):
                continue
            if place in self.checker.tree.known and self.checker.has_layers(place):
                self.adds(place, command.line)
            else:
                self.fail(command.line, f'includes {item}, which is not read; list it under cmake.includes in {TABLE}')

    def adds(self, path, line):
        """Another folder or CMake file: it is read by itself, and this file depends on its place."""
        place = self.place(path)
        lists = f'{place}/CMakeLists.txt'
        if lists in self.checker.tree.known and not self.checker.has_layers(lists):
            self.fail(line, f'adds {place}, which is not read; list it under cmake.read in {TABLE}')
        elif self.row or self.function:
            self.path_to(self.default(), place, line)

    def call(self, command):
        """A call of a function of ours: a target that it is given counts for what the function builds."""
        component = self.checker.functions[command.name]
        source = self.table.nodes.get(component) if component else self.default()
        for item in self.words(command, partial=True):
            target = self.checker.targets.get(item)
            if target and source:
                self.checker.depends(source, target, self.path, command.line, None, f'gives {command.name}() {item}')

    # What a file means by itself, by one of its targets, and by the target of another file.

    def default(self):
        """The place that owns this file, or the function it is in."""
        component = self.checker.functions.get(self.function) if self.function else None
        return self.table.nodes.get(component) if component else self.row.node if self.row else None

    def owners(self, target, line):
        """The places of the targets that a word names; [None] when only the caller knows."""
        owners = []
        for name in self.expand(target, line):
            if name in self.local:
                owners.append(self.local[name])
            elif target in self.local:
                owners.append(self.default())  # add_library(${name} ...) in this file
            elif name == THIS_COMPONENT:
                owners.append(self.this_component())
            elif name.startswith('<'):
                owners.append(self.table.nodes.get(self.checker.functions.get(self.function)))
            elif name in self.checker.targets:
                owners.append(self.checker.targets[name])
            elif not self.checker.listed('outside', name):
                self.fail(line, f'{name} is a target that no CMake file of the table defines')
        return owners

    def this_component(self):
        """The place of the ESP-IDF component that this file registers."""
        return self.checker.target_place(self.path, 'COMPONENT_LIB') or self.default()

    def place(self, path):
        """A path relative to the repository; one in the build folder or outside starts with `<`."""
        if path.startswith(('<', '/', '$<')):
            return path if path.startswith('<') else '<outside>'
        inside = path if path.split('/')[0] in self.checker.top or path.startswith('./') else \
            posixpath.join(self.folder, path)
        return posixpath.normpath(inside)

    def idf_component(self, command):
        key, source = None, self.this_component()
        for word in command.words:
            for item in self.expand(word, command.line, partial=True):
                if item in _IDF_KEYS:
                    key = item
                elif key in ('SRCS', 'SRC_DIRS'):
                    self.path_to(source, item, command.line, compiles=True)
                elif key in ('INCLUDE_DIRS', 'PRIV_INCLUDE_DIRS'):
                    self.path_to(source, item, command.line)
                elif key in ('REQUIRES', 'PRIV_REQUIRES'):
                    self.requires(source, item, command.line)

    def requires(self, source, name, line):
        target = self.checker.idf_components.get(name)
        if target:
            self.checker.depends(source, target, self.path, line, None, f'requires {name}')
        elif not self.checker.listed('outside', name):
            self.fail(line, f'requires {name}, which is no component here; an ESP-IDF one goes under '
                            f'cmake.outside in {TABLE}')

    def sources(self, command):
        items = self.words(Command(command.name, command.line, command.words[1:]), partial=True)
        for source in self.owners(command.words[0], command.line):
            for item in items:
                if item not in _SCOPE:
                    self.path_to(source, item, command.line, compiles=True)

    def path_to(self, source, path, line, compiles=False):
        generator = re.fullmatch(r'\$<(\w+):(.*)>', path)
        if generator:
            if generator.group(1) == 'INSTALL_INTERFACE':
                return
            path = generator.group(2)
        if '$' in path:
            self.fail(line, f"can't tell which path {path} is")
            return
        place = self.place(path)
        if place.startswith('<') or place.split('/')[0] in ('vendor', 'build'):
            unknown = re.match(r'<([A-Za-z_]\w*)>', place)
            if unknown and unknown.group(1) not in ('build', 'outside'):
                self.fail(line, f"can't tell what ${{{unknown.group(1)}}} holds; list it under cmake.variables "
                                f'in {TABLE}')
            return
        row = self.table.row_of(place)
        if row is None:
            self.fail(line, f'{place} is in no folder of {TABLE}')
            return
        if row is self.row and not self.function:
            return  # its own files, or a header that a target supplies
        node = row.node
        if row.parts:
            # A folder that several components share: a file says which one, a folder doesn't.
            node = row.node_of(place) if place in self.checker.tree.known else None
        if source is None and node:
            self.nameless(line, f'uses {place}')
            return
        if node is None or source is None:
            self.checker.crosses(self.row, row, self.path, line, place)
            return
        if compiles and self.function and node.component != source.component:
            self.fail(line, f'{self.function}() builds {source.component} and compiles {place}, which is '
                            f"{node.component}'s")
        if node.kind == 'backend' and node.component == source.component:
            return  # a component builds its own backends
        self.checker.depends(source, node, self.path, line, None, f'uses {place}')

    def nameless(self, line, what):
        self.fail(line, f'{self.function}() {what}; name the component it builds under cmake.functions in {TABLE}'
                  if self.function else f'{what} for a target that no folder owns')

    def links(self, command):
        words = self.words(Command(command.name, command.line, command.words[1:]))
        sources = self.owners(command.words[0], command.line)
        for item in words:
            if item in _SCOPE:
                continue
            if item.startswith('-'):
                self.option(item, command.line)
                continue
            target = self.checker.targets.get(item)
            if target:
                for source in sources:
                    if source:
                        self.checker.depends(source, target, self.path, command.line, None, f'links {item}')
                    else:
                        self.nameless(command.line, f'links {item}')
            elif item.startswith('<'):
                self.fail(command.line, f"can't tell what ${{{item[1:-1]}}} links; list it under cmake.variables in "
                                        f'{TABLE}')
            elif not self.checker.listed('outside', item):
                self.fail(command.line, f'links {item}, which no CMake file of the table defines; an outside library '
                                        f'goes under cmake.outside in {TABLE}')


# -- The check -----------------------------------------------------------------------------


class Checker:
    def __init__(self, root, table):
        self.root, self.table = root, table
        self.tree = Tree(root, table)
        self.findings = list(table.findings)
        self.dependencies = []
        self.used = defaultdict(set)  # exception (from, to) -> the headers seen, None for CMake
        self.top = {path.split('/')[0] for path in self.tree.files} | {'vendor', 'cmake', 'tools', 'host', 'fixture'}
        cmake = table.cmake
        self.variables = {name: [str(item) for item in (value if isinstance(value, list) else [value])]
                          for name, value in _items(cmake.get('variables'))}
        self.lists = {}  # what the CMake files may name from outside: its patterns, by the key in the table
        for key in ('includes', 'outside'):
            self.lists[key] = cmake.get(key) or []
            if not isinstance(self.lists[key], list) or not all(re.search(r'\w', str(one)) for one in self.lists[key]):
                self.found(TABLE, cmake['__line__'], 'table', f'cmake.{key} is no list of names; `*` alone allows all')
        self.functions = {}    # the CMake functions that the files define -> the component each builds, or None
        self.defined = {}      # CMake file -> {target: its place}
        self.used_names = defaultdict(set)  # the entries of the table's cmake section that a file needed
        self.targets, self.idf_components = {}, {}
        self.shared = {}  # the variables that the firmware targets set for the components they add

    def listed(self, key, name):
        matches = [pattern for pattern in self.lists[key] if fnmatchcase(name, pattern)]
        self.used_names[key].update(matches)
        return bool(matches)

    def target_place(self, path, name):
        """The place that cmake.targets gives a target of this file, or None."""
        place = ((self.table.cmake.get('targets') or {}).get(posixpath.dirname(path)) or {}).get(name)
        if place:
            self.used_names['targets'].add((posixpath.dirname(path), name))
        return self.table.nodes.get(place)

    def found(self, file, line, rule, message):
        self.findings.append(Finding(file, line, rule, message))

    def run(self):
        self.assignment()
        self.supplied()
        self.shadowed()
        for path in self.tree.files:
            if path.endswith(SOURCES):
                self.source(path)
        self.cmake()
        self.exceptions()
        self.cycles()
        self.stale_bans()
        self.unused()
        return sorted(set(self.findings))

    # Rule 2: everything is assigned.

    def assignment(self):
        table, folders = self.table, set()
        for path in self.tree.files:
            parts = path.split('/')
            for parent in ROW_PARENTS:
                depth = parent.count('/') + 1
                if len(parts) > depth + 1 and fnmatchcase('/'.join(parts[:depth]), parent) and \
                        parent.count('/') == '/'.join(parts[:depth]).count('/'):
                    folders.add('/'.join(parts[:depth + 1]))
                elif len(parts) == depth + 1 and path.endswith(SOURCES) and \
                        fnmatchcase('/'.join(parts[:depth]), parent):
                    self.found(path, 1, 'assignment', f'a source outside the folders of {TABLE}')
        folders = {folder for folder in folders
                   if not any(fnmatchcase(parent, f'{folder}*') for parent in ROW_PARENTS)}
        folders |= {name for name in SHARED_LIBRARIES if any(path.startswith(f'{name}/') for path in self.tree.files)}
        for folder in sorted(folders - set(table.rows)):
            first = next(path for path in self.tree.files if path.startswith(f'{folder}/'))
            self.found(first, 1, 'assignment', f'{folder} has no row in {TABLE}; give it a layer ({DOC})')
        for folder, row in table.rows.items():
            files = [path for path in self.tree.files if path.startswith(f'{folder}/')]
            if not files:
                self.found(TABLE, row.line, 'assignment', f'{folder} has a row and no files')
            for path in files if row.parts else ():
                if path.endswith(SOURCES) and not self.is_sdk(row, path) and row.node_of(path) is None:
                    self.found(path, 1, 'assignment', f'no part of {folder} in {TABLE} lists it')
            for node, patterns in row.parts:
                for pattern in patterns:
                    if not any(fnmatchcase(path[len(folder) + 1:], pattern) for path in files):
                        self.found(TABLE, row.line, 'assignment', f'{folder}/{pattern} ({node.component}) is no file')

    @staticmethod
    def is_sdk(row, path):
        return any(fnmatchcase(path[len(row.folder) + 1:], pattern) for pattern in row.sdk)

    # Rule 7: the providers of a supplied header have it, and nobody else.

    def supplied(self):
        for name, entry in self.table.supplied.items():
            line = entry['__line__']
            providers = set(entry.get('providers') or [])
            holders = {node.name for paths in self.tree.offers.get(name, {}).values() for path in paths
                       for node in [self.node_of(path)] if node}
            for provider in sorted(providers - holders):
                if not entry.get('generated'):
                    self.found(TABLE, line, 'supplied', f'{provider} does not provide {name}')
            for holder in sorted(holders - providers):
                self.found(TABLE, line, 'supplied', f'{holder} has {name} too and is not among its providers')

    def shadowed(self):
        """A header of ours with an SDK's name would hide a dependency."""
        for name, folders in sorted(self.tree.offers.items()):
            group = self.table.group_of(name)
            for folder, paths in folders.items() if group else ():
                for path in paths:
                    if not self.is_sdk(self.table.rows[folder], path):
                        self.found(path, 1, 'include', f'{name} has the name of a header of {group} ({TABLE})')

    def node_of(self, path):
        row = self.table.row_of(path)
        return row.node_of(path) if row else None

    # Rules 1, 3, 5, 6 and 8, on the includes of one file; the banned calls.

    def source(self, path):
        row = self.table.row_of(path)
        if row is None or (row.node is None and not row.parts):
            return
        if path[len(row.folder) + 1:].split('/')[0] == TESTS:
            return
        node, sdk = row.node_of(path), self.is_sdk(row, path)
        if node is None and not sdk:
            return  # assignment() reported it
        text = self.tree.read(path)
        code = blank(text)
        for line, header, quoted in includes(text, code):
            if sdk and header:
                if not self.table.group_of(header) and not _STANDARD.fullmatch(header):
                    self.found(path, line, 'include', f'{header} is no SDK header, and this file stands in for one')
            elif header is None:
                self.found(path, line, 'include', "can't tell which header a macro names")
            else:
                self.include(path, row, node, line, header, quoted)
        for ban in self.table.banned:
            self.ban(ban, path, code)

    def include(self, path, row, node, line, header, quoted):
        supplied = self.table.supplied.get(header)
        if supplied:
            owner = supplied['owner']
            if owner in self.table.platforms():
                if (node.platform or owner) != owner:
                    self.found(path, line, 'platform', f'{node.name} includes {header} of {owner}, another platform')
                elif node.layer < PLATFORM_LAYER:
                    self.found(path, line, 'platform header', f'{node.name} (layer {node.layer}) includes {header} '
                                                              f'of {owner}; only platforms and targets do ({DOC})')
            else:
                self.depends(node, self.table.nodes[owner], path, line, header, f'includes {header}')
            return
        if quoted:
            beside = posixpath.normpath(posixpath.join(posixpath.dirname(path), header))
            if beside in self.tree.known and not beside.endswith(SOURCES):
                self.found(path, line, 'include', f'{header} has an unknown extension, so nothing checks it; add it to '
                                                  'tools/layers.py')
                return
            if beside in self.tree.known:
                self.depends_on_file(node, beside, path, line, header)
                return
        offers = self.tree.offers.get(header, {})
        if row.folder in offers:
            for target in offers[row.folder]:
                self.depends_on_file(node, target, path, line, header)
            return
        group = self.table.group_of(header)
        if group:
            self.outside(node, path, line, header, group)
            return
        if not offers and not quoted and _STANDARD.fullmatch(header):
            return  # the C++ standard library
        if not offers:
            self.found(path, line, 'include', f'{header} is no header of the table; an SDK or generated one goes '
                                              f'under outside_headers in {TABLE}')
            return
        nodes = {}
        for paths in offers.values():
            for target in paths:
                nodes.setdefault(self.name_for(target), target)
        if len(nodes) > 1:
            self.found(path, line, 'include', f'{header} is in {" and ".join(sorted(nodes))}; rename one, or name it '
                                              f'under supplied_headers in {TABLE}')
            return
        self.depends_on_file(node, next(iter(nodes.values())), path, line, header)

    def name_for(self, path):
        node = self.node_of(path)
        return node.name if node else self.table.row_of(path).folder

    def depends_on_file(self, node, target_path, path, line, header):
        target = self.node_of(target_path)
        if target:
            self.depends(node, target, path, line, header, f'includes {header}')
            return
        row = self.table.row_of(target_path)
        if row is None:
            self.found(path, line, 'include', f'{header} is {target_path}, which is in no folder of {TABLE}')
        elif self.is_sdk(row, target_path):
            pass
        else:
            self.crosses(self.table.row_of(path), row, path, line, header)

    def crosses(self, source_row, target_row, path, line, what):
        """A folder that is no component still belongs to its platform."""
        if source_row and target_row.platform and source_row.platform not in (None, target_row.platform):
            self.found(path, line, 'platform', f'{what} belongs to {target_row.platform}, another platform')

    def outside(self, node, path, line, header, group):
        """Rule 6: shared code stays free of platforms."""
        allowed = self.table.outside[group].get('allowed_in')
        if allowed is None or node.kind in ('target', 'adapter', 'backend') or node.platform:
            return
        if any(fnmatchcase(path, pattern) for pattern in allowed):
            return
        self.found(path, line, 'platform header', f'{node.name} (layer {node.layer}) includes {header} of {group}; '
                                                  f'shared code goes through core_os or a seam ({DOC})')

    def depends(self, source, target, file, line, header, text):
        """One dependency: rules 1, 3 and 5."""
        if source is None or source.name == target.name:
            return
        self.dependencies.append(Dependency(source, target, file, line, header, text))
        apart = separated(source, target)
        if apart:
            rule = 'platform' if source.platform and target.platform else 'separate'
            self.found(file, line, rule, f'{source.name} {text}: {apart}, which never depend on each other ({DOC})')
        elif target.platform and source.layer > PLATFORM_LAYER and source.kind == 'component':
            self.found(file, line, 'platform header', f'{source.name} {text} ({target.name}); shared code goes through '
                                                      f'an adapter ({DOC})')
        elif source.kind == 'backend' and target.kind == 'component' and not target.platform and \
                self.table.nodes[source.component].layer < target.layer:
            own = self.table.nodes[source.component].layer
            self.found(file, line, 'direction', f'{source.name} is the backend of {source.component} (layer {own}) and '
                                                f'{text} ({target.name}, layer {target.layer}); a backend uses no '
                                                f'component above its own ({DOC})')
        elif source.layer < target.layer:
            self.found(file, line, 'direction', f'{source.name} (layer {source.layer}) {text} ({target.name}, layer '
                                                f'{target.layer}); a component uses lower layers only ({DOC})')
        elif source.layer == target.layer:
            self.same_layer(source, target, file, line, header, text)

    def same_layer(self, source, target, file, line, header, text):
        entry = self.table.exception(source, target)
        if entry is None:
            self.found(file, line, 'same layer', f'{source.name} {text} ({target.name}), both in layer '
                                                 f'{source.layer}, without an exception in {TABLE} ({DOC})')
            return
        if header is not None and header not in (entry.get('headers') or []):
            self.found(file, line, 'same layer', f'{source.name} {text}, which the exception {source.name} -> '
                                                 f'{target.name} in {TABLE} does not list')
        self.used[source.name, target.name].add(header)

    def exceptions(self):
        """Rule 3: an entry that nothing uses goes."""
        for entry in self.table.exceptions:
            pair = (entry.get('from'), entry.get('to'))
            if any(name not in self.table.nodes for name in pair):
                continue
            headers, used = entry.get('headers') or [], self.used.get(pair, set())
            text = f'the exception {pair[0]} -> {pair[1]}'
            if not headers:
                if not (entry.get('build_only') and None in used):
                    self.found(TABLE, entry['__line__'], 'exception', f'{text} lists no header')
                continue
            for header in headers:
                if header not in used:
                    self.found(TABLE, entry['__line__'], 'exception', f'{text} lists {header}, which no include uses')

    # Rule 9: CMake counts too.

    def cmake(self):
        table = self.table
        functions = dict(_items(table.cmake.get('functions')))
        files = {}
        for path in self.tree.files:
            if not (path.endswith('/CMakeLists.txt') or path.endswith('.cmake')):
                continue
            if self.has_layers(path):
                try:
                    files[path] = cmake_commands(self.tree.read(path))
                except ValueError:
                    files[path] = []  # run() reports it
            elif table.row_of(path) is None:
                self.found(path, 1, 'cmake', f'no folder of {TABLE} holds it; list it under cmake.read')
        for path, commands in files.items():
            self.define(path, commands, functions)
        for name, component in functions.items():
            if name not in self.functions:
                self.found(TABLE, table.cmake['functions']['__line__'], 'cmake', f'no CMake file defines {name}()')
            if component not in table.nodes:
                self.found(TABLE, table.cmake['functions']['__line__'], 'cmake',
                           f'{name}() builds {component}, which has no row')
        # The firmware targets first: they set variables for the components they add.
        for path in sorted(files, key=lambda path: getattr(self.place_of(path), 'kind', None) != 'target'):
            CMakeFile(self, path).run()
        self.one_platform()

    def has_layers(self, path):
        row = self.table.row_of(path)
        listed = {path, row.folder if row else None} & set(self.table.cmake.get('read') or [])
        self.used_names['read'] |= listed
        return bool(listed) or (row is not None and (row.node is not None or bool(row.parts)))

    def place_of(self, path):
        row = self.table.row_of(path)
        return row.node if row else None

    def define(self, path, commands, functions):
        """The targets and the functions of one CMake file, and the ESP-IDF component it registers."""
        place, local, function = self.place_of(path), self.defined.setdefault(path, {}), None
        for command in commands:
            if command.name in ('function', 'macro') and command.words:
                function = command.words[0].lower()
                self.functions[function] = functions.get(function)
            elif command.name in ('endfunction', 'endmacro'):
                function = None
            elif command.name == 'idf_component_register' and place:
                folder = posixpath.dirname(path)
                if folder in self.table.rows:
                    self.idf_components.setdefault(posixpath.basename(folder), place)
            elif command.name in ('add_library', 'add_executable') and command.words:
                name = command.words[0]
                if 'ALIAS' in command.words:
                    node = local.get(command.words[-1]) or self.targets.get(command.words[-1])
                else:
                    node = self.target_place(path, name) or self.table.nodes.get(self.functions.get(function)) or place
                local[name] = node
                if node is None or '$' in name:
                    continue  # only this file can name it, with the same variable
                # A target that a component defines wins over a stand-in that a firmware target defines.
                known = self.targets.get(name)
                if known is None or known.layer > node.layer:
                    self.targets[name] = node

    def unused(self):
        """An entry that nothing needs goes: it would hide the day when something does."""
        table, line = self.table, self.table.cmake.get('__line__', 1)
        for group, entry in table.outside.items():
            for pattern in entry['headers']:
                if (group, pattern) not in table.matched:
                    self.found(TABLE, entry['__line__'], 'unused', f'no include needs {pattern} of {group}')
        listed = {**self.lists, 'read': table.cmake.get('read') or [], 'variables': self.variables,
                  'targets': [(folder, name) for folder, names in _items(table.cmake.get('targets'))
                              for name, _ in _items(names)]}
        for key, names in listed.items():
            for name in names:
                if name not in self.used_names[key]:
                    self.found(TABLE, line, 'unused', f'no CMake file needs {name} under cmake.{key}')

    def one_platform(self):
        """Rule 5: a target, or an adapter, uses one platform."""
        first = {}
        for one in self.dependencies:
            if one.source.kind in ('target', 'adapter') and one.target.platform:
                known = first.setdefault(one.source.name, one)
                if known.target.platform != one.target.platform:
                    self.found(one.file, one.line, 'platform',
                               f'{one.source.name} {one.text} ({one.target.platform}) and also uses '
                               f'{known.target.platform} ({known.file}:{known.line}); a target has one platform')

    # Rule 4: no cycles, with each backend merged into its component.

    def cycles(self):
        edges = defaultdict(dict)
        for one in self.dependencies:
            source, target = one.source.component, one.target.component
            if source != target:
                edges[source].setdefault(target, one)
        for group in _strongly_connected(edges):
            path = _cycle(edges, group)
            steps = [edges[a][b] for a, b in zip(path, path[1:], strict=False)]
            where = '; '.join(f'{one.file}:{one.line} {one.text}' for one in steps)
            self.found(steps[0].file, steps[0].line, 'cycle', f'{" -> ".join(path)} ({where})')

    # The banned calls.

    def ban(self, ban, path, code):
        if not any(path.startswith(f'{folder}/') for folder in ban['where']):
            return
        matches = list(re.finditer(ban['pattern'], code))
        if not matches:
            return
        if path in (ban.get('allowed') or {}):
            ban.setdefault('__used__', set()).add(path)
            return
        for match in matches:
            self.found(path, line_at(code, match.start()), 'banned call',
                       f'{match.group(0).strip(" (")}: {ban["instead"]} ({ban["document"]})')

    def stale_bans(self):
        for ban in self.table.banned:
            for path, reason in _items(ban.get('allowed')):
                if path not in ban.get('__used__', ()):
                    self.found(TABLE, ban['__line__'], 'banned call', f'{path} no longer needs its place under allowed')
                if not str(reason or '').strip():
                    self.found(TABLE, ban['__line__'], 'banned call', f'{path} is allowed without a reason')



def _strongly_connected(edges):
    """The groups of nodes on a common cycle (Tarjan, without recursion)."""
    index, low, stack, on_stack, groups = {}, {}, [], set(), []
    for start in sorted(edges):
        if start in index:
            continue
        work = [(start, iter(sorted(edges.get(start, ()))))]
        index[start] = low[start] = len(index)
        stack.append(start)
        on_stack.add(start)
        while work:
            node, targets = work[-1]
            for target in targets:
                if target not in index:
                    index[target] = low[target] = len(index)
                    stack.append(target)
                    on_stack.add(target)
                    work.append((target, iter(sorted(edges.get(target, ())))))
                    break
                if target in on_stack:
                    low[node] = min(low[node], index[target])
            else:
                work.pop()
                if work:
                    low[work[-1][0]] = min(low[work[-1][0]], low[node])
                if low[node] == index[node]:
                    group = set(stack[stack.index(node):])
                    del stack[stack.index(node):]
                    on_stack -= group
                    if len(group) > 1:
                        groups.append(group)
    return groups


def _cycle(edges, group):
    """One shortest cycle inside a group, as a closed list of names."""
    start = min(group)
    paths = [[start]]
    seen = set()
    while paths:
        path = paths.pop(0)
        for target in sorted(edges.get(path[-1], ())):
            if target == start:
                return [*path, start]
            if target in group and target not in seen:
                seen.add(target)
                paths.append([*path, target])
    raise AssertionError(f'no cycle in {group}')


def check(root=ROOT):
    """Every finding in a repository, and the checker that has its dependencies."""
    checker = Checker(root, Table(root / TABLE))
    return checker.run(), checker


def pairs(checker):
    """The same-layer dependencies, to write or review the exceptions."""
    found = defaultdict(set)
    for one in checker.dependencies:
        if one.source.layer == one.target.layer:
            found[one.source.layer, one.source.name, one.target.name].add(one.header or '(CMake)')
    return [f'{layer}  {source} -> {target}: {", ".join(sorted(headers))}'
            for (layer, source, target), headers in sorted(found.items())]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--pairs', action='store_true', help='list the same-layer dependencies with their headers')
    args = parser.parse_args(argv)
    try:
        findings, checker = check()
    except TableError as error:
        print(error)
        return 1
    if args.pairs:
        print('\n'.join(pairs(checker)))
        return 0
    for finding in findings:
        print(finding)
    print(f'layers: {len(findings)} finding(s)' if findings else
          f'layers: {len(checker.table.rows)} folders, {len(checker.dependencies)} dependencies, no finding')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
