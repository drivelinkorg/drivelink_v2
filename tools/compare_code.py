#!/usr/bin/env python3
"""Compare the machine code of two firmware builds, function by function (static_analysis/D-34).

    python tools/compare_code.py BEFORE AFTER                    # two build folders
    python tools/compare_code.py BEFORE AFTER --diff runBoot     # both versions of what differs

It shows that a change which must not change behaviour gives the same code. It pairs the
object files of the two folders by their path and compares the disassembly of each
function with its relocations, the contents of the read-only and data sections, their
alignment, and the symbols that other files see (weak, global, hidden). A moved address
doesn't show, and debug information is left out. Linker scripts, link options and section
flags such as `retain` aren't compared.

Build both versions in the same folder, one after the other, and keep the first one's
object files elsewhere: images embed source paths. If all files are byte for byte the
same although the commit changed, the second build probably didn't run.

It works for Arm and Xtensa. The exit code is 0 when all is equal, 1 when something
differs, is new or is gone, and 2 when an object file can't be read or a folder has none.
"""
import argparse
import concurrent.futures
import dataclasses
import difflib
import fnmatch
import functools
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from validation import config, toolchains, workspace

EQUAL, DIFFERENT, ERROR = 0, 1, 2
SUFFIXES = ('.o', '.obj')
ELF_MACHINES = {0x28: 'arm-none-eabi-', 0x5E: 'xtensa-esp32s3-elf-'}
# Windows takes 32767 characters in a command, and mangled section names are long.
MAX_ARGUMENTS = 20000

SECTION = re.compile(r'^\s*\d+ (\S+)\s+([0-9a-f]{8,})\s+[0-9a-f]{8,}\s+[0-9a-f]{8,}\s+[0-9a-f]{8,}\s+(2\*\*\d+)')
# Address, seven flags, section, size and, after a visibility other than the default, the name.
SYMBOL = re.compile(r'^[0-9a-f]{8,} (.{7}) (\S+)\t([0-9a-f]+) (?:(\.hidden|\.protected|\.internal|0x[0-9a-f]+) )?(.+)$')
DISASSEMBLY = re.compile(r'^Disassembly of section (.+):$')
FUNCTION = re.compile(r'^([0-9a-f]+) <(.+)>:$')
INSTRUCTION = re.compile(r'^ *([0-9a-f]+):\t(.*)$')
RELOCATION = re.compile(r'^\t+([0-9a-f]+): (R_\S+)\s+(.*)$')
TARGET = re.compile(r'\b([0-9a-f]+) <([^<>]+)>')
CONTENTS = re.compile(r'^Contents of section (.+):$')
# Xtensa marks a function's literals, its constants and addresses, as code.
LITERALS = re.compile(r'(^|\.)literal(\.|$)')
RECORDS = re.compile(r'^RELOCATION RECORDS FOR \[(.+)\]:$')


class CompareError(Exception):
    """The two builds can't be compared."""


@dataclasses.dataclass(frozen=True)
class Part:
    """A function, a section with data or a symbol. `number` tells apart parts with one name."""
    kind: str
    section: str
    name: str
    number: int = 0


@dataclasses.dataclass(frozen=True)
class Difference:
    state: str      # 'differs', 'new' or 'gone'
    file: str
    part: Part      # None: the whole object file
    before: tuple = ()
    after: tuple = ()


def object_files(folder, skip=()):
    """{path in the folder: file} of the object files in a build folder."""
    folder = Path(folder)
    found = {path.relative_to(folder).as_posix(): path for path in sorted(folder.rglob('*'))
             if path.suffix in SUFFIXES and path.is_file()}
    found = {name: path for name, path in found.items() if not any(fnmatch.fnmatch(name, glob) for glob in skip)}
    if not found:
        raise CompareError(f'{folder}: no object files')
    return found


