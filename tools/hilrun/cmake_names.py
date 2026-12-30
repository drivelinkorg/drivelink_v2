"""The names in a CMakeLists.txt that stand for code: sources, libraries, components and folders (simulation/D-91).

It reads the text only. What it can't work out isn't a name, so it stays among the other words of the file.
"""
from __future__ import annotations

from collections import Counter
from dataclasses import dataclass
import posixpath
import re

_TOKEN = re.compile(r'''
    (?P<comment> \#\[(?P<c>=*)\[ .*? \](?P=c)\] | \#[^\n]* )
  | \[(?P<b>=*)\[ (?P<bracket>.*?) \](?P=b)\]
  | " (?P<quoted>(?:\\.|[^"\\])*) "
  | (?P<paren>[()])
  | (?P<word>(?:\\.|[^\s()"\#\\])+)
  | (?P<other>\S)
''', re.S | re.X)
_VARIABLE = re.compile(r'\$\{([^${}]+)\}')
_WHOLE_VARIABLE = re.compile(r'\$\{[^${}]+\}')
_COMPONENT_SECTIONS = {
    'SRCS', 'SRC_DIRS', 'EXCLUDE_SRCS', 'INCLUDE_DIRS', 'PRIV_INCLUDE_DIRS', 'LDFRAGMENTS', 'REQUIRES', 'PRIV_REQUIRES',
    'REQUIRED_IDF_TARGETS', 'EMBED_FILES', 'EMBED_TXTFILES', 'KCONFIG', 'KCONFIG_PROJBUILD', 'WHOLE_ARCHIVE'}
SOURCE, LIBRARY, COMPONENT, FOLDER = 'source', 'library', 'component', 'folder'
ROOT = '//'  # begins a path from the root of the repository


@dataclass(frozen=True)
class Word:
    text: str
    quoted: bool = False


@dataclass(frozen=True)
class Command:
    name: str
    words: tuple[Word, ...]


def commands(text):
    """The commands of a file without its comments. Text that isn't a list of commands raises ValueError."""
    found, name, words, depth = [], None, [], 0
    for token in _TOKEN.finditer(text):
        kind, value = token.lastgroup, token[0]
        if token['comment'] is not None:
            continue
        if token['other'] is not None:
            raise ValueError(f'unexpected {value}')
        if depth == 0:
            if name is None and token['word'] is not None:
                name = value.lower()
            elif name is not None and value == '(' and kind == 'paren':
                depth = 1
            else:
                raise ValueError(f'unexpected {value}')
            continue
        if kind == 'paren':
            depth += 1 if value == '(' else -1
            if depth == 0:
                found.append(Command(name, tuple(words)))
                name, words = None, []
                continue
        if token['quoted'] is not None:
            words.append(Word(token['quoted'], True))
        elif token['bracket'] is not None:
            words.append(Word(token['bracket'], True))
        else:
            words.append(Word(value))
    if name is not None:
        raise ValueError(f'{name} has no end')
    return found


