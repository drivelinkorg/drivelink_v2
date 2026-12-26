#!/usr/bin/env python3
"""The flash, static RAM and largest stack frames of the firmware images, and their trend.

    python tools/size_trend.py measure                                # every image of the table
    python tools/size_trend.py measure fixture/build --json fixture.json
    python tools/size_trend.py issue FOLDER --run ID --commit SHA     # the text from FOLDER's JSON files
    python tools/size_trend.py issue FOLDER --run ID --commit SHA --post

`measure` reads finished builds: flash is the size of the image's .bin, RAM comes from the
ELF's sections in the memory regions of the link map, and the frames from the .su files that
drivelink_warnings() makes the compiler write. It needs no toolchain. An image it can't
measure is an error; the others are still measured.

`issue` makes the text of the open issue labelled size-trend from the issue as it is and the
JSON files of all jobs, and prints it with the comment a new mark gets (static_analysis/D-61,
static_analysis/D-62). Only `--post`, which the nightly workflow uses on main, writes them. The
history is in the issue, in a hidden block of JSON.

Standard library only. Exit 0 when all went well, 1 when an image wasn't measured or GitHub
refused, 2 for a folder that no image is built in.
"""
import argparse
import dataclasses
import datetime
import json
from pathlib import Path
import re
import struct
import sys

from github_rest import GitHub, GitHubError

ROOT = Path(__file__).resolve().parents[1]
LABEL = 'size-trend'
TITLE = 'Size and stack trend of the firmware'
FLASH, FRAME = 'flash', 'largest frame'   # besides these, a value has the name of its RAM region
FRAMES = 5
FRAME_LIMIT = 1024   # -Wstack-usage in cmake/DriveLinkWarnings.cmake


@dataclasses.dataclass(frozen=True)
class Image:
    key: str      # in the JSON files and the history: renaming one starts its history again
    name: str
    folder: str   # its build folder
    program: str  # the .elf, .map and .bin
    flash_limit: int = 0   # a limit the linker script asserts below the region's size


IMAGES = (
    Image('s3', 'ESP32-S3', 'firmware/targets/esp32s3/build', 'drivelink_v2'),
    Image('s3-r8-xip', 'ESP32-S3 R8 XiP', 'firmware/targets/esp32s3/build_r8-xip', 'drivelink_v2'),
    Image('s3-r2-xip', 'ESP32-S3 R2 XiP', 'firmware/targets/esp32s3/build_r2-xip', 'drivelink_v2'),
    Image('aux-s3-spi', 'S3 aux SPI', 'aux_controller/targets/esp32s3/build/spi', 'drivelink_aux_s3'),
    Image('aux-s3-i2c', 'S3 aux I2C', 'aux_controller/targets/esp32s3/build/i2c', 'drivelink_aux_s3'),
    Image('h723', 'H723', 'firmware/targets/stm32h723/build', 'drivelink_h723_app'),
    Image('h723-loader', 'H723 loader', 'firmware/targets/stm32h723/build', 'drivelink_h723_loader', 96 * 1024),
    Image('f411-spi', 'F411 aux SPI', 'aux_controller/targets/stm32f411/build', 'drivelink_f411_app'),
    Image('f411-spi-boot', 'F411 bootloader SPI', 'aux_controller/targets/stm32f411/build', 'drivelink_f411_boot_spi'),
    Image('f411-i2c', 'F411 aux I2C', 'aux_controller/targets/stm32f411/build/i2c', 'drivelink_f411_app'),
    Image('f411-i2c-boot', 'F411 bootloader I2C', 'aux_controller/targets/stm32f411/build/i2c', 'drivelink_f411_boot_i2c'),
    Image('fixture', 'RP2350 fixture', 'fixture/build', 'drivelink_fixture'),
)


class SizeError(Exception):
    """An image that can't be measured, or a call that makes no sense."""


# --- Measuring ---------------------------------------------------------------

