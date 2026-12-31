"""The areas of the code and the cases about each: the reader of areas.toml (hw_tests/D-79). No pytest, no board."""
from __future__ import annotations

from dataclasses import dataclass, fields
import datetime
import functools
from pathlib import Path
import re
import tomllib

from validation import checks, pathspecs

from .uses import is_test_file

TABLE = Path(__file__).with_name('areas.toml')
# The CI checks that build what a main runs. tools/tests/hil keeps the boards equal to bench.boards.
BUILDS = {'esp32s3': ('fw-s3', 'fw-s3-hil-app'), 'h723': ('fw-h723',)}
AUX_BUILDS = ('aux-s3', 'aux-f411')
# Areas whose files a firmware build may read, but no image holds.
NOT_IN_AN_IMAGE = ('Not in an image', 'Shared host and harness')
# In the inputs of every check, so they say nothing about a board.
EVERY_CHECK = ('tools/setup_linux.sh', *checks.VALIDATE_INPUTS)


@dataclass(frozen=True)
class Free:
    """The user's yes to change the portable code of an area without a bench run (simulation/D-24)."""
    since: datetime.date
    pr: int  # the PR that records the yes
    proofs: tuple[str, ...]  # the files of tools/faults/catalog whose entries stand in for the bench


@dataclass(frozen=True)
class Area:
    """Paths and the checklist IDs of the cases about them. An area without cases gives a reason."""
    name: str
    about: str
    cases: tuple[str, ...] = ()
    reason: str = ''
    portable: tuple[str, ...] = ()  # code that also runs in the native tests and in vdev
    platform: tuple[str, ...] = ()  # code of one platform, target or board
    boards: tuple[str, ...] = ()  # the only mains it concerns, where the CI map is coarser
    by_hand: tuple[str, ...] = ()  # checks of other_checks.toml, by their `path`
    every_main: bool = False  # it concerns every main, whatever a firmware build reads
    safety: bool = False  # it holds boot, update or safety code, so it is never free
    free: Free | None = None  # without it, every change needs the cases

    @property
    def paths(self):
        return (*self.portable, *self.platform)

    def concerns(self, kind):
        return not self.boards or kind in self.boards


@dataclass(frozen=True)
class Table:
    areas: tuple[Area, ...]
    startup: dict[str, str]  # the ID of each main's startup case
    ignored: tuple[str, ...]  # paths that never need a hardware test
    generic: tuple[str, ...]  # paths whose cases of the normal image also run on generic

    def find(self, path):
        """The first area that holds the path, or None."""
        return next((area for area in self.areas if matches(path, area.paths)), None)


def _match_pattern(path, pattern):
    if pattern.endswith('/'):
        return path.startswith(pattern)
    if pattern.startswith('*.'):
        return path.endswith(pattern[1:])
    if '*' in pattern:
        return re.fullmatch('[^/]*'.join(map(re.escape, pattern.split('*'))), path) is not None
    return path == pattern


def matches(path, patterns):
    return any(_match_pattern(path, pattern) for pattern in patterns)


def _strings(where, value):
    if not isinstance(value, list) or not all(isinstance(item, str) and item for item in value):
        raise ValueError(f'{where} must be a list of strings')
    if len(set(value)) != len(value):
        raise ValueError(f'{where} names something twice')
    return tuple(value)


def _free(name, value):
    if not isinstance(value, dict) or set(value) != {'since', 'pr', 'proofs'}:
        raise ValueError(f'{name}: `free` holds since, pr and proofs')
    proofs = _strings(f'{name}: proofs', value['proofs'])
    if type(value['since']) is not datetime.date or type(value['pr']) is not int or value['pr'] < 1 or not proofs:
        raise ValueError(f'{name}: `free` needs a date, the number of a PR and at least one proof')
    return Free(value['since'], value['pr'], proofs)


def _area(row):
    name = row.get('name')
    if not isinstance(name, str) or not name:
        raise ValueError('an area has no name')
    kinds = {field.name: field.type for field in fields(Area)}
    unknown = set(row) - set(kinds)
    if unknown:
        raise ValueError(f'{name}: unknown key {", ".join(sorted(unknown))}')
    values = {key: _strings(f'{name}: {key}', value) if kinds[key].startswith('tuple') else value
              for key, value in row.items()}
    if 'free' in values:
        values['free'] = _free(name, values['free'])
    area = Area(**{'about': '', **values})
    if not all(isinstance(text, str) for text in (area.about, area.reason)) or not area.about:
        raise ValueError(f'{name}: `about` says what the area is, and `reason` is a text')
    for key in ('every_main', 'safety'):
        if not isinstance(getattr(area, key), bool):
            raise ValueError(f'{name}: `{key}` is true or false')
    if bool(area.cases) == bool(area.reason):
        raise ValueError(f'{name}: name its cases, or give the reason why it has none')
    if not area.paths:
        raise ValueError(f'{name}: it holds no path')
    if area.free and (area.safety or not area.portable):
        raise ValueError(f'{name}: it can\'t be free, since it holds {"safety" if area.safety else "no portable"} code')
    if set(area.boards) - set(BUILDS):
        raise ValueError(f'{name}: `boards` are {", ".join(BUILDS)}')
    return area


def parse(text):
    data = tomllib.loads(text)
    unknown = set(data) - {'area', 'startup', 'ignored', 'generic'}
    if unknown:
        raise ValueError(f'unknown key {", ".join(sorted(unknown))}')
    areas = tuple(_area(row) for row in data.get('area', []))
    names = [area.name for area in areas]
    double = sorted({name for name in names if names.count(name) > 1})
    if double:
        raise ValueError(f'two areas have the name {", ".join(double)}')
    startup = data.get('startup', {})
    if set(startup) != set(BUILDS) or not all(isinstance(name, str) for name in startup.values()):
        raise ValueError(f'[startup] names one case for each of {", ".join(BUILDS)}')
    return Table(areas, startup, *(_strings(key, data.get(key, [])) for key in ('ignored', 'generic')))


@functools.cache
def load(path=TABLE):
    try:
        return parse(Path(path).read_text(encoding='utf-8'))
    except ValueError as exc:
        raise ValueError(f'{path}: {exc}') from exc


@functools.cache
def _inputs():
    """{main, or 'aux': the inputs of each check that builds for it}, without the documents."""
    found = {check.name: checks.check_pathspec(check) for check in checks.CHECKS}
    return {kind: [found[name] for name in names] for kind, names in (*BUILDS.items(), ('aux', AUX_BUILDS))}


def _builds_that_read(path):
    if pathspecs.matches(path, EVERY_CHECK):
        return frozenset()
    return frozenset(kind for kind, builds in _inputs().items()
                     if any(pathspecs.matches(path, specs) for specs in builds))


def mains_that_build(path):
    """The mains whose firmware builds read a path, by the CI path map."""
    return _builds_that_read(path) - {'aux'}


def in_an_image(path):
    """Whether a change of a path may change the firmware of a main or an aux board."""
    table = load()
    area = table.find(path)
    return (bool(_builds_that_read(path)) and not is_test_file(path) and not matches(path, table.ignored)
            and '/notices/' not in path and (area is None or area.name not in NOT_IN_AN_IMAGE))