class BuildFile:
    """One CMakeLists.txt: its commands, and the words in them that may be names of code."""

    def __init__(self, path, text):
        self.folder = posixpath.dirname(path)
        self.commands = commands(text)
        self.variables = self._variables()
        self.source_lists = self._source_lists()
        self.loaders = self._loaders()

    def _variables(self):
        """The variables that one command sets to one text, and that no other command names."""
        here = ROOT + self.folder
        found = {'CMAKE_CURRENT_LIST_DIR': here, 'CMAKE_CURRENT_SOURCE_DIR': here}
        named = Counter(word.text for command in self.commands for word in command.words)
        for command in self.commands:
            texts = [word.text for word in command.words]
            if not texts or named[texts[0]] != 1 or texts[0] in found:
                continue
            if command.name == 'set' and len(texts) == 2:
                found[texts[0]] = texts[1]
            elif command.name == 'get_filename_component' and len(texts) == 3 and texts[2] == 'ABSOLUTE':
                found[texts[0]] = texts[1] if texts[1].startswith('${') else f'{here}/{texts[1]}'
        return found

    def _source_lists(self):
        """The variables that are used as a list of sources and as nothing else."""
        as_source, all_uses = Counter(), Counter()
        for command in self.commands:
            for index, word in enumerate(command.words):
                all_uses.update(_VARIABLE.findall(word.text))
                if _WHOLE_VARIABLE.fullmatch(word.text) and _kind(command, index) == SOURCE:
                    as_source[word.text[2:-1]] += 1
        return {name for name, count in as_source.items() if count == all_uses[name]}

    def kind(self, command, index):
        """What the word at `index` names if it is a name, or None."""
        word = command.words[index].text
        if _WHOLE_VARIABLE.fullmatch(word):
            return None  # the names are where the variable is set
        if command.name == 'set':
            return SOURCE if index and command.words[0].text in self.source_lists else None
        return _kind(command, index)

    def path(self, text):
        """The path from the root of the repository that a word stands for, or None."""
        for _ in range(10):
            names = _VARIABLE.findall(text)
            if not names:
                break
            if any(name not in self.variables for name in names):
                return None
            text = _VARIABLE.sub(lambda match: self.variables[match[1]], text)
        if not text or any(char in text for char in '$;\\<>*'):
            return None
        whole = text[len(ROOT):] if text.startswith(ROOT) else f'{self.folder}/{text}'
        if '//' in whole:  # an absolute path, or one that begins in the middle
            return None
        whole = posixpath.normpath(whole)
        return None if whole.startswith('..') else whole

    def sources(self):
        """The path of each source that the file lists, None for one that can't be worked out."""
        found = []
        for command in self.commands:
            found += [None] * sum(word.text == 'SRC_DIRS' for word in command.words)
            for index, word in enumerate(command.words):
                if _WHOLE_VARIABLE.fullmatch(word.text):
                    if _kind(command, index) == SOURCE and not self._is_read(word.text[2:-1]):
                        found.append(None)
                elif self.kind(command, index) == SOURCE and any(char in word.text for char in '.$'):
                    found.append(self.path(word.text))
        return found

    def _is_read(self, name):
        """Whether `sources` sees all of a list: only `set` fills it, and it holds nothing but sources."""
        naming = [command for command in self.commands if any(word.text == name for word in command.words)]
        return name in self.source_lists and bool(naming) and all(
            command.name == 'set' and command.words[0].text == name for command in naming)

    def _in_a_loader(self, command):
        """Whether a command belongs to a target with bootloader code, or fills a list of its sources."""
        return bool(command.words) and command.words[0].text in self.loaders

    def _loaders(self):
        """The targets that have a source in a folder `bootloader`, and the variables that their commands use."""
        targets = {command.words[0].text for command in self.commands for index in range(1, len(command.words))
                   if _kind(command, index) == SOURCE and '/bootloader/' in f'/{self.path(command.words[index].text)}'}
        used = {name for command in self.commands if command.words and command.words[0].text in targets
                for word in command.words for name in _VARIABLE.findall(word.text)}
        return targets | used

    def libraries(self):
        """{library: the library that it is another name for, or None}, of those that the file adds."""
        found = {}
        for command in self.commands:
            texts = [word.text for word in command.words]
            if command.name == 'add_library' and texts:
                found[texts[0]] = texts[2] if len(texts) == 3 and texts[1] == 'ALIAS' else None
        return found

    def parts(self, identify):
        """The file as a row of (name, None) and (None, other text). `identify(kind, text)` gives a name, or None."""
        found = []
        for command in self.commands:
            fixed = self._in_a_loader(command)
            folder = None if fixed else self._plain_folder(command, identify)
            if folder is not None:
                found.append((folder, None))
                continue
            found.append((None, ('(', command.name)))
            for index, word in enumerate(command.words):
                kind = None if fixed else self.kind(command, index)
                name = None if kind is None else identify(kind, word.text)
                found.append((name, None if name else word))
            found.append((None, ')'))
        return found

    def _plain_folder(self, command, identify):
        """The name of a folder with at most its build folder: an option such as EXCLUDE_FROM_ALL makes it other text."""
        words = [word.text for word in command.words]
        if (command.name == 'add_subdirectory' and len(words) in (1, 2)
                and all(word.startswith('${CMAKE_CURRENT_BINARY_DIR}/') for word in words[1:])):
            return identify(FOLDER, words[0])
        return None


def only_names_differ(before, after):
    """Whether two rows of `parts` differ only in names that were added or removed. A name that moved is neither."""
    (fixed, slots), (new_fixed, new_slots) = _slots(before), _slots(after)
    if fixed != new_fixed:
        return False
    removed, added = set(), set()
    for old, new in zip(slots, new_slots, strict=True):
        gone, come = Counter(old) - Counter(new), Counter(new) - Counter(old)
        if [name for name in old if name not in gone] != [name for name in new if name not in come]:
            return False
        removed |= set(gone)
        added |= set(come)
    return not removed & added


def _slots(parts):
    """The other text of a row, and the names between two pieces of it."""
    fixed, slots = [], [[]]
    for name, text in parts:
        if name is None:
            fixed.append(text)
            slots.append([])
        else:
            slots[-1].append(name)
    return fixed, slots


def _kind(command, index):
    """The kind of name that a command takes at this place."""
    if command.name in ('add_library', 'add_executable', 'target_sources'):
        return SOURCE if index else None
    if command.name == 'target_link_libraries':
        return LIBRARY if index else None
    if command.name == 'idf_component_register':
        section = next((word.text for word in reversed(command.words[:index + 1]) if word.text in _COMPONENT_SECTIONS), None)
        return {'SRCS': SOURCE, 'REQUIRES': COMPONENT, 'PRIV_REQUIRES': COMPONENT}.get(section)
    return None