SHT_SYMTAB, SHT_NOBITS, SHF_ALLOC, SHF_TLS, PT_LOAD, STT_FUNC = 2, 8, 2, 0x400, 1, 2
REGION = re.compile(r'^(\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)(?:\s+([a-z!]+))?\s*$', re.MULTILINE)
MEMBER = re.compile(r'([^\s()]+\.a)\(([^\s()]+)\.(?:obj|o)\)')
OBJECT = re.compile(r'([^\s()]+)\.(?:obj|o)(?=\s|$)', re.MULTILINE)
FRAME_LINE = re.compile(r'(.*?:\d+:\d+):(.+)\t(\d+)\t\S+')
APP_SLOT = b'\xaa\x50\x00'   # an entry of ESP-IDF's partition table: the magic number, then type 0


@dataclasses.dataclass(frozen=True)
class Region:
    origin: int
    length: int
    writable: bool

    def __contains__(self, address):
        return self.origin <= address < self.origin + self.length


@dataclasses.dataclass(frozen=True)
class Elf:
    sections: list   # (name, address, size) of those that take memory
    start: int       # the lowest load address
    functions: frozenset   # the symbols of the functions that are linked in


def read_elf(path):
    data = path.read_bytes()
    if data[:6] != b'\x7fELF\x01\x01':
        raise SizeError(f'{path.name} is not a 32-bit little-endian ELF file')
    try:
        program_headers, section_headers = struct.unpack_from('<II', data, 28)
        program_size, programs, section_size, sections, names = struct.unpack_from('<5H', data, 42)
        loads = [struct.unpack_from('<5I', data, program_headers + index * program_size) for index in range(programs)]
        table = [struct.unpack_from('<7I', data, section_headers + index * section_size) for index in range(sections)]

        def text(section, at):
            start = table[section][4] + at
            return data[start:data.index(b'\0', start)].decode()

        found, functions = [], set()
        for name, kind, flags, address, offset, size, link in table:
            if kind == SHT_SYMTAB:
                for symbol, _, _, info, _, section in struct.iter_unpack('<3I2BH', data[offset:offset + size]):
                    if info & 15 == STT_FUNC and section:   # 0: only named here
                        functions.add(text(link, symbol))
            # A thread-local section without contents is only a template.
            if flags & SHF_ALLOC and size and not (flags & SHF_TLS and kind == SHT_NOBITS):
                found.append((text(names, name), address, size))
        start = min(address for kind, _, _, address, stored in loads if kind == PT_LOAD and stored)
        return Elf(found, start, frozenset(functions))
    except (struct.error, IndexError, ValueError) as error:
        raise SizeError(f'{path.name} is damaged ({error})') from None


def read_regions(text):
    """{name: Region} of a link map's memory configuration."""
    text = text.partition('\nMemory Configuration\n')[2].partition('\nLinker script and memory map\n')[0]
    return {name: Region(int(origin, 16), int(length, 16), 'w' in (attributes or ''))
            for name, origin, length, attributes in REGION.findall(text) if name != '*default*'}


def app_slot(build):
    """The size of the smallest app slot in an ESP-IDF build's partition table."""
    data = (build / 'partition_table/partition-table.bin').read_bytes()
    slots = [int.from_bytes(data[at + 8:at + 12], 'little') for at in range(0, len(data), 32)
             if data[at:at + 3] == APP_SLOT]
    if not slots:
        raise SizeError('partition-table.bin has no app slot')
    return min(slots)


def ram_use(sections, regions):
    """{region: (used, limit)} of the static RAM."""
    if 'iram0_0_seg' not in regions:
        return {name: (sum(size for _, address, size in sections if address in region), region.length)
                for name, region in regions.items() if region.writable}
    # The ESP32-S3's instruction and data RAM are one memory at two addresses, and iram0_0_seg has
    # its whole length. The dummy sections only keep addresses free. PSRAM shares its addresses
    # with the constants in flash, so its sections go by name.
    sections = [section for section in sections if not section[0].endswith('dummy')]
    internal = [regions['iram0_0_seg'], regions['dram0_0_seg']]
    return {'internal RAM': (sum(size for _, address, size in sections if any(address in part for part in internal)),
                             internal[0].length),
            'PSRAM': (sum(size for name, _, size in sections if name.startswith('.ext_ram')),
                      regions['extern_ram_seg'].length)}


