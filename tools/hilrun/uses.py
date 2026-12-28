"""Which hardware cases use a test file, from the source and without an import (hw_tests/D-79).

A case uses the files that its function, its fixtures and what they name in the case file import or name
as a script, and what those files use in turn. Within a case file it goes by function, elsewhere by file.
The walk stops at the shared harness, which every case runs on: a bench module there counts for the cases
that name it, but what it imports doesn't. Where the source doesn't say what is used, it counts as everything.
"""
from __future__ import annotations

import ast
from dataclasses import dataclass, field
import functools
from pathlib import Path, PurePosixPath
import re

from validation import config

HIL, BENCH, SMOKES, RAW = 'host/test/hil', 'host/test/bench', 'host/test', 'firmware/test/uart_comm'
FOLDERS = (HIL, BENCH, SMOKES, RAW)  # the files directly in them, so not the harness tests in `tests/`
PACKAGES = {'hil': HIL, 'bench': BENCH}
# The shared harness: these files and the bench modules that they import.
SHARED = (f'{HIL}/conftest.py', f'{HIL}/_helpers.py', f'{BENCH}/__init__.py', 'tools/hil.py')
ANY = '*'  # in place of a path: the source doesn't say which file
LOADERS = {  # calls that load a file: the place and the name of the argument that says which
    'import_module': (0, 'name'), '__import__': (0, 'name'), 'run_module': (0, 'mod_name'), 'run_path': (0, 'path_name'),
    'spec_from_file_location': (1, 'location'),
}
SCRIPT = re.compile(r'(?:[^\s]*[/\\])?([\w.-]+\.py)')


def is_test_file(path):
    """Whether a path is a Python file that the walk covers, also one that is gone."""
    return path.endswith('.py') and str(PurePosixPath(path).parent) in FOLDERS


@dataclass
class Refs:
    """What a piece of source names: files, and names that the same file may define."""
    files: set[str] = field(default_factory=set)
    names: set[str] = field(default_factory=set)

    def add(self, other):
        self.files |= other.files
        self.names |= other.names


def _modules(package, module, names):
    """The files that `from module import names` may mean. A file that doesn't exist does no harm here,
    and one that a change deleted is found this way."""
    if package is not None:  # relative
        stem = '/'.join([package, *module.split('.')]) if module else package
        if not module:
            return {f'{stem}/__init__.py', *(f'{stem}/{name}.py' for name in names)}
        return {f'{stem}.py'}
    head, *rest = module.split('.')
    if head in PACKAGES:
        if rest:
            return {f'{PACKAGES[head]}/{rest[0]}.py'}
        return {f'{PACKAGES[head]}/__init__.py', *(f'{PACKAGES[head]}/{name}.py' for name in names)}
    return {f'{folder}/{head}.py' for folder in (SMOKES, RAW)}


def _imported(node, folder):
    """{bound name: files} of an import statement."""
    if isinstance(node, ast.Import):
        # `import bench` alone doesn't say which of its modules are used.
        return {alias.asname or alias.name.partition('.')[0]: {ANY} if alias.name in PACKAGES else _modules(None, alias.name, ())
                for alias in node.names}
    package = folder if node.level else None
    return {alias.asname or alias.name: _modules(package, node.module or '', [alias.name]) for alias in node.names}


def _named_scripts(text):
    """The files that a string means when all of it is the name of a script, or ANY for a part of such a name."""
    if not text.endswith('.py') or re.search(r'\s', text):
        return set()
    found = SCRIPT.fullmatch(text)
    return {f'{folder}/{found[1]}' for folder in FOLDERS} if found else {ANY}


def _joined_name(node):
    """Whether a script's name is put together from parts, as in f'{board}_smoke.py' and not in folder / 'smoke.py'."""
    if isinstance(node, ast.BinOp):
        last = node.right if isinstance(node.op, ast.Add) else None
    else:
        last = node.values[-1] if len(node.values) > 1 else None
    return (isinstance(last, ast.Constant) and isinstance(last.value, str) and last.value.endswith('.py')
            and not re.search(r'[\s/\\]', last.value))


def _constant(node):
    return node.value if isinstance(node, ast.Constant) and isinstance(node.value, str) else None


def _argument(call, place, name):
    given = [word.value for word in call.keywords if word.arg == name]
    return call.args[place] if len(call.args) > place else given[0] if given else None


def _module_named(text, package=None):
    """The files of a module that a string names, or ANY for a relative one without its package."""
    if text.startswith('.'):
        if text.startswith('..') or package not in PACKAGES:
            return {ANY}
        text = package + text
    return _modules(None, text, ())


def _loaded(call):
    """The files that a call loads or starts by name, where that shows, else ANY. Empty for other calls."""
    called = getattr(call.func, 'attr', getattr(call.func, 'id', ''))
    if called in LOADERS:
        target = _argument(call, *LOADERS[called])
        text = _constant(target)
        if text is not None:
            return _named_scripts(text) or _module_named(text, _constant(_argument(call, 1, 'package')))
        parts = {part for item in ast.walk(target) for part in _named_scripts(_constant(item) or '')} if target else set()
        return parts or {ANY}
    if any(word.arg == 'shell' and getattr(word.value, 'value', True) for word in call.keywords):
        command = _constant(_argument(call, 0, 'args'))
        if command is None:
            return {ANY}
        return {f'{folder}/{name}' for name in SCRIPT.findall(command) for folder in FOLDERS}
    return set()


def _started_modules(argv):
    """The files after each `-m` of a command line."""
    found = set()
    for option, module in zip(argv.elts, argv.elts[1:], strict=False):
        if _constant(option) == '-m':
            text = _constant(module)
            found |= {ANY} if text is None else _module_named(text)
    return found


