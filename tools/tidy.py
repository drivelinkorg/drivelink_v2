#!/usr/bin/env python3
"""clang-tidy on our C++: the checks `clang-tidy`, `clang-tidy-host` and `clang-tidy-ros`.

    python tools/tidy.py                                  # the firmware and the shared libraries
    python tools/tidy.py --area host                      # the host build; `ros` for host/ros
    python tools/tidy.py protocol/src/link.cpp ...        # only these files, whatever their area
    python tools/tidy.py --jobs 4

An area has builds, which are configured in build/tidy/ without building them. Each product
file of the area is analysed once, in the first of its builds that compiles it:

    firmware   firmware/, aux_controller/, protocol/ and hwcaps/ in the native, aux native,
               H723 and F411 builds (static_analysis/D-57). A file that includes a header of
               one MCU family is analysed in every build that has it.
    host       host/ in the superbuild, with the GUI. Linux has the agent, and Windows the
               code of its own branches.
    ros        host/ros, on Linux with ROS 2 (static_analysis/D-64)

Each finding is printed as `file:line: rule: message` with the rule's document, also
those in our headers. A function above the complexity limit is one of them, but in the
folders of NOT_SPLIT_YET: those are listed at the end and fail nothing yet.

The rules are in .clang-tidy (static_analysis/D-55). The program's version and hashes
are in tools/tidy.json: the first run downloads it to ~/.cache/drivelink/clang-tidy
(static_analysis/D-58). Standard library only; needs CMake, Ninja, GCC and the pinned
Arm GCC, and for a file of the native builds no Arm GCC. The other areas need what
their check in development.md names.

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
from validation import config, plans, state, toolchains

ROOT = Path(__file__).resolve().parent.parent
PINS = Path(__file__).resolve().with_name('tidy.json')
HOW_TO_SUPPRESS = 'docs/development.md#suppressing-a-finding'
RULE_DOCS = 'https://clang.llvm.org/extra/clang-tidy/checks/'
TIMEOUT_S = 600
LOCK_TIMEOUT_S = 300     # another run in this checkout configures; that takes seconds

SOURCES = ('.c', '.cc', '.cpp', '.cxx')
# Not our product code: generated headers, tests (static_analysis/D-16), build folders.
LEFT_OUT = frozenset({'build', 'gen', 'test', 'tests'})
COMPLEXITY = 'readability-function-cognitive-complexity'
# Where functions above the limit are not split yet, so it only reports them. The phase that
# splits them removes the folder here (static_analysis/D-67).
NOT_SPLIT_YET = ('aux_controller/', 'firmware/', 'hwcaps/', 'protocol/',     # Q7c
                 'host/libdrivelink/',                                       # Q7b
                 'host/ros/',                                                # Q7d
                 'host/gui/')                                                # Q7e


class TidyError(Exception):
    """A file can't be analysed, or a program is missing or crashed."""


# --- The areas and their builds ------------------------------------------------

def native(source, *options):
    return lambda folder: plans.cmake_native_steps(source, '1', options, folder)


def stm32(source, *defines):
    return lambda folder: plans.stm32_build_plan('1', source, folder, defines)


def host(folder):
    return [plans.host_configure('windows-mingw' if config.WINDOWS else 'linux', toolchains.host_env(),
                                 ('-DBUILD_TESTING=OFF',), folder)]


def ros(package):
    return lambda folder: [plans.ros_configure(package, folder)]


@dataclasses.dataclass(frozen=True)
class Area:
    folders: tuple
    builds: dict            # {name: its configure steps}, in the order in which a file looks for its build
    not_built: tuple = ()   # the folders whose files none of the builds compiles
    reason: str = ''        # why


# The most specific folder first: a file belongs to the first area that has it.
AREAS = {
    'ros': Area(('host/ros/',), {package: ros(package) for package in ('drivelink_hardware', 'drivelink_bringup')}),
    # A PC has both builds, of Windows and in WSL, so they need folders of their own.
    'host': Area(('host/',), {'host-windows' if config.WINDOWS else 'host': host},
                 ('host/agent/',) if config.WINDOWS else (), 'only the Linux build has'),
    # The last builds are there for the files that depend on an option.
    'firmware': Area(('aux_controller/', 'firmware/', 'hwcaps/', 'protocol/'), {
        'native': native('firmware/test/native', f'-DPython3_EXECUTABLE={config.python()}'),
        'aux-native': native('aux_controller/test/native'),
        'h723': stm32(config.FW_H723, 'DRIVELINK_H723_BENCH_STARTUP=off'),
        'f411-spi': stm32(config.AUX_F411, 'DRIVELINK_F411_BENCH_STARTUP=off', 'DRIVELINK_F411_LINK=spi'),
        'f411-i2c': stm32(config.AUX_F411, 'DRIVELINK_F411_BENCH_STARTUP=off', 'DRIVELINK_F411_LINK=i2c'),
        'h723-selftest': stm32(config.FW_H723, 'DRIVELINK_H723_BENCH_STARTUP=selftest'),
        # ESP-IDF's own clang is an older version (static_analysis/D-57).
    }, ('aux_controller/runtime/idf/', 'aux_controller/targets/esp32s3/',
        'firmware/platforms/esp_idf/', 'firmware/targets/esp32s3/'), 'only ESP-IDF builds'),
}
BUILDS = {name: build for area in AREAS.values() for name, build in area.builds.items()}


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