def frame_files(build, text):
    """(the .su files of the object files that a link map lists, the C++ objects of the build without one)."""
    text = text.replace('\\', '/')
    found, missing, folders = set(), set(), {}
    for path in set(OBJECT.findall(text)):
        file = build / f'{path}.su'
        if file.is_file():
            found.add(file)
        elif path.endswith('.cpp') and file.is_relative_to(build):
            missing.add(path)
    for name, member in set(MEMBER.findall(text)):
        archive = build / name
        if archive not in folders:
            target = archive.stem.removeprefix('lib')
            folders[archive] = files = {}
            for folder in (target, f'__idf_{target}'):   # as CMake and ESP-IDF name the target's folder
                for path in (archive.parent / 'CMakeFiles' / f'{folder}.dir').rglob('*.su'):
                    files.setdefault(path.name, []).append(path)
        files = folders[archive].get(f'{member}.su', ())
        found.update(files)
        if not files and member.endswith('.cpp') and archive.is_relative_to(build):
            missing.add(f'{name}({member})')
    return sorted(found), sorted(missing)


def name_parts(function):
    """['core', 'Core', 'boot'] of `core::Status core::Core::boot(core::BootPlan)`, None for a name it can't read.

    A lambda gives the function around it. Of a function with a dot in its symbol, such as a part that
    the compiler split off, GCC writes only what follows the dot: `0(int)`."""
    text = function.partition(' [with ')[0].partition('::<lambda')[0].replace('->', '').replace('{anonymous}', '_GLOBAL__N_1')
    text, operator, _ = text.partition('operator')
    outside, open_brackets = '', []
    for char in text:   # without template arguments, and with a mark for each pair of parentheses
        if char in '<(':
            open_brackets.append(char)
        elif char in '>)':
            if not open_brackets or open_brackets.pop() + char not in ('<>', '()'):
                return None
            outside += '\0' if char == ')' and not open_brackets else ''
        elif not open_brackets:
            outside += char
    if open_brackets:
        return None
    words = (outside if operator else outside.rpartition('\0')[0] or outside).split()
    parts = words[-1].split('::') if words else ['']
    if operator:
        parts[-1] = 'operator'
    return parts if all(re.fullmatch(r'~?[A-Za-z_]\w*', part) for part in parts) else None


def symbol_pattern(parts):
    """What the mangled name of a function contains (the Itanium C++ ABI)."""
    if parts[0] == 'std':   # shortened in several ways
        parts = parts[-2:] if parts[-1].startswith('~') or parts[-1] == parts[-2] else parts[-1:]
    pattern = ''
    for index, part in enumerate(parts):
        if part == 'operator':
            pattern += '[a-z][a-zA-Z]'
        elif part.startswith('~'):
            pattern += 'D[0-5]'
        elif index and part == parts[index - 1]:
            pattern += 'C[1-5I]'
        else:
            pattern += f'{len(part)}{re.escape(part)}(?:B5cxx11)?(?:I[^\n]*?E)??'
    return re.compile(rf'(?<!\d){pattern}')


def is_linked(parts, functions, mangled):
    """False when no function of the image can have this name."""
    return parts[-1] in functions or symbol_pattern(parts).search(mangled) is not None


def largest_frames(paths, functions):
    """[[bytes, function]] of the largest frames, the largest first.

    The linker drops the functions that nothing calls from the object files, so only those with a
    symbol in the image count. One whose name can't be read counts, and its place is shown too."""
    frames = {}   # by place and function: a header's function is in several files
    for path in paths:
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            found = FRAME_LINE.fullmatch(line)
            if not found:
                raise SizeError(f'{path.name} has a line that is no stack frame: {line[:80]!r}')
            key = Path(found[1]).name, found[2]
            frames[key] = max(int(found[3]), frames.get(key, 0))
    mangled = '\n'.join(sorted(name for name in functions if name.startswith('_Z')))
    linked = []
    for size, function, place in sorted((-size, function, place) for (place, function), size in frames.items()):
        parts = name_parts(function)
        if not parts:
            linked.append([-size, f'{place}: {function}'])
        elif is_linked(parts, functions, mangled):
            linked.append([-size, function])
        if len(linked) == FRAMES:
            break
    return linked


