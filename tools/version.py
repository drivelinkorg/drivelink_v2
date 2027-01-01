#!/usr/bin/env python3
"""The one DriveLink version, from the root VERSION file.

    python tools/version.py            # the full version of this checkout
    python tools/version.py --base     # the VERSION file's semver
    python tools/version.py --main     # the Main channel's version of this commit
    python tools/version.py --check    # the package.xml copies match and the listed
                                       # CMake builds take VERSION, F411 and H723 included

The full version is the base at a clean checkout of tag v<base>, otherwise
<base>+g<sha7>, with ".dirty" when tracked files changed. Without git it is the
base. A DRIVELINK_VERSION_FULL environment variable (<base>, <base>+<suffix> or
a Main version) wins: validate.py computes the version on Windows and passes it
to builds in WSL, whose git cannot read a Windows worktree.
cmake/DriveLinkVersion.cmake applies the same rules for CMake builds (firmware
PROJECT_VER, the host).

A build of the Main channel is <next patch>-main.<count>+g<sha7>, where <count>
is the number of commits reachable from it: 0.3.3-main.2982+g1234567 sorts
between the releases 0.3.2 and 0.3.3 (distribution/D-21). CI computes it once for a
push to main and passes it to every build in DRIVELINK_VERSION_FULL.
Standard library only.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SEMVER = re.compile(r'^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$')
MAIN = re.compile(r'((?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))-main\.([1-9]\d*)\+g([0-9a-f]{7})')
MAX_BYTES = 31  # the version field of both app descriptors (ESP-IDF's and ours)

# Files that must carry the base version literally (CMake reads VERSION itself).
PACKAGE_XML = ['protocol/package.xml', 'hwcaps/package.xml', 'host/libdrivelink/package.xml', 'host/ros/drivelink_hardware/package.xml',
               'host/ros/drivelink_bringup/package.xml']
# CMake projects that must take their version from cmake/DriveLinkVersion.cmake.
CMAKE_PROJECTS = ['protocol/CMakeLists.txt', 'hwcaps/CMakeLists.txt', 'host/libdrivelink/CMakeLists.txt',
                  'host/superbuild/CMakeLists.txt', 'host/ros/drivelink_hardware/CMakeLists.txt',
                  'host/ros/drivelink_bringup/CMakeLists.txt', 'fixture/CMakeLists.txt',
                  'aux_controller/targets/stm32f411/CMakeLists.txt', 'firmware/targets/stm32h723/CMakeLists.txt']
CMAKE_PROJECT_VER = ['firmware/targets/esp32s3/CMakeLists.txt', 'firmware/test/uart_comm/CMakeLists.txt',
                     'aux_controller/targets/esp32s3/CMakeLists.txt']
# Sources that must get the full version from DriveLinkVersion.cmake, per CMake file: the F411
# bootloaders' handoff (boot_main.cpp) and the app's descriptor and identity, and the H723 app's.
VERSION_SOURCES = {
    'aux_controller/targets/stm32f411/CMakeLists.txt': (
        'DRIVELINK_F411_VERSION', ['src/boot_main.cpp', 'src/app_descriptor.cpp', 'src/device_identity.cpp']),
    'firmware/targets/stm32h723/CMakeLists.txt': (
        'DRIVELINK_H723_VERSION',
        ['app/main.cpp', 'src/app_descriptor.cpp', 'src/device_identity.cpp', 'src/platform_hooks.cpp']),
}


def base(root=ROOT):
    text = (root / 'VERSION').read_text(encoding='utf-8').strip()
    if not SEMVER.match(text):
        raise ValueError(f'VERSION must be MAJOR.MINOR.PATCH, found {text!r}')
    return text


def _git(root, *args):
    try:
        done = subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True)
    except OSError:
        return None
    return done.stdout.strip() if done.returncode == 0 else None


def next_patch(version):
    """'0.3.2' -> '0.3.3'."""
    major, minor, patch = version.split('.')
    return f'{major}.{minor}.{int(patch) + 1}'


def channel(full_version):
    """The channel a full version belongs to: 'release', 'main', or 'dev' for any other build."""
    if SEMVER.match(full_version):
        return 'release'
    return 'main' if MAIN.fullmatch(full_version) else 'dev'


def main_version(root=ROOT, git=_git):
    """The Main channel's version of the checked-out commit, which must be clean and have its whole history."""
    sha = git(root, 'rev-parse', 'HEAD')
    if not sha:
        raise ValueError('a Main version needs git')
    if git(root, 'rev-parse', '--is-shallow-repository') != 'false':
        raise ValueError('a Main version counts the commits, and this clone is shallow: fetch the whole history')
    if git(root, 'status', '--porcelain', '--untracked-files=no') != '':
        raise ValueError('a Main version names a commit, and tracked files have changes')
    found = f'{next_patch(base(root))}-main.{git(root, "rev-list", "--count", "HEAD")}+g{sha[:7]}'
    if not MAIN.fullmatch(found) or len(found) > MAX_BYTES:
        raise ValueError(f'{found!r} is not a Main version of at most {MAX_BYTES} characters')
    return found