def configure(root, out, build):
    """Configure one build in its folder of `out` and read its compilation database."""
    folder = f'{out.as_posix()}/{build}'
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

def area_of(name):
    return next((area for area, has in AREAS.items() if name.startswith(has.folders)), None)


def ours(name):
    """Whether a source file or header is product code that one of the areas covers."""
    return (area_of(name) is not None and not name.startswith(VENDORED)
            and LEFT_OUT.isdisjoint(PurePosixPath(name).parts[:-1]))


def product_files(names, area):
    return [name for name in names if ours(name) and area_of(name) == area and PurePosixPath(name).suffix in SOURCES]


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


def coverage_problems(area, files, left):
    """What is wrong with the product files that no build has: only those of the area's `not_built` may be left."""
    fix = {'firmware': 'Add it to the native tests, or its build to AREAS in tools/tidy.py',
           'host': 'Add it to a target of the superbuild', 'ros': 'Add it to a target of its package'}[area]
    not_built = AREAS[area].not_built
    problems = [f'{name}: none of the builds compiles it. {fix}' for name in left if not name.startswith(not_built)]
    for folder in not_built:
        if not any(name.startswith(folder) for name in left):
            found = 'the other builds compile all of its files' if any(name.startswith(folder) for name in files) \
                else 'it has no product file'
            problems.append(f'{folder} in `not_built` of tools/tidy.py: {found}; remove the entry')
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


def run(root, out, area, names, only, jobs):
    """(findings, complex functions that fail nothing yet, errors, how many files were analysed); `names` are the checkout's files."""
    place = root / out
    files = product_files(names, area)
    files = [name for name in files if (root / name).is_file()]     # a deleted one stays in git's list until the commit
    builds, not_built = AREAS[area].builds, AREAS[area].not_built
    if skipped := [name for name in only if name.startswith(not_built)]:
        raise TidyError(f'{AREAS[area].reason} {", ".join(skipped)}, which this check does not cover here')
    place.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=place, prefix='commands-') as scratch, ThreadPoolExecutor(jobs) as pool:
        wanted = only or files
        with state.lock_file(place / 'configure.lock', timeout=LOCK_TIMEOUT_S):
            # All at once for everything; for a few files one after the other, until each of them is found.
            configured = map(functools.partial(configure, root, out), builds) if only \
                else list(pool.map(functools.partial(configure, root, out), builds))
            chosen, left = assign(wanted, configured, family_sources(root, wanted, names))
        errors = [f'{name}: none of the builds compiles it' for name in left] if only else coverage_problems(area, files, left)
        clang_tidy = program()
        check_rules(root, clang_tidy)
        chosen.sort(key=lambda pair: -(root / pair[0]).stat().st_size)     # so that no large file runs alone at the end
        write_commands(Path(scratch), chosen)
        compilers, findings = Compilers(own_headers(clang_tidy)), set()
        for future in [pool.submit(analyse, root, clang_tidy, compilers, Path(scratch), *pair) for pair in chosen]:
            try:
                findings |= future.result()
            except (TidyError, OSError, subprocess.SubprocessError) as error:
                errors.append(str(error))
    complexity = {finding for finding in findings if finding.rule == COMPLEXITY and finding.file.startswith(NOT_SPLIT_YET)}
    return sorted(findings - complexity), sorted(complexity), errors, len({name for name, _ in chosen})


def main(argv=None, root=ROOT):
    parser = command_line(__doc__)
    parser.add_argument('files', nargs='*', metavar='FILE', help='source files to analyse (default: every product file)')
    parser.add_argument('--area', choices=sorted(AREAS), default='firmware',
                        help='what to analyse without a FILE (default: %(default)s)')
    parser.add_argument('--list', type=Path, metavar='LIST',
                        help='a list of the files of the checkout, where git cannot be asked: a Windows worktree in WSL')
    parser.add_argument('--write-list', type=Path, metavar='LIST', help='write that list and analyse nothing')
    parser.add_argument('--build', type=Path, default=Path('build/tidy'), metavar='DIR',
                        help='where the builds are configured (default: %(default)s)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1, help='files at the same time (default: %(default)s)')
    args = parser.parse_args(argv)
    started = time.monotonic()
    findings, complexity, errors, count = [], [], [], 0
    try:
        if args.write_list:
            args.write_list.parent.mkdir(parents=True, exist_ok=True)
            args.write_list.write_text('\n'.join(listed_files(root)) + '\n', encoding='utf-8', newline='\n')
            return 0
        names = args.list.read_text(encoding='utf-8').splitlines() if args.list else listed_files(root)
        only = list(dict.fromkeys(relative_paths(root, args.files)))
        if unknown := sorted(set(only) - {name for area in AREAS for name in product_files(names, area)}):
            raise TidyError(f'not a product source file: {", ".join(unknown)}')
        for area in sorted({area_of(name) for name in only} or {args.area}):
            found = run(root, args.build, area, names, [name for name in only if area_of(name) == area], max(1, args.jobs))
            findings, complexity, errors, count = (total + more for total, more in
                                                   zip((findings, complexity, errors, count), found, strict=True))
    except (TidyError, DownloadError, LintError, OSError, ValueError, zipfile.BadZipFile) as error:
        print(f'clang-tidy: error: {error}', file=sys.stderr)
        return 2
    for finding in findings:
        print(finding)
    if complexity:
        print('Functions above the complexity limit, which fail nothing yet in these folders:')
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
