#!/usr/bin/env python3
"""clang-tidy on the C++ of the firmware and the shared libraries: the check `clang-tidy`.

    python tools/tidy.py                                  # every product file, as CI does
    python tools/tidy.py protocol/src/link.cpp ...        # only these
    python tools/tidy.py --jobs 4

It configures the native, aux native, H723 and F411 builds in build/tidy/, without
building them, and analyses each product file of firmware/, aux_controller/, protocol/
and hwcaps/ once, in the first of these builds that compiles it (static_analysis/D-57).
A file that includes a header of one MCU family is analysed in every build that has it.
Each finding is printed as `file:line: rule: message` with the rule's document, also
those in our headers. After them it lists the functions above the complexity limit,
which fail nothing yet.

The rules are in .clang-tidy (static_analysis/D-55). The program's version and hashes
are in tools/tidy.json: the first run downloads it to ~/.cache/drivelink/clang-tidy
(static_analysis/D-58). Standard library only; needs CMake, Ninja, GCC and the pinned
Arm GCC, and for a file of the native builds no Arm GCC.

Exit 0 with no finding, 1 with findings, 2 when a file doesn't compile, no build has a
product file, or a program is missing or crashes.
"""
from concurrent.futures import ThreadPoolExecutor
import dataclasses
import functools
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

from lint import VENDORED, Finding, LintError, command_line, listed_files, relative_paths
from pinned_download import DownloadError, fetch
from validation import config, plans, state

ROOT = Path(__file__).resolve().parent.parent
PINS = Path(__file__).resolve().with_name('tidy.json')
HOW_TO_SUPPRESS = 'docs/development.md#suppressing-a-finding'
RULE_DOCS = 'https://clang.llvm.org/extra/clang-tidy/checks/'
TIMEOUT_S = 600
LOCK_TIMEOUT_S = 300     # another run in this checkout configures; that takes seconds

FOLDERS = ('aux_controller/', 'firmware/', 'hwcaps/', 'protocol/')
SOURCES = ('.c', '.cc', '.cpp', '.cxx')
# Not our product code: generated headers, tests (static_analysis/D-16), build folders.
LEFT_OUT = frozenset({'build', 'gen', 'test', 'tests'})
# What only ESP-IDF builds, whose own clang is an older version (static_analysis/D-57).
ESP_IDF_ONLY = (
    'aux_controller/runtime/idf/', 'aux_controller/targets/esp32s3/',
    'firmware/platforms/esp_idf/', 'firmware/targets/esp32s3/',
)
REPORTED_ONLY = 'readability-function-cognitive-complexity'   # its limit blocks from Q7 on (static_analysis/D-4)


class TidyError(Exception):
    """A file can't be analysed, or a program is missing or crashed."""


# --- The builds ----------------------------------------------------------------

def native(source, *options):
    return lambda folder: plans.cmake_native_steps(source, '1', options, folder)


def stm32(source, *defines):
    return lambda folder: plans.stm32_build_plan('1', source, folder, defines)


# In this order; the last ones are there for the files that depend on an option.
BUILDS = {
    'native': native('firmware/test/native', f'-DPython3_EXECUTABLE={config.python()}'),
    'aux-native': native('aux_controller/test/native'),
    'h723': stm32(config.FW_H723, 'DRIVELINK_H723_BENCH_STARTUP=off'),
    'f411-spi': stm32(config.AUX_F411, 'DRIVELINK_F411_BENCH_STARTUP=off', 'DRIVELINK_F411_LINK=spi'),
    'f411-i2c': stm32(config.AUX_F411, 'DRIVELINK_F411_BENCH_STARTUP=off', 'DRIVELINK_F411_LINK=i2c'),
    'h723-selftest': stm32(config.FW_H723, 'DRIVELINK_H723_BENCH_STARTUP=selftest'),
}


@dataclasses.dataclass(frozen=True)
class Database:
    build: str
    env: dict
    commands: dict      # {repo-relative file: its entry}


def relative(root, path):
    """A path as the repo writes it, or None outside the repo (or on another drive)."""
    try:
        name = PurePosixPath(*Path(os.path.relpath(path, root)).parts).as_posix()
    except ValueError:
        return None
    return None if name == '..' or name.startswith('../') else name


def read_database(root, text):
    """{file: entry} of a compile_commands.json. Two targets can compile a file: the first one counts."""
    commands = {}
    for entry in json.loads(text):
        name = relative(root, os.path.join(entry['directory'], entry['file']))
        if name:
            commands.setdefault(name, entry)
    return commands