def _docstrings(tree):
    owners = (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)
    return {id(node.body[0].value) for node in ast.walk(tree)
            if isinstance(node, owners) and node.body and isinstance(node.body[0], ast.Expr)}


def _refs(node, folder, skip=frozenset()):
    """What a node names, in all of its body."""
    found = Refs()
    for item in ast.walk(node):
        if isinstance(item, (ast.Import, ast.ImportFrom)):
            found.files.update(*_imported(item, folder).values())
        elif isinstance(item, ast.Name):
            found.names.add(item.id)
        elif isinstance(item, ast.arg):  # a fixture
            found.names.add(item.arg)
        elif isinstance(item, ast.Call):
            found.files |= _loaded(item)
        elif isinstance(item, (ast.List, ast.Tuple)):
            found.files |= _started_modules(item)
        elif isinstance(item, (ast.JoinedStr, ast.BinOp)) and _joined_name(item):
            found.files.add(ANY)
        elif isinstance(item, ast.Constant) and isinstance(item.value, str) and id(item) not in skip:
            found.files |= _named_scripts(item.value)
            found.names.add(item.value)  # getfixturevalue('rig'), usefixtures('rig')
    return found


def _bound(node):
    """The names that a statement at the top level defines, or None when it only does something."""
    if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
        return [node.name]
    if isinstance(node, (ast.Assign, ast.AnnAssign)):
        targets = node.targets if isinstance(node, ast.Assign) else [node.target]
        names = [item.id for target in targets for item in ast.walk(target) if isinstance(item, ast.Name)]
        plain = all(isinstance(target, (ast.Name, ast.Tuple, ast.List)) for target in targets)
        return names if plain and 'pytestmark' not in names else None
    return None


def _autouse(node):
    return any(isinstance(item, ast.keyword) and item.arg == 'autouse' for decorator in getattr(node, 'decorator_list', [])
               for item in ast.walk(decorator))


class CaseFile:
    """The source of one case file, by the names it defines."""

    def __init__(self, tree, folder):
        self.defined, self.always = {}, Refs()
        skip = _docstrings(tree)
        self._read(tree.body, folder, skip)
        named = set(self.always.names).union(*(refs.names for refs in self.defined.values()))
        for name, refs in self.defined.items():
            if refs.files and not refs.names and name not in named:
                self.always.add(refs)  # an import that nothing names may be there for what it does

    def _read(self, body, folder, skip):
        for node in body:
            if isinstance(node, (ast.Import, ast.ImportFrom)):
                for name, files in _imported(node, folder).items():
                    if name == '*':
                        self.always.files |= files
                    else:
                        self.defined.setdefault(name, Refs()).files.update(files)
                continue
            if isinstance(node, (ast.If, ast.Try, ast.With)):  # such as TYPE_CHECKING
                for part in ('body', 'orelse', 'finalbody'):
                    self._read(getattr(node, part, []), folder, skip)
                for handler in getattr(node, 'handlers', []):
                    self._read(handler.body, folder, skip)
                tests = [node.test] if isinstance(node, ast.If) else getattr(node, 'items', [])
                for test in tests:
                    self.always.add(_refs(test, folder, skip))
                continue
            refs, names = _refs(node, folder, skip), _bound(node)
            for name in names or ():
                self.defined.setdefault(name, Refs()).add(refs)
            if names is None or _autouse(node):
                self.always.add(refs)

    def files(self, case):
        """The files that a case uses directly. One that no function defines may use all that the file does."""
        wanted = list(self.always.names) + ([case] if case in self.defined else list(self.defined))
        files, seen = set(self.always.files), set()
        while wanted:
            name = wanted.pop()
            if name in seen or name not in self.defined:
                continue
            seen.add(name)
            files |= self.defined[name].files
            wanted += self.defined[name].names
        return files


class Uses:
    """The uses in one tree of the repository."""

    def __init__(self, root=config.ROOT):
        self.root = Path(root)
        self._named, self._case_files, self._cases = {}, {}, {}

    @functools.cached_property
    def files(self):
        """Every test file that is there."""
        return {f'{folder}/{path.name}' for folder in FOLDERS for path in (self.root / folder).glob('*.py')}

    @functools.cached_property
    def shared(self):
        """The shared harness."""
        named = set().union(*(self._direct(path) for path in SHARED))
        return frozenset({*SHARED, *(path for path in named & self.files if path.startswith(f'{BENCH}/'))})

    def _tree(self, path):
        return ast.parse((self.root / path).read_text(encoding='utf-8'), filename=path)

    def _direct(self, path):
        """What a file names, in all of its source."""
        if path not in self._named:
            files = set()
            if (self.root / path).is_file():
                tree = self._tree(path)
                files = _refs(tree, str(PurePosixPath(path).parent), _docstrings(tree)).files
            self._named[path] = files
        return self._named[path]

    def _follow(self, files):
        """These files, and what they use in turn."""
        found, wanted = set(), list(files)
        while wanted:
            path = wanted.pop()
            if path not in found:
                found.add(path)
                if path not in self.shared and is_test_file(path):
                    wanted += self._direct(path)
        return found

    def by_script(self, script):
        """What a program outside the runner uses, itself included."""
        return self._follow([script])

    def by_case(self, node):
        """What a collected case uses, by its node ID. Its own file is among them."""
        name, _, rest = node.partition('::')
        path, case = f'{HIL}/{name}', re.split(r'::|\[', rest)[0]
        if (path, case) not in self._cases:
            if path not in self._case_files:
                self._case_files[path] = CaseFile(self._tree(path), HIL)
            self._cases[path, case] = self._follow(self._case_files[path].files(case)) | {path}
        return self._cases[path, case]


def holds(used, path):
    """Whether `used` has the file. What every case runs on is no use by one of them."""
    return path not in SHARED and (path in used or ANY in used)