def machine(path):
    """The ELF machine number of an object file."""
    with open(path, 'rb') as file:
        header = file.read(20)
    if len(header) < 20 or header[:4] != b'\x7fELF':
        raise CompareError(f'{path}: not an ELF object file')
    return int.from_bytes(header[18:20], 'little')


@functools.cache
def objdump_for(number):
    """The objdump for an ELF machine, from this PC's toolchains (workspace.py)."""
    if number not in ELF_MACHINES:
        raise CompareError(f'unsupported ELF machine {number:#x}')
    name = ELF_MACHINES[number] + 'objdump'
    try:
        folders = str(workspace.require('arm.bin')) if number == 0x28 else toolchains.idf_env().get('PATH')
    except config.Unavailable as error:
        raise CompareError(f'{error}, or name the program with --objdump') from error
    path = shutil.which(name, path=folders)
    if not path:
        raise CompareError(f'{name} not found; name it with --objdump')
    return path


def run(argv):
    done = subprocess.run([str(arg) for arg in argv], capture_output=True, text=True, encoding='utf-8',
                          errors='replace')
    if done.returncode:
        raise CompareError(f'{argv[-1]}: {(done.stderr.strip() or "objdump failed").splitlines()[-1]}')
    return done.stdout


def aligned_to(alignments, section, number):
    """The alignment of the `number`th section with this name."""
    return f'aligned to {(alignments.get(section, [])[number:number + 1] or ["unknown"])[0]}'


class Parts(dict):
    """{Part: lines}. A second part with the same name gets the next number."""

    def open(self, kind, section, name, alignments=None):
        """The lines of a new part. With the alignments of data_sections(), they start with the section's."""
        number = 0
        while Part(kind, section, name, number) in self:
            number += 1
        lines = self[Part(kind, section, name, number)] = []
        if alignments:
            lines.append(aligned_to(alignments, section, number))
        return lines


def data_sections(text):
    """({section: sizes} of the loaded sections with contents and without, code left out;
    {section: alignments} of all loaded sections). Sections may share a name."""
    filled, empty, alignments = {}, {}, {}
    lines = text.splitlines()
    for line, flags in zip(lines, lines[1:], strict=False):
        match = SECTION.match(line)
        if not match or 'ALLOC' not in flags or not int(match[2], 16):
            continue
        alignments.setdefault(match[1], []).append(match[3])
        if 'CODE' in flags and not LITERALS.search(match[1]):
            continue
        sections = filled if 'CONTENTS' in flags else empty
        sections.setdefault(match[1], []).append(int(match[2], 16))
    return filled, empty, alignments


def read_symbols(text, parts):
    """Add each symbol that other files can see or define to `parts`: its binding, type and visibility."""
    for match in filter(None, map(SYMBOL.match, text.splitlines())):
        flags, section, size, visibility, name = match.groups()
        weak_reference = section == '*UND*' and 'w' in flags
        if (flags[0] in 'gu!' or 'w' in flags) and (section != '*UND*' or weak_reference):
            kind = {'F': 'function', 'O': 'object'}.get(flags[6], 'symbol')
            binding = 'weak' if 'w' in flags else 'unique' if flags[0] == 'u' else 'global'
            # The size shows in the function or section, but a common symbol has neither.
            common = f' {int(size, 16)} bytes' if section == '*COM*' else ''
            parts.open('symbol', section, name).append(f'{binding} {kind} {visibility or "default"}{common}')


def normal(text, start, relocated):
    """An instruction without the address it jumps to or reads.

    A target in the same section stays as symbol and offset. With a relocation the
    linker fills the target in, and what objdump prints is only what the instruction
    holds until then: that is kept as its distance from the function's start.
    """
    def replace(match):
        if relocated:
            return f'<{(int(match[1], 16) - start) & 0xffffffff:#x}>'
        return f'<{match[2]}>'
    return TARGET.sub(replace, text).rstrip()


