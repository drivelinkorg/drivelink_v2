#!/usr/bin/env python3
"""Run the tests of a sanitizer build (cmake/DriveLinkSanitize.cmake) and collect its reports.

    python3 tools/sanitizers.py BUILD_DIR                        # the control, then every CTest
    python3 tools/sanitizers.py BUILD_DIR --parallel 4 -- -R x   # arguments for ctest after --

The checks san-native, san-host and san-thread of tools/validate.py call it. Every process of
the tests, such as a vdev that a test starts, writes its reports to BUILD_DIR/sanitizer-reports.
The run fails when a test fails, and on any report, also when every test passed. Each different
report is printed once: `file:line: rule: message`, the programs it came from and its text.

First the program sanitizer_control runs its planted bugs. One that isn't reported fails the
run: such a build would call every test clean. Linux only; standard library only.
"""
import argparse
import dataclasses
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
REPORTS = 'sanitizer-reports'
CONTROL = 'sanitizer_control'
THREAD_SUPPRESSIONS = ROOT / 'cmake/thread_sanitizer.supp'
OPTIONS = {
    'ASAN_OPTIONS': 'detect_stack_use_after_return=1',
    'UBSAN_OPTIONS': 'print_stacktrace=1',
    'TSAN_OPTIONS': f"suppressions='{THREAD_SUPPRESSIONS.as_posix()}'",
}
# The first line of a report. The leaks of a process are one report with a part for each.
START = re.compile(
    r'(?P<file>(?:[A-Za-z]:)?[^\s:][^:\n]*):(?P<line>\d+):\d+: runtime error: (?P<undefined>.*)'
    r'|==\d+==\s*ERROR: AddressSanitizer: (?P<address>.*)'
    r'|(?P<leak>(?:Direct|Indirect) leak of .*?)(?: allocated from:)?$'
    r'|WARNING: ThreadSanitizer: (?P<thread>.*?)(?: \(pid=\d+\))?$')
FRAME = re.compile(r'^\s*#\d+ .*?((?:\b[A-Za-z]:)?/[^\s:()]+):(\d+)')
# The leak checker could not stop a thread to look at it, as on GitHub's runners. No bug by itself,
# but it may miss a leak of that process, so the run counts them.
NOTICE = re.compile(r'==.*==\d+==Unable to get registers from thread \d+\.$')
VALUES = re.compile(r'0x[0-9a-f]+|\bT\d+\b')
TEXT_LINES = 60  # of one printed report


@dataclasses.dataclass(frozen=True)
class Finding:
    place: str  # file:line, from the repository root
    rule: str
    message: str
    program: str
    text: str

    @property
    def key(self):
        """The same for every process that reports the same bug."""
        return self.place, self.rule, VALUES.sub('*', self.message)


def in_repository(path):
    """The path from the repository's root, or None for a file of others."""
    try:
        relative = Path(os.path.realpath(path)).relative_to(ROOT)
    except ValueError:
        return None
    return None if relative.parts[0] == 'build' else relative.as_posix()


def place_of(lines):
    """The first of our lines in a report's stacks, else the first line that has a file."""
    frames = [match.groups() for match in map(FRAME.match, lines) if match]
    for path, line in frames:
        ours = in_repository(path)
        if ours:
            return f'{ours}:{line}'
    return ':'.join(frames[0]) if frames else 'unknown:0'


def parse(text, program):
    """The findings in what one process wrote. A text without a known report is a finding too."""
    lines = [line for line in text.splitlines() if not NOTICE.match(line)]
    starts = [(index, match) for index, match in enumerate(map(START.search, lines)) if match]
    if not starts:
        return [Finding('unknown:0', 'sanitizer', 'a report of an unknown kind', program, text)] if any(map(str.strip, lines)) else []
    findings = []
    for (index, match), end in zip(starts, [index for index, _ in starts[1:]] + [len(lines)], strict=True):
        block = lines[index:end]
        if match['undefined'] is not None:
            place = f"{in_repository(match['file']) or match['file']}:{match['line']}"
            rule, message = 'undefined-behaviour', match['undefined']
        else:
            place = place_of(block)
            rule = 'leak' if match['leak'] else 'address' if match['address'] else 'thread'
            message = match['leak'] or match['address'] or match['thread']
        findings.append(Finding(place, rule, message, program, '\n'.join(block)))
    return findings


