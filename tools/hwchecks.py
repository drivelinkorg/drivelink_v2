#!/usr/bin/env python3
"""List and check the open hardware checks: one file each in plans/hardware-checks/.

    python tools/hwchecks.py list                          # every open check
    python tools/hwchecks.py list --needs motor            # the ones that need a motor
    python tools/hwchecks.py list --board h723 --have fixture  # what this bench can run, in part too
    python tools/hwchecks.py list --phase hil_automation:E # the ones a phase will run
    python tools/hwchecks.py check                         # every file is complete (part of the docs check)

A file is an open check: it is added in the PR that defers the check and
deleted in the PR that logs its pass. The format and the rules are in
plans/hardware-checks/README.md. Standard library only.
"""
import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys

import phases

ROOT = Path(__file__).resolve().parents[1]
FOLDER = 'plans/hardware-checks'
BOARDS = {
    'esp32s3': 'the main ESP32-S3',
    'h723': 'the STM32H723 main',
    's3-aux': 'the ESP32-S3 aux',
    'f411': 'the STM32F411 aux',
}
# What a check needs beside its boards.
NEEDS = {
    'fixture': 'the RP2350 HIL fixture, wired and qualified',
    'scope': 'an oscilloscope or logic analyzer',
    'motor': 'a motor with encoder, driver and current-limited supply',
    'servo': 'an RC servo and its supply',
    'bno055': 'a BNO055',
    'mpu6050': 'an MPU6050 breakout',
    'pi': 'the Raspberry Pi',
    'robot': 'the robot on stands',
    'uart-adapter': 'an external USB-UART adapter with jumper wires',
    'second-st-link': 'a second ST-Link, so that the H723 and the F411 have one each',
    'pull-ups': 'external I2C pull-ups for 400 kHz',
    'ubuntu-desktop': 'a PC with an Ubuntu desktop and DriveLink from its packages',
    'other-board': 'a board variant the bench does not have (named in the file)',
}
REQUIRED = ('title', 'boards')
OPTIONAL = ('needs', 'phase')
SECTIONS = ('Run', 'Pass')
NAME = re.compile(r'[a-z0-9]+(?:-[a-z0-9]+)*\.md')
HEADING = re.compile(r'^## +(.+?)\s*$')
RUN_ID = re.compile(r'\b20\d{6}-\d{6}-[0-9a-f]{7}\b')
MAX_LINES = 100


@dataclass
class Check:
    path: Path
    settings: dict
    sections: dict   # heading -> its text

    @property
    def name(self):
        return self.path.stem

    @property
    def boards(self):
        return words(self.settings.get('boards', ''))

    @property
    def needs(self):
        return words(self.settings.get('needs', ''))

    @property
    def phase(self):
        return self.settings.get('phase', '')


def words(value):
    return [word.strip() for word in value.split(',') if word.strip()]


def files(root=ROOT):
    return [path for path in sorted((root / FOLDER).glob('*')) if path.name != 'README.md']


def parse(path):
    text = path.read_text(encoding='utf-8')
    settings = phases.front_matter(text)
    sections, heading = {}, None
    for line in text.splitlines():
        found = HEADING.match(line)
        if found:
            heading = found.group(1)
            sections[heading] = ''
        elif heading:
            sections[heading] += line + '\n'
    return Check(path, settings, sections)