def measure(image, root=ROOT):
    """{'values': {name: [used, limit]}, 'frames': [[bytes, function]]} of one image."""
    build = root / image.folder
    try:
        elf = read_elf(build / f'{image.program}.elf')
        text = (build / f'{image.program}.map').read_text(encoding='utf-8', errors='replace')
        flash = (build / f'{image.program}.bin').stat().st_size
        regions = read_regions(text)
        if 'iram0_0_seg' in regions:
            limit = app_slot(build)
        else:
            limit = image.flash_limit or next(region.length for region in regions.values() if elf.start in region)
        files, missing = frame_files(build, text)
        frames = largest_frames(files, elf.functions)
        values = {FLASH: (flash, limit), **ram_use(elf.sections, regions)}
    except OSError as error:
        raise SizeError(f'{Path(error.filename or build).name}: {error.strerror}') from None
    except (KeyError, StopIteration) as error:
        raise SizeError(f'{image.program}.map lacks a memory region ({error or "the one of the flash"})') from None
    if not frames:
        raise SizeError(f'no .su file belongs to {image.program}.map')
    # ESP-IDF's own C++ is compiled without the flag, so there a missing file says nothing.
    if missing and 'iram0_0_seg' not in regions:
        raise SizeError(f'{len(missing)} C++ object files have no .su file, such as {missing[0]}')
    values[FRAME] = (frames[0][0], FRAME_LIMIT)
    return {'values': {name: list(value) for name, value in values.items()}, 'frames': frames}


def chosen_images(folders, root=ROOT):
    """The images built in these folders, or every image without any."""
    if not folders:
        return IMAGES
    wanted = [Path(folder).resolve() for folder in folders]
    built = {(root / image.folder).resolve() for image in IMAGES}
    for folder, path in zip(folders, wanted, strict=True):
        if path not in built:
            raise SizeError(f'{folder}: no image of the table is built here')
    return [image for image in IMAGES if (root / image.folder).resolve() in wanted]


def share(used, limit):
    return f'{100 * used / limit:.1f} %'


def measure_all(images, root=ROOT):
    """Measure and print the images; {'images': {key: measurement}, 'errors': {key: why not}}."""
    result = {'images': {}, 'errors': {}}
    for image in images:
        print(f'{image.name} ({image.folder})')
        try:
            result['images'][image.key] = sizes = measure(image, root)
        except SizeError as error:
            result['errors'][image.key] = str(error)
            print(f'  not measured: {error}')
            continue
        for name, (used, limit) in sizes['values'].items():
            print(f'  {name:<14}{used:>10,} of {limit:>10,}  {share(used, limit):>7}')
        for size, function in sizes['frames']:
            print(f'  {size:>6} {function}')
    return result


# --- The history -------------------------------------------------------------

BLOCK = re.compile(r'<!-- size-trend:state (\{.*?\}) -->')
KEEP_DAYS, MONTH_DAYS, YEAR_DAYS = 35, 30, 365
MAX_BODY = 65_536    # GitHub's limit, in characters
MAX_FUNCTION = 120
# The steps over which a value is marked (static_analysis/D-61): shares of the limit, and bytes of a frame.
STEP_LAST, STEP_MONTH, STEP_FRAME = 0.01, 0.03, 64
LAST_RUN, MONTH = 'last run', '30 days'
NEAR = 0.9
RESERVED = ('SHARED', 'SCRATCH_Y')   # regions that the linker script reserves whole, so always full


@dataclasses.dataclass
class Point:
    commit: str
    date: datetime.date
    values: dict   # {(image, value): bytes}


@dataclasses.dataclass
class State:
    """What the hidden block holds."""
    points: list = dataclasses.field(default_factory=list)   # the oldest first
    images: dict = dataclasses.field(default_factory=dict)   # {image: {'limits': {value: bytes}, 'frames': [...]}}
    marks: set = dataclasses.field(default_factory=set)      # the Row.marks() of the text
    run: int = 0       # the workflow run that wrote it
    broken: str = ''   # the date on which an unreadable block was replaced