def configure(root, build):
    """Configure one build in build/tidy/ and read its compilation database."""
    folder = f'build/tidy/{build}'
    try:
        step = BUILDS[build](folder)[0]
    except config.Unavailable as error:
        raise TidyError(f'{build}: {error}') from None
    env = {**(step.env or os.environ), 'PWD': str(root)}     # CMake takes its paths from PWD, which can be a link
    argv = [shutil.which(step.argv[0], path=env.get('PATH')) or step.argv[0], *step.argv[1:],
            '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DCMAKE_C_COMPILER_LAUNCHER=', '-DCMAKE_CXX_COMPILER_LAUNCHER=']
    done = subprocess.run(argv, cwd=root, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
    if done.returncode:
        raise TidyError(f'{build}: CMake ended with {done.returncode}:\n'
                        + done.stdout.decode('utf-8', 'replace').strip()[-3000:])
    return Database(build, env, read_database(root, (root / folder / 'compile_commands.json').read_text(encoding='utf-8')))


# --- The files -----------------------------------------------------------------

def ours(name):
    """Whether a source file or header is product code this check covers."""
    return (name.startswith(FOLDERS) and not name.startswith(VENDORED)
            and LEFT_OUT.isdisjoint(PurePosixPath(name).parts[:-1]))


def product_files(names):
    return [name for name in names if ours(name) and PurePosixPath(name).suffix in SOURCES]


INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


def family_sources(root, files, names):
    """The files that include a header of an MCU family (family/<family>/): each build can give them another one."""
    headers = {PurePosixPath(name).name for name in names if '/family/' in name and name.endswith(('.h', '.hpp'))}
    return {name for name in files if headers.intersection(
        PurePosixPath(found).name for found in INCLUDE.findall((root / name).read_text(encoding='utf-8', errors='replace')))}


def assign(wanted, databases, everywhere=frozenset()):
    """([(file, database)] with the first database that has each file, or all of them for a file of
    `everywhere`; the files that none has)."""
    left, chosen = list(wanted), []
    repeated = [name for name in wanted if name in everywhere]
    for database in databases:
        chosen += [(name, database) for name in dict.fromkeys((*left, *repeated)) if name in database.commands]
        left = [name for name in left if name not in database.commands]
        if not left and not repeated:
            break       # before `databases` configures a build that no file needs
    return chosen, left


def coverage_problems(files, left):
    """What is wrong with the product files that no build has: only those of the ESP-IDF folders may be left."""
    problems = [f'{name}: none of the builds compiles it. Add it to the native tests, or its build to BUILDS '
                'in tools/tidy.py' for name in left if not name.startswith(ESP_IDF_ONLY)]
    for folder in ESP_IDF_ONLY:
        if not any(name.startswith(folder) for name in left):
            found = 'the other builds compile all of its files' if any(name.startswith(folder) for name in files) \
                else 'it has no product file'
            problems.append(f'{folder} in ESP_IDF_ONLY of tools/tidy.py: {found}; remove the entry')
    return problems


# --- The program ---------------------------------------------------------------

def pins():
    data = json.loads(PINS.read_text(encoding='utf-8'))
    return data['version'], data['wheels']


def program(home=None):
    """clang-tidy at the pinned version, downloaded when it isn't there."""
    version, wheels = pins()
    system = f'{platform.system()}-{platform.machine()}'.lower()
    if system not in wheels:
        raise TidyError(f'tools/tidy.json has no clang-tidy for {system}, only for {", ".join(wheels)}')
    folder = (home or Path.home()) / '.cache/drivelink/clang-tidy' / version
    path = folder / 'clang_tidy/data/bin' / ('clang-tidy.exe' if system.startswith('windows') else 'clang-tidy')
    if path.is_file():
        return path
    folder.parent.mkdir(parents=True, exist_ok=True)
    # Beside its place, so that the rename at the end is one step: an interrupted download leaves nothing usable.
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix=f'.{version}-') as scratch:
        wheel = Path(scratch) / 'clang-tidy.whl'
        print(f'clang-tidy: downloading {version} to {folder}', flush=True)
        fetch(wheels[system]['url'], wheel, wheels[system]['sha256'], 'tools/tidy.json')
        with zipfile.ZipFile(wheel) as archive:
            archive.extractall(Path(scratch) / 'out')
        unpacked = Path(scratch) / 'out' / path.relative_to(folder)
        unpacked.chmod(0o755)
        try:
            if folder.exists() and not path.is_file():      # incomplete: a virus scanner took the program, say
                folder.rename(Path(scratch) / 'incomplete')
            (Path(scratch) / 'out').rename(folder)
        except OSError:
            if not path.is_file():      # else another run was faster
                raise
    return path