def read_code(text, parts, alignments):
    """Add each function of `objdump -dr` to `parts`: its section's alignment and its instructions,
    by their distance from its start."""
    section, lines, start, held, aligned, seen = None, None, 0, None, '', {}

    def flush(relocated=False):
        nonlocal held
        if held:
            lines.append(f'{held[0]:x}: {normal(held[1], start, relocated)}')
        held = None

    for line in text.splitlines():
        if match := DISASSEMBLY.match(line):
            flush()
            section = None if LITERALS.search(match[1]) else match[1]
            index = seen[match[1]] = seen.get(match[1], -1) + 1
            aligned = aligned_to(alignments, match[1], index)
        elif section is None:
            continue
        elif match := FUNCTION.match(line):
            flush()
            start, lines = int(match[1], 16), parts.open('function', section, match[2])
            lines.append(aligned)
        elif match := RELOCATION.match(line):
            flush(relocated=True)
            lines.append(f'{int(match[1], 16) - start:x}: {match[2]} {match[3]}')
        elif match := INSTRUCTION.match(line):
            flush()
            held = (int(match[1], 16) - start, match[2])
    flush()


def read_data(text, parts, alignments):
    """Add each section of `objdump -s -r` to `parts`: its alignment, relocations and contents."""
    relocations, contents, lines, records = {}, [], None, False
    for line in text.splitlines():
        if match := RECORDS.match(line):
            lines, records = relocations.setdefault(match[1], []), True
        elif match := CONTENTS.match(line):
            lines, records = [], False
            contents.append((match[1], lines))
        elif lines is not None and line.strip() and not line.startswith('OFFSET '):
            # The last column of the contents repeats the bytes as text.
            lines.append(' '.join(line.split()) if records else line[:line.find('  ', 1)].strip())
    for section, lines in contents:
        parts.open('section', section, section, alignments).extend([*relocations.pop(section, ()), *lines])


def chunks(names):
    """The names in groups that fit in a command."""
    group, size = [], 0
    for name in names:
        if group and size + len(name) > MAX_ARGUMENTS:
            yield group
            group, size = [], 0
        group.append(name)
        size += len(name) + 4
    if group:
        yield group


def read_object(objdump, path):
    """The Parts of an object file."""
    parts = Parts()
    text = run([objdump, '-h', '-t', '-d', '-r', '-z', '--no-show-raw-insn', path])
    filled, empty, alignments = data_sections(text)
    if any(name.startswith('.gnu.lto_') for name in re.findall(r'^\s*\d+ (\S+)', text, re.MULTILINE)):
        raise CompareError(f'{path}: built for link-time optimization, so it holds no machine code')
    read_code(text, parts, alignments)
    # Nothing found in an output of another form would compare as equal.
    lines = text.splitlines()
    if not any(map(SECTION.match, lines)) or (any(map(DISASSEMBLY.match, lines)) and not any(map(INSTRUCTION.match, lines))):
        raise CompareError(f'{path}: {objdump} does not print what GNU objdump does')
    for group in chunks(filled):
        read_data(run([objdump, '-s', '-r', *(arg for name in group for arg in ('-j', name)), path]), parts, alignments)
    for section, sizes in empty.items():
        for size in sizes:
            parts.open('section', section, section, alignments).append(f'{size} bytes')
    read_symbols(text, parts)
    return parts


def compare_object(name, before, after, objdump=None):
    """The differences between two versions of an object file; None when they are byte for byte the same."""
    number = machine(before)
    if machine(after) != number:
        raise CompareError(f'{name}: built for two different machines')
    if before.read_bytes() == after.read_bytes():
        return None
    program = objdump or objdump_for(number)
    old, new = read_object(program, before), read_object(program, after)
    if not old and not new:
        return []
    # A symbol of a function or section that is new or gone says nothing more.
    named = {(part.section, part.name) for part in {*old} ^ {*new} if part.kind == 'function'}
    whole = {part.section for part in {*old} ^ {*new} if part.kind == 'section'}
    found = []
    for part in [*old, *(part for part in new if part not in old)]:
        if part.kind == 'symbol' and (part in old) != (part in new) and (
                (part.section, part.name) in named or part.section in whole):
            continue
        if part not in new:
            found.append(Difference('gone', name, part, before=tuple(old[part])))
        elif part not in old:
            found.append(Difference('new', name, part, after=tuple(new[part])))
        elif old[part] != new[part]:
            found.append(Difference('differs', name, part, tuple(old[part]), tuple(new[part])))
    return found