def read_state(body, today):
    """The state in an issue's text. An unreadable one is an empty state that says so."""
    if body is None:
        return State()
    try:
        data = json.loads(BLOCK.search(body)[1])
        columns = [tuple(column) for column in data['columns']]
        points = [Point(str(commit), datetime.date.fromisoformat(date),
                        {column: int(value) for column, value in zip(columns, values, strict=True) if value is not None})
                  for commit, date, values in data['points']]
        images = {key: {'limits': {str(name): int(limit) for name, limit in entry['limits'].items()},
                        'frames': [[int(size), str(function)] for size, function in entry['frames']]}
                  for key, entry in data['images'].items()}
        # Each value needs its limit, and each image its values: the text shows both.
        for key, value in columns:
            if images[key]['limits'][value] <= 0:
                raise ValueError(value)
        marks = {(str(key), str(value), str(reason), str(commit)) for key, value, reason, commit in data['marks']}
        return State(points, images, marks, int(data['run']), str(data['broken']))
    except (AttributeError, KeyError, TypeError, ValueError):
        return State(broken=today.isoformat())


def write_state(state):
    columns = sorted({column for point in state.points for column in point.values})
    data = {'run': state.run, 'broken': state.broken, 'marks': sorted(state.marks), 'images': state.images, 'columns': columns,
            'points': [[point.commit, point.date.isoformat(), [point.values.get(column) for column in columns]]
                       for point in state.points]}
    # `--` could end the HTML comment. In JSON it is only ever inside a string.
    block = json.dumps(data, separators=(',', ':')).replace('--', '-\\u002d')
    return f'<!-- size-trend:state {block} -->'


def add_run(state, sizes, run, commit, today):
    """The state after a run that measured `sizes`."""
    known = {image.key for image in IMAGES}
    images = {key: entry for key, entry in state.images.items() if key in known}
    points = [dataclasses.replace(point, values={column: value for column, value in point.values.items()
                                                 if column[0] in known}) for point in state.points]
    values = {}
    for key, entry in sizes.items():
        images[key] = {'limits': {name: limit for name, (_, limit) in entry['values'].items()},
                       'frames': [[size, shortened(function)] for size, function in entry['frames']]}
        values.update({(key, name): used for name, (used, _) in entry['values'].items()})
    # A value that its image no longer has, such as a region that was renamed.
    points = [dataclasses.replace(point, values={column: value for column, value in point.values.items()
                                                 if column[1] in images[column[0]]['limits']}) for point in points]
    if points and points[-1].commit == commit:
        points[-1].values.update(values)
    elif values:
        points.append(Point(commit, today, values))
    return State(thinned(points, today), images, state.marks, run, state.broken)


def shortened(function):
    return function if len(function) <= MAX_FUNCTION else function[:MAX_FUNCTION - 3] + '...'


def thinned(points, today):
    """All points of 35 days, then the last of each month for a year."""
    recent = today - datetime.timedelta(days=KEEP_DAYS)
    year = today - datetime.timedelta(days=YEAR_DAYS)
    kept, months, uses = [], set(), {}
    for point in reversed(points):
        month = point.date.year, point.date.month
        keep = point.date >= recent or (point.date >= year and month not in months)
        if point.date < recent:
            months.add(month)
        for column in point.values:
            uses[column] = uses.get(column, 0) + 1
            keep = keep or uses[column] <= 2   # the value now and the one before
        if keep:
            kept.append(point)
    return kept[::-1]


# --- The text ----------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Growth:
    """How much a value grew between two points."""
    reason: str   # the name of its mark
    size: int
    step: float
    before: str   # the commits
    now: str

    @property
    def marked(self):
        return self.size > self.step


@dataclasses.dataclass(frozen=True)
class Row:
    """One value of an image: its size now, and its growth (none without an earlier point)."""
    image: Image
    value: str
    now: int
    limit: int
    growths: tuple   # since the last run and in 30 days, or empty

    def marks(self):
        """{(image, value, reason, commit): Growth} of its marks. Each growth since the last run is a mark of its
        own, so it has its commit; the one for 30 days stays the same while the value stays marked."""
        return {(self.image.key, self.value, growth.reason, growth.now if growth.reason == LAST_RUN else ''): growth
                for growth in self.growths if growth.marked}