def own_headers(clang_tidy):
    """The folder of the headers that come with clang, such as stddef.h."""
    found = sorted((clang_tidy.parent.parent / 'lib/clang').glob('*/include'))
    if len(found) != 1:
        raise TidyError(f'{clang_tidy}: expected one folder of clang\'s headers beside it, found {len(found)}')
    return found[0]


# --- One file ------------------------------------------------------------------

GCC_HEADERS = re.compile(r'/lib/gcc/[^/]+/[^/]+/include$')


def compiler_flags(command):
    """(compiler, the flags that decide where it looks for its headers) of a compile command."""
    words = [word.strip('"') for word in shlex.split(command, posix=not config.WINDOWS)]
    return words[0], tuple(word for word in words[1:] if word.startswith(('-m', '-specs=', '--specs=')))


def parse_search(text):
    """The include folders in the output of `gcc -E -v`."""
    found = re.search(r'#include <\.\.\.> search starts here:\n(.*?)\nEnd of search list', text.replace('\r', ''), re.DOTALL)
    return [line.strip().replace('\\', '/') for line in found[1].splitlines()] if found else []


def ask(argv, env):
    """What a compiler prints, in English."""
    done = subprocess.run(argv, env={**env, 'LC_ALL': 'C'}, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
    if done.returncode:
        raise TidyError(f'`{" ".join(argv)}` ended with {done.returncode}')
    return done.stdout.decode('utf-8', 'replace')


class Compilers:
    """What clang has to be told to read a file as the GCC of its build does."""

    def __init__(self, headers):
        self.headers = headers.as_posix()
        self.arguments = functools.lru_cache(maxsize=None)(self._arguments)

    def _arguments(self, compiler, flags, language, env):
        env = dict(env)
        folders = parse_search(ask([compiler, *flags, '-x', language, '-E', '-v', '-'], env))
        if not folders:
            raise TidyError(f'{compiler} did not print its include folders')
        # GCC's own headers use its built-in functions, so clang's take their place.
        folders = [self.headers if GCC_HEADERS.search(os.path.normpath(folder).replace('\\', '/')) else folder
                   for folder in folders]
        return (f'--extra-arg-before=--target={ask([compiler, "-dumpmachine"], env).strip()}',
                '--extra-arg-before=-nostdinc', *(['--extra-arg-before=-nostdinc++'] if language == 'c++' else []),
                *(f'--extra-arg=-isystem{folder}' for folder in folders),
                '--extra-arg=-Wno-everything')      # the compilers own the warnings (static_analysis/D-22)

    def of(self, name, database):
        entry = database.commands[name]
        command = entry.get('command') or shlex.join(entry['arguments'])
        return self.arguments(*compiler_flags(command), 'c' if name.endswith('.c') else 'c++',
                              tuple(sorted(database.env.items())))


FINDING = re.compile(r'(?P<file>.+?):(?P<line>\d+):\d+: (?:warning|error): (?P<message>.*) \[(?P<rule>[\w.,-]+)\]')
UNREAD = re.compile(r'(?!\s*\d*\s*\|)(?:.*: )?(?:warning|error): ')      # a line like a finding, not of the quoted source


def rule_document(rule):
    group, _, rest = rule.partition(',')[0].partition('-')
    if rule.startswith('clang-analyzer-'):
        group, rest = 'clang-analyzer', rule.removeprefix('clang-analyzer-')
    return f'{RULE_DOCS}{group}/{rest}.html; to suppress it: {HOW_TO_SUPPRESS}'


def parse(root, text):
    """The findings in our code in clang-tidy's output."""
    findings = set()
    for line in text.splitlines():
        if match := FINDING.fullmatch(line):
            name = relative(root, match['file'])
            if name and ours(name):
                findings.add(Finding(name, int(match['line']), match['rule'], match['message'], rule_document(match['rule'])))
        elif UNREAD.match(line):
            raise TidyError(f'tools/tidy.py cannot read this line of clang-tidy: {line}')
    return findings


def analyse(root, clang_tidy, compilers, folder, name, database):
    """The findings of one file; `folder` is that of write_commands."""
    argv = [str(clang_tidy), '--quiet', f'--config-file={root / ".clang-tidy"}', '-p',
            str(folder / database.build),
            # Every header; `ours` picks those that count, wherever the checkout is.
            '--header-filter=.*', '--exclude-header-filter=', *compilers.of(name, database), str(root / name)]
    done = subprocess.run(argv, cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=TIMEOUT_S)
    out, err = (stream.decode('utf-8', 'replace') for stream in (done.stdout, done.stderr))
    if done.returncode:
        wrong = [line for line in out.splitlines() if ': error: ' in line or line.startswith('error: ')]
        said = '\n'.join(f'    {line}' for line in (wrong or f'{out}\n{err}'.strip().splitlines()[-20:])[:20])
        raise TidyError(f'{name} ({database.build} build): clang-tidy ended with {done.returncode}\n{said}')
    return parse(root, out)


# --- The run -------------------------------------------------------------------

def check_rules(root, clang_tidy):
    """A rule that this version doesn't have would find nothing without a word."""
    done = subprocess.run([str(clang_tidy), '--verify-config', f'--config-file={root / ".clang-tidy"}'],
                          stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if done.returncode:
        raise TidyError('.clang-tidy: ' + done.stdout.decode('utf-8', 'replace').strip())


def write_commands(target, chosen):
    """A compilation database per build with one entry per file, since clang-tidy analyses a file once per entry.
    Each run has a folder of its own: without its entry a file would be analysed with the flags of another."""
    for database in {database.build: database for _, database in chosen}.values():
        folder = target / database.build
        folder.mkdir(parents=True, exist_ok=True)
        (folder / 'compile_commands.json').write_text(json.dumps(
            [database.commands[name] for name, used in chosen if used is database]), encoding='utf-8')


def run(root, only, jobs):
    """(findings, complex functions, errors, how many files were analysed)."""
    names = listed_files(root)
    files = product_files(names)
    files = [name for name in files if (root / name).is_file()]     # a deleted one stays in git's list until the commit
    if unknown := [name for name in only if name not in files]:
        raise TidyError(f'not a product source file of {", ".join(FOLDERS)}: {", ".join(unknown)}')
    if skipped := [name for name in only if name.startswith(ESP_IDF_ONLY)]:
        raise TidyError(f'only ESP-IDF builds {", ".join(skipped)}, which this check does not cover')
    (root / 'build/tidy').mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root / 'build/tidy', prefix='commands-') as scratch, ThreadPoolExecutor(jobs) as pool:
        wanted = only or files
        with state.lock_file(root / 'build/tidy/configure.lock', timeout=LOCK_TIMEOUT_S):
            # All at once for everything; for a few files one after the other, until each of them is found.
            configured = map(functools.partial(configure, root), BUILDS) if only \
                else list(pool.map(functools.partial(configure, root), BUILDS))
            chosen, left = assign(wanted, configured, family_sources(root, wanted, names))
        errors = [f'{name}: none of the builds compiles it' for name in left] if only else coverage_problems(files, left)
        clang_tidy = program()
        check_rules(root, clang_tidy)
        write_commands(Path(scratch), chosen)
        compilers, findings = Compilers(own_headers(clang_tidy)), set()
        for future in [pool.submit(analyse, root, clang_tidy, compilers, Path(scratch), *pair) for pair in chosen]:
            try:
                findings |= future.result()
            except (TidyError, OSError, subprocess.SubprocessError) as error:
                errors.append(str(error))
    complexity = {finding for finding in findings if finding.rule == REPORTED_ONLY}
    return sorted(findings - complexity), sorted(complexity), errors, len({name for name, _ in chosen})


def main(argv=None, root=ROOT):
    parser = command_line(__doc__)
    parser.add_argument('files', nargs='*', metavar='FILE', help='source files to analyse (default: every product file)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1, help='files at the same time (default: %(default)s)')
    args = parser.parse_args(argv)
    started = time.monotonic()
    try:
        findings, complexity, errors, count = run(root, list(dict.fromkeys(relative_paths(root, args.files))),
                                                  max(1, args.jobs))
    except (TidyError, DownloadError, LintError, OSError, ValueError, zipfile.BadZipFile) as error:
        print(f'clang-tidy: error: {error}', file=sys.stderr)
        return 2
    for finding in findings:
        print(finding)
    if complexity:
        print('Functions above the complexity limit, which fail nothing yet:')
        for finding in complexity:
            print(f'    {finding.file}:{finding.line}: {finding.message}')
    sys.stdout.flush()
    for error in errors:
        print(f'clang-tidy: error: {error}', file=sys.stderr)
    print(f'clang-tidy: {len(findings) or "no"} finding{"" if len(findings) == 1 else "s"} in {count} files '
          f'({time.monotonic() - started:.0f} s)')
    return 2 if errors else 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