def read(folder):
    """The findings of every report file (`report.<program>.<pid>`) in the folder."""
    return [finding for file in sorted(folder.iterdir()) if file.is_file()
            for finding in parse(file.read_text(encoding='utf-8', errors='replace'),
                                 file.name.removeprefix('report.').rpartition('.')[0])]


def unread_threads(folder):
    """How many threads the leak checker could not read, and in how many processes."""
    counts = [sum(map(bool, map(NOTICE.match, file.read_text(encoding='utf-8', errors='replace').splitlines())))
              for file in folder.iterdir() if file.is_file()]
    return sum(counts), sum(map(bool, counts))


def show(findings):
    """Print each different finding once; returns how many there are."""
    groups = {}
    for finding in findings:
        groups.setdefault(finding.key, []).append(finding)
    for (place, rule, _), group in sorted(groups.items()):
        programs = ', '.join(sorted({finding.program for finding in group}))
        lines = group[0].text.splitlines()
        print(f'\n{place}: {rule}: {group[0].message}')
        print(f'  reported {len(group)} times by {programs}')
        print('\n'.join(f'  | {line}' for line in lines[:TEXT_LINES]))
        if len(lines) > TEXT_LINES:
            print(f'  | ... {len(lines) - TEXT_LINES} more lines')
    return len(groups)


def environment(folder, base=None):
    """The environment in which every process writes its reports to the folder."""
    env = dict(os.environ if base is None else base)
    for name, options in OPTIONS.items():
        parts = (env.get(name), options, f"log_path='{folder}/report'", 'log_exe_name=1')
        env[name] = ':'.join(part for part in parts if part)
    return env


def empty(folder):
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    return folder


def control_problems(build, reports):
    """The planted bugs that this build does not report."""
    program = build / CONTROL
    listed = subprocess.run([program], capture_output=True, text=True, check=True).stdout.splitlines()
    problems = [] if listed else [f'{CONTROL} lists no bug']
    for line in listed:
        bug, _, expected = line.partition('\t')
        folder = empty(reports / 'control' / bug)
        subprocess.run([program, bug], env=environment(folder), capture_output=True, check=False)
        found = '\n'.join(file.read_text(encoding='utf-8', errors='replace') for file in sorted(folder.iterdir()))
        if expected not in found:
            problems.append(f'the planted bug {bug} was not reported ("{expected}")')
    if not problems:
        print(f'Control: {len(listed)} planted bugs, each reported', flush=True)
    return problems


def run(build, parallel, arguments):
    reports = empty(build / REPORTS)
    problems = control_problems(build, reports)
    if problems:
        print('\n'.join(f'{CONTROL}: {problem}' for problem in problems))
        return 1
    tests = empty(reports / 'tests')
    done = subprocess.run(['ctest', '--test-dir', build, '--output-on-failure', '--no-tests=error',
                           '--parallel', str(parallel), *arguments], env=environment(tests), check=False)
    count = show(read(tests))
    threads, processes = unread_threads(tests)
    if threads:
        print(f'\nThe leak checker could not read {threads} threads of {processes} processes: it may have missed leaks there')
    result = 'passed' if done.returncode == 0 else f'failed (ctest exit code {done.returncode})'
    print(f'\nTests {result}; {count} different sanitizer reports', flush=True)
    return 1 if count or done.returncode else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description='Run the tests of a sanitizer build and collect its reports.')
    parser.add_argument('build', type=Path, help='the build folder, configured with -DDRIVELINK_SANITIZE')
    parser.add_argument('--parallel', type=int, default=4, help='tests at a time (default 4)')
    parser.add_argument('arguments', nargs='*', metavar='-- CTEST_ARGUMENT', help='more arguments for ctest')
    args = parser.parse_args(argv)
    if not (args.build / CONTROL).is_file():
        parser.error(f'{args.build / CONTROL} is missing: build with -DDRIVELINK_SANITIZE=address or thread')
    return run(args.build.resolve(), args.parallel, args.arguments)


if __name__ == '__main__':
    sys.exit(main())