def rows(state, today):
    """A Row per value with a size, in the order of the table."""
    month_ago = today - datetime.timedelta(days=MONTH_DAYS)
    for image in IMAGES:
        for value, limit in state.images.get(image.key, {'limits': {}})['limits'].items():
            series = [point for point in state.points if (image.key, value) in point.values]
            if not series:
                continue
            now, before = series[-1], series[:-1]
            size = now.values[image.key, value]
            growths = ()
            if before:
                old = [point for point in before if point.date <= month_ago]
                steps = (STEP_FRAME, STEP_FRAME) if value == FRAME else (STEP_LAST * limit, STEP_MONTH * limit)
                growths = tuple(Growth(reason, size - point.values[image.key, value], step, point.commit, now.commit)
                                for reason, step, point in ((LAST_RUN, steps[0], before[-1]),
                                                            (MONTH, steps[1], old[-1] if old else before[0])))
            if size or any(growth.size for growth in growths):   # not a region that is empty and was
                yield Row(image, value, size, limit, growths)


def signed(size):
    return f'{size:+,}' if size else '0'


def code(text):
    """Text as code in a table cell."""
    return '`' + text.replace('`', "'").replace('|', '\\|') + '`'


def commit_link(repo, commit):
    return f'[`{commit[:8]}`](https://github.com/{repo}/commit/{commit})'


def range_link(repo, before, now, text=''):
    return f'[{text or f"`{before[:8]}...{now[:8]}`"}](https://github.com/{repo}/compare/{before}...{now})'


def render(state, table, commit, today, errors, repo):
    """The issue's text."""
    blob = f'https://github.com/{repo}/blob/main'
    text = [f'Flash, static RAM and the largest stack frames of every firmware image on `main`, in bytes. '
            f'[How it is measured]({blob}/docs/development.md#size-and-stack-trend-toolssize_trendpy).', '',
            f'Last run: {today} at {commit_link(repo, commit)} ([run](https://github.com/{repo}/actions/runs/{state.run})).']
    if len(state.points) > 1 and state.points[-1].commit == commit:
        text[-1] += f' Changes since the run before: {range_link(repo, state.points[-2].commit, commit)}.'
    if state.broken:
        text += ['', f'The history starts on {state.broken}: the one before could not be read.']
    if errors:
        text += ['', '**Not measured in this run.** The table shows the last known values.']
        for image in IMAGES:
            if image.key in errors:
                dates = [point.date for point in state.points if any(key == image.key for key, _ in point.values)]
                known = f'last measured on {dates[-1]}' if dates else 'never measured'
                text.append(f'- {image.name}: {errors[image.key]} ({known})')
    near = [f'{row.image.name} {row.value} ({share(row.now, row.limit)})' for row in table
            if row.now > NEAR * row.limit and row.value not in RESERVED]
    text += ['', 'Above 90 % of the limit: ' + (', '.join(near) or 'none') + '.', '',
             '| Image | Value | Now | Limit | Used | Since the last run | In 30 days | Mark |', '|---|---|--:|--:|--:|--:|--:|---|']
    for row in table:
        last, month = [signed(growth.size) for growth in row.growths] or ('', '')
        marks = ', '.join(range_link(repo, growth.before, growth.now, growth.reason) for growth in row.marks().values())
        text.append(f'| {row.image.name} | {row.value} | {row.now:,} | {row.limit:,} | {share(row.now, row.limit)} '
                    f'| {last} | {month} | {"**grew:** " + marks if marks else ""} |')
    text += ['', f'**Marks.** Flash and RAM: grew by over {100 * STEP_LAST:.0f} % of the limit since the last run, or by over '
             f'{100 * STEP_MONTH:.0f} % in 30 days. Largest frame: by over {STEP_FRAME} bytes since either. A mark links the '
             'commits it is about, and a new one also gets a comment. The last run is the one on the commit measured before; a history shorter than 30 days counts from its start.',
             '', '<details><summary>The largest stack frames</summary>', '', '| Image | Bytes | Function |', '|---|--:|---|']
    text += [f'| {image.name} | {size:,} | {code(function)} |' for image in IMAGES
             for size, function in state.images.get(image.key, {'frames': []})['frames']]
    text += ['', '</details>', '', write_state(state)]
    return '\n'.join(text) + '\n'