def compare(before, after, objdump=None, skip=()):
    """(differences, number of object files, number of them that are byte for byte the same) of two build folders."""
    old, new = object_files(before, skip), object_files(after, skip)
    found = [Difference('gone', name, None) for name in old if name not in new]
    found += [Difference('new', name, None) for name in new if name not in old]
    both = [name for name in old if name in new]
    same = 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for differences in pool.map(lambda name: compare_object(name, old[name], new[name], objdump), both):
            same += differences is None
            found += differences or []
    return found, len({*old, *new}), same


def demangled(names, objdump):
    """{name: its C++ form}, with the c++filt beside objdump; the name itself without one."""
    path = Path(objdump)
    if 'objdump' not in path.name:
        return dict(zip(names, names, strict=True))
    tool = shutil.which(path.name.replace('objdump', 'c++filt'), path=str(path.parent)) if names else None
    if not tool:
        return dict(zip(names, names, strict=True))
    done = subprocess.run([tool], input='\n'.join(names), capture_output=True, text=True, encoding='utf-8')
    lines = done.stdout.splitlines()
    return dict(zip(names, lines if len(lines) == len(names) else names, strict=True))


def show(difference, titles):
    """Both versions of one difference, as a unified diff."""
    title = titles[difference.part.name]
    return '\n'.join(difflib.unified_diff(difference.before, difference.after, f'before: {title}',
                                          f'after: {title}', lineterm='', n=5))


def report(found, files, same, titles, wanted=None):
    """Print the differences and return the exit code."""
    if wanted is not None:
        shown = [item for item in found if item.part and (wanted in item.part.name or wanted in titles[item.part.name])]
        if not shown:
            print(f'compare_code: nothing that differs has {wanted!r} in its name', file=sys.stderr)
            return ERROR
        for item in shown:
            print(f'{item.state} {item.file}: {titles[item.part.name]}\n{show(item, titles)}\n')
        return DIFFERENT
    for item in found:
        what = f'{item.part.kind} {titles[item.part.name]}' if item.part else 'the object file'
        print(f'{item.state:8}{item.file}: {what}')
    count = {state: sum(item.state == state for item in found) for state in ('differs', 'new', 'gone')}
    print(f'{files} object files, {same} of them byte for byte the same: ' + (f"{count['differs']} functions, sections or symbols differ, {count['new']} new, "
                                       f"{count['gone']} gone" if found else 'the code is equal'))
    return DIFFERENT if found else EQUAL


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('before', type=Path, help='build folder, or a copy of its object files')
    parser.add_argument('after', type=Path)
    parser.add_argument('--diff', metavar='NAME', help='show both versions of what differs and has NAME in its name')
    parser.add_argument('--objdump', help="the toolchain's objdump (default: found for the object files' machine)")
    parser.add_argument('--skip', action='append', default=[], metavar='GLOB',
                        help="leave out object files by path, such as a PC tool's: 'pioasm/*' (can repeat)")
    args = parser.parse_args(argv)
    try:
        found, files, same = compare(args.before, args.after, args.objdump, args.skip)
        titles = {}
        if any(item.part for item in found):
            objdump = args.objdump or objdump_for(machine(next(iter(object_files(args.after, args.skip).values()))))
            titles = demangled(list(dict.fromkeys(item.part.name for item in found if item.part)), objdump)
        return report(found, files, same, titles, args.diff)
    except (CompareError, OSError) as error:
        print(f'compare_code: {error}', file=sys.stderr)
        return ERROR


if __name__ == '__main__':
    sys.exit(main())