def problems(root=ROOT):
    """(file name, what is wrong) for every incomplete file."""
    phase_state = phases.other_state(root)
    found = []
    for path in files(root):
        def report(message, name=path.name):
            found.append((name, message))

        if not NAME.fullmatch(path.name):
            report('name it in lowercase words with hyphens, ending in .md')
            continue
        try:
            check = parse(path)
        except (ValueError, OSError) as error:
            report(str(error).replace('workflow.md ', ''))
            continue
        for key in REQUIRED:
            if not check.settings.get(key):
                report(f'the front matter needs {key}')
        for key in check.settings:
            if key not in REQUIRED + OPTIONAL:
                report(f'unknown front matter key {key!r}')
        for kind, given, known in (('board', check.boards, BOARDS), ('need', check.needs, NEEDS)):
            for word in given:
                if word not in known:
                    report(f'unknown {kind} {word!r} (known: {", ".join(known)})')
        if check.phase and phase_state(check.phase) is None:
            report(f'phase {check.phase!r} is not <initiative>:<id> of a status.md')
        for section in SECTIONS:
            if not check.sections.get(section, '').strip():
                report(f'needs a "## {section}" section with text')
        text = path.read_text(encoding='utf-8')
        if RUN_ID.search(text):
            report('names a run: results go in plans/hardware-log.md and the PR, not here')
        if len(text.splitlines()) > MAX_LINES:
            report(f'is over {MAX_LINES} lines: split it, or move the procedure to docs/bench.md')
    return found


def select(checks, *, needs=(), have=None, board=None, phase=None):
    """The checks with every one of `needs`, for `board` and `phase`. With `have`, those whose equipment is all on
    hand and at least one of their boards, the complete ones first: a check may run on its boards in turn."""
    hand = None if have is None else {*have, *([board] if board else [])}
    found = [check for check in checks
             if set(needs) <= set(check.needs)
             and (hand is None or (set(check.needs) <= hand and set(check.boards) & hand))
             and (not board or board in check.boards)
             and (not phase or check.phase.lower() == phase.lower())]
    return found if hand is None else sorted(found, key=lambda check: not set(check.boards) <= hand)


def show(checks, phase_state, hand=None):
    if not checks:
        print('no open hardware check matches')
        return
    rows = []
    for check in checks:
        phase = check.phase or '-'
        if check.phase and phase_state(check.phase) == 'merged':
            phase += ' (merged: name another phase)'
        absent = [] if hand is None else [', '.join(board for board in check.boards if board not in hand) or '-']
        rows.append((check.name, *absent, ', '.join(check.boards), ', '.join(check.needs) or '-', phase,
                     check.settings['title']))
    header = ('check', *([] if hand is None else ['missing']), 'boards', 'needs', 'phase', 'title')
    widths = [max(len(row[i]) for row in [header, *rows]) for i in range(len(header) - 1)]
    for row in [header, *rows]:
        print('  '.join([*(cell.ljust(width) for cell, width in zip(row[:-1], widths, strict=True)), row[-1]]))


def main(argv=None, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    listing = commands.add_parser('list', help='the open checks')
    listing.add_argument('--needs', type=words, default=[], metavar='WORD[,WORD]', help='only checks that need all of these')
    listing.add_argument('--have', type=words, metavar='WORD[,WORD]',
                         help='only checks whose equipment and at least one board are in this list (and --board); '
                              'shows the missing boards')
    listing.add_argument('--board', choices=BOARDS)
    listing.add_argument('--phase', metavar='INITIATIVE:ID')
    commands.add_parser('check', help='report incomplete files; exit 1 if any')
    args = parser.parse_args(argv)

    found = problems(root)
    if args.command == 'check':
        for name, message in found:
            print(f'{FOLDER}/{name}: {message}')
        print(f'{len(found)} problem(s)' if found else f'{len(files(root))} open hardware checks, all complete')
        return 1 if found else 0

    for word in [*args.needs, *(args.have or [])]:
        if word not in {**NEEDS, **BOARDS}:
            parser.error(f'unknown word {word!r} (known: {", ".join([*BOARDS, *NEEDS])})')
    if found:
        print('some files are incomplete; run python tools/hwchecks.py check', file=sys.stderr)
    broken = {name for name, _ in found}
    checks = [parse(path) for path in files(root) if path.name not in broken]
    show(select(checks, needs=args.needs, have=args.have, board=args.board, phase=args.phase),
         phases.other_state(root), None if args.have is None else {*args.have, args.board})
    return 0


if __name__ == '__main__':
    sys.exit(main())