def comment_text(new, state, repo):
    """The comment for the new marks, {Row: [Growth]}."""
    text = [f'{len(new)} {"value" if len(new) == 1 else "values"} grew by more than the step '
            f'([run](https://github.com/{repo}/actions/runs/{state.run})):', '']
    for row, growths in new.items():
        parts = [f'{signed(growth.size)} {"since the last run" if growth.reason == LAST_RUN else "in 30 days"} '
                 f'({range_link(repo, growth.before, growth.now)})' for growth in growths]
        text.append(f'- {row.image.name}, {row.value}: {row.now:,} of {row.limit:,} ({share(row.now, row.limit)}), {", ".join(parts)}')
    return '\n'.join(text) + '\n'


def update(body, sizes, errors, run, commit, today, repo):
    """(the new text, the comment or None), or None when a newer run has written the issue.

    `body` is the issue's text now, None without an issue."""
    state = read_state(body, today)
    if run < state.run:
        return None
    errors = {image.key: errors.get(image.key, 'its job gave no result') for image in IMAGES if image.key not in sizes}
    state = add_run(state, sizes, run, commit, today)
    table = list(rows(state, today))
    new = {}
    for row in table:
        fresh = [growth for mark, growth in row.marks().items() if mark not in state.marks]
        if fresh:
            new[row] = fresh
    state.marks = {mark for row in table for mark in row.marks()}
    comment = comment_text(new, state, repo) if new else None
    while True:
        text = render(state, table, commit, today, errors, repo)
        if len(text) <= MAX_BODY or len(state.points) < 2:
            return text, comment
        del state.points[0]


def read_results(folder):
    """(sizes, errors) of the JSON files that `measure` wrote."""
    sizes, errors = {}, {}
    for path in sorted(Path(folder).rglob('*.json')):
        data = json.loads(path.read_text(encoding='utf-8'))
        sizes.update(data['images'])
        errors.update(data['errors'])
    return sizes, errors


def issue(github, results, run, commit, today, post):
    """Print or write the issue; returns what was done."""
    sizes, errors = results
    current = github.open_issue(LABEL)
    made = update(None if current is None else current['body'] or '', sizes, errors, run, commit, today, github.repo)
    if made is None:
        return 'a newer run has reported: nothing to do'
    text, comment = made
    if not post:
        print(text)
        if comment:
            print(f'The comment for the new marks:\n\n{comment}')
        return 'not posted'
    if current is None:
        return f"opened issue {github.post('issues', {'title': TITLE, 'body': text, 'labels': [LABEL]}).data['number']}"
    number = current['number']
    # The comment first: when the edit then fails, the next run repeats it, but none is lost.
    if comment:
        github.post(f'issues/{number}/comments', {'body': comment})
    github.patch(f'issues/{number}', {'body': text})
    return f'updated issue {number}' + (' with a comment' if comment else '')


def main(argv=None, github=None):
    parser = argparse.ArgumentParser(description=__doc__.partition('\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    command = commands.add_parser('measure', help='the sizes of finished builds')
    command.add_argument('folders', nargs='*', metavar='FOLDER', help='build folders (default: those of every image)')
    command.add_argument('--json', type=Path, help='write the numbers to this file')
    command = commands.add_parser('issue', help='the text of the tracking issue')
    command.add_argument('results', metavar='FOLDER', help='where the JSON files of `measure` are')
    command.add_argument('--run', type=int, required=True, help="the workflow run's ID")
    command.add_argument('--commit', required=True, help='what was measured')
    command.add_argument('--post', action='store_true', help='write the issue')
    args = parser.parse_args(argv)
    if args.command == 'measure':
        try:
            result = measure_all(chosen_images(args.folders))
        except SizeError as error:
            print(f'size_trend: {error}', file=sys.stderr)
            return 2
        if args.json:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            args.json.write_text(json.dumps(result, indent=1) + '\n', encoding='utf-8', newline='\n')
        return 1 if result['errors'] else 0
    today = datetime.datetime.now(datetime.timezone.utc).date()
    try:
        done = issue(github or GitHub(), read_results(args.results), args.run, args.commit, today, args.post)
    except GitHubError as error:
        print(f'::error::{error}')
        return 1
    print(done, file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