def commit(root=ROOT, git=_git, environ=os.environ):
    """The full hash of the checked-out commit. A DRIVELINK_COMMIT environment variable wins, for the
    builds that also get DRIVELINK_VERSION_FULL because their git can't read the checkout."""
    found = environ.get('DRIVELINK_COMMIT') or git(root, 'rev-parse', 'HEAD')
    if not found or not re.fullmatch(r'[0-9a-f]{40}', found):
        raise ValueError(f'no commit for this checkout (found {found!r})')
    return found


def full(root=ROOT, git=_git, environ=os.environ):
    """The base, or base+g<sha7>[.dirty] away from a clean v<base> tag."""
    version = base(root)
    given = environ.get('DRIVELINK_VERSION_FULL')
    if given:
        main = MAIN.fullmatch(given)
        if not (main and main[1] == next_patch(version)
                or re.fullmatch(re.escape(version) + r'(\+[0-9A-Za-z.]+)?', given)):
            raise ValueError(f'DRIVELINK_VERSION_FULL {given!r} does not extend VERSION {version}')
        return given
    sha = git(root, 'rev-parse', '--short=7', 'HEAD')
    if not sha:
        return version
    dirty = git(root, 'status', '--porcelain', '--untracked-files=no')
    tagged = git(root, 'tag', '--points-at', 'HEAD') or ''
    if dirty == '' and f'v{version}' in tagged.split():
        return version
    return f'{version}+g{sha}' + ('.dirty' if dirty else '')


def _is_full_version(text, variable):
    """variable is DRIVELINK_VERSION_FULL, or the CMake text only ever set()s it to that.

    The H723 build goes through a variable so that its bench variant can append to the version."""
    if variable == 'DRIVELINK_VERSION_FULL':
        return True
    values = re.findall(r'\bset\(\s*' + re.escape(variable) + r'\s+([^)]*?)\s*\)', text)
    return bool(values) and all(value == '"${DRIVELINK_VERSION_FULL}"' for value in values)


def check(root=ROOT):
    """Problems as readable lines; empty when every consumer agrees."""
    try:
        version = base(root)
    except (OSError, ValueError) as error:
        return [str(error)]
    problems = []
    for path in PACKAGE_XML:
        found = re.findall(r'<version>([^<]*)</version>', (root / path).read_text(encoding='utf-8'))
        if found != [version]:
            problems.append(f'{path}: <version> is {found or "missing"}, VERSION is {version}')
    for path in CMAKE_PROJECTS:
        text = (root / path).read_text(encoding='utf-8')
        if 'DriveLinkVersion.cmake' not in text or not re.search(r'project\([^)]*VERSION \$\{DRIVELINK_VERSION\}', text):
            problems.append(f'{path}: project() must take VERSION ${{DRIVELINK_VERSION}} from DriveLinkVersion.cmake')
        if re.search(r'VERSION \d+\.\d+\.\d+ COMPATIBILITY', text):
            problems.append(f'{path}: a literal package version; use ${{DRIVELINK_VERSION}}')
    for path in CMAKE_PROJECT_VER:
        text = (root / path).read_text(encoding='utf-8')
        if 'DriveLinkVersion.cmake' not in text or 'PROJECT_VER "${DRIVELINK_VERSION_FULL}"' not in text:
            problems.append(f'{path}: PROJECT_VER must come from DriveLinkVersion.cmake')
    for path, (define, sources) in VERSION_SOURCES.items():
        text = (root / path).read_text(encoding='utf-8')
        pattern = r'set_source_files_properties\(([^)]*?)PROPERTIES COMPILE_DEFINITIONS "' + define
        given = re.search(pattern + r'=\\"\$\{(\w+)\}\\""', text)
        if not given or not _is_full_version(text, given.group(2)):
            problems.append(f'{path}: {define} must be set to DRIVELINK_VERSION_FULL')
            continue
        problems += [f'{path}: {source} must get {define}' for source in sources if source not in given.group(1).split()]
    return problems


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--base', action='store_true', help='print the VERSION file')
    group.add_argument('--main', action='store_true', help="print the Main channel's version of this commit")
    group.add_argument('--check', action='store_true', help='every consumer names VERSION')
    args = parser.parse_args(argv)
    if args.check:
        problems = check()
        for line in problems:
            print(line, file=sys.stderr)
        if not problems:
            print(f'version {base()}: every consumer matches')
        return 1 if problems else 0
    if args.main:
        try:
            print(main_version())
        except ValueError as error:
            print(error, file=sys.stderr)
            return 1
        return 0
    print(base() if args.base else full())
    return 0


if __name__ == '__main__':
    sys.exit(main())
