#!/usr/bin/env python3
"""Run the tests of the scripts and generators: the `tools` check.

    python tools/unit_tests.py                  # every test file, a few at a time
    python tools/unit_tests.py test_doctor      # the files whose name has this text
    python tools/unit_tests.py resolves_that    # else the tests whose name has it
    python tools/unit_tests.py --list

Each file runs in its own process, with this PC's bench settings hidden
(validation/plans.py, unit_test_env). A file or a filter that runs no test fails.

The other test folders have their own check: tools/tests/dup (`dup`),
tools/tests/hil (`hil-unit`) and tools/tests/repo (`gen` and `docs`).
"""
import argparse
import concurrent.futures
import dataclasses
import os
import re
import subprocess
import sys
import time

from validation import config, plans

# (folder, the top folder its modules import from)
FOLDERS = (
    ('tools/tests', 'tools/tests'),
    ('tools/tests/validate_tests', 'tools/tests'),
    ('tools/gen/tests', 'tools/gen/tests'),
    ('tools/genlib/tests', 'tools/genlib/tests'),
    ('tools/handbook/tests', 'tools/handbook/tests'),
    ('tools/hwcaps/tests', 'tools/hwcaps/tests'),
)
# Started first, so none of them is left running alone at the end.
SLOWEST = ('tools/tests/test_agent_docs.py', 'tools/hwcaps/tests/test_gen.py',
           'tools/tests/validate_tests/test_state.py', 'tools/tests/test_release.py',
           'tools/tests/test_bench_fw.py', 'tools/gen/tests/test_gen.py')
MAX_JOBS = 4
RAN = re.compile(r'^Ran (\d+) tests? in ', re.MULTILINE)


@dataclasses.dataclass(frozen=True)
class TestFile:
    path: str  # from the repository root
    top: str


@dataclasses.dataclass(frozen=True)
class Result:
    file: TestFile
    seconds: float
    tests: int
    code: int
    output: str

    @property
    def empty(self):
        """It ran, but no test: unittest's exit code is 5 then, or 0 before Python 3.12."""
        return self.code in (0, 5) and self.tests == 0

    @property
    def passed(self):
        return self.code == 0 and self.tests > 0


def test_files(root=config.ROOT, folders=FOLDERS):
    """Every test file, the slowest first."""
    found = [TestFile(path.relative_to(root).as_posix(), top)
             for folder, top in folders for path in sorted((root / folder).glob('test_*.py'))]
    return sorted(found, key=lambda file: SLOWEST.index(file.path) if file.path in SLOWEST else len(SLOWEST))


def select(files, text, root=config.ROOT):
    """(files, unittest's -k pattern): the files named by `text`, else those with a test or class it names."""
    if not text:
        return files, None
    named = [file for file in files if text in file.path]
    if named:
        return named, None
    name = re.compile(rf'^\s*(?:def (?=test)|class )\w*{re.escape(text)}', re.MULTILINE)
    return [file for file in files if name.search((root / file.path).read_text(encoding='utf-8'))], text


def discovery_args(file):
    folder, _, name = file.path.rpartition('/')
    return ['discover', '-s', folder, '-t', file.top, '-p', name]


def run_file(file, pattern=None, root=config.ROOT):
    argv = [sys.executable, '-m', 'unittest', *discovery_args(file)]
    if pattern:
        argv += ['-k', pattern]
    started = time.monotonic()
    done = subprocess.run(argv, cwd=root, env=plans.unit_test_env(), stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    output = done.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')
    ran = RAN.findall(output)
    return Result(file, time.monotonic() - started, int(ran[-1]) if ran else 0, done.returncode, output)


def run(files, pattern=None, jobs=MAX_JOBS, root=config.ROOT, out=None):
    """Run the files, a failure's output with it. Returns the exit code.

    With a `pattern` a file may run no test (a class it names can have none), but not every file."""
    out = out or sys.stdout
    started = time.monotonic()
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for future in concurrent.futures.as_completed([pool.submit(run_file, file, pattern, root) for file in files]):
            result = future.result()
            results.append(result)
            verdict = 'ok' if result.passed else 'NO TESTS RAN' if result.empty else 'FAILED'
            print(f'{verdict:<6} {result.file.path} ({result.tests} tests, {result.seconds:.1f} s)', file=out, flush=True)
            if not (result.passed or result.empty):
                print(result.output, file=out, flush=True)
    may_be_empty = pattern and any(result.tests for result in results)
    failed = sorted(result.file.path for result in results
                    if not (result.passed or result.empty and may_be_empty))
    print(f'{sum(result.tests for result in results)} tests in {len(results)} files, '
          f'{time.monotonic() - started:.1f} s, {jobs} at a time', file=out)
    if failed:
        print(f"FAILED: {', '.join(failed)}", file=out, flush=True)
    return 1 if failed else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('filter', nargs='?', default='', help="text in a file's path, or else in a test's name")
    parser.add_argument('--jobs', type=int, default=min(MAX_JOBS, os.cpu_count() or 1),
                        help=f'test files at a time (default: up to {MAX_JOBS})')
    parser.add_argument('--list', action='store_true', help='list the test files and exit')
    args = parser.parse_args(argv)
    if args.jobs < 1:
        parser.error('--jobs must be at least 1')
    sys.stdout.reconfigure(errors='replace')
    files, pattern = select(test_files(), args.filter)
    if not files:
        print(f'ERROR: no test file or test has {args.filter!r} in its name', file=sys.stderr)
        return 1
    if args.list:
        print('\n'.join(file.path for file in files))
        return 0
    return run(files, pattern, args.jobs)


if __name__ == '__main__':
    sys.exit(main())
