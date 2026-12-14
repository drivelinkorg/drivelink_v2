#!/usr/bin/env python3
"""Print the commands of docs/setup.md for one OS, as one script.

    python tools/setup_steps.py windows [--skip NAME ...] [--only NAME ...]
    python tools/setup_steps.py linux [--skip NAME ...] [--only NAME ...]

A code block in docs/setup.md belongs to the script when its fence names
`setup-windows` or `setup-linux` after the language, then the block's name:
```powershell setup-windows qt
The fresh-setup workflow runs these scripts, so it tests what the guide says.
Blocks without such a fence (cloning, WSL, optional tools) are for readers only.
"""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
GUIDE = ROOT / 'docs' / 'setup.md'
OSES = ('windows', 'linux')
FENCE = re.compile(r'^(`{3,})\s*(\S+)\s+setup-(\S+)\s+(\S+)\s*$')
HEADERS = {
    'windows': ['$ErrorActionPreference = "Stop"', '$PSNativeCommandUseErrorActionPreference = $true'],
    'linux': ['set -ex'],
}


class StepsError(Exception):
    """docs/setup.md doesn't have the blocks asked for."""


def blocks(text):
    """(os, name, body) for each tagged block, in order."""
    found = []
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        line = lines[index]
        match = FENCE.match(line)
        index += 1
        if not match:
            if '`' in line and 'setup-' in line and line.lstrip().startswith('```'):
                raise StepsError(f'line {index}: a setup fence must be "```<language> setup-<os> <name>" '
                                 f'at the start of the line: {line.strip()}')
            continue
        fence, _language, os_name, name = match.groups()
        if os_name not in OSES:
            raise StepsError(f'line {index}: setup-{os_name} names no OS (have: {", ".join(OSES)})')
        body = []
        while index < len(lines) and not lines[index].startswith(fence):
            body.append(lines[index])
            index += 1
        if index == len(lines):
            raise StepsError(f'setup-{os_name} {name}: the block is not closed')
        index += 1
        found.append((os_name, name, '\n'.join(body)))
    return found


def script(text, os_name, only=(), skip=()):
    """The script for os_name: its blocks in order, less those skipped."""
    chosen = [(name, body) for block_os, name, body in blocks(text) if block_os == os_name]
    names = [name for name, _ in chosen]
    unknown = [name for name in (*only, *skip) if name not in names]
    if unknown:
        raise StepsError(f"no setup-{os_name} block named {', '.join(unknown)} (have: {', '.join(names)})")
    parts = list(HEADERS[os_name])
    for name, body in chosen:
        if (only and name not in only) or name in skip:
            continue
        parts += ['', f'# --- docs/setup.md: {name}', body]
    return '\n'.join(parts) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('os', choices=OSES)
    parser.add_argument('--only', nargs='+', default=[], metavar='NAME', help='just these blocks')
    parser.add_argument('--skip', nargs='+', default=[], metavar='NAME', help='leave these blocks out')
    parser.add_argument('--guide', type=Path, default=GUIDE, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    try:
        sys.stdout.write(script(args.guide.read_text(encoding='utf-8'), args.os, args.only, args.skip))
    except StepsError as error:
        sys.exit(f'setup_steps: {error}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
