#!/usr/bin/env python3
"""CodeQL on the repository's own code: the checks `codeql` and `codeql-cpp`.

    python3 tools/codeql.py install              # CodeQL for Python, JavaScript and workflows
    python3 tools/codeql.py run                  # analyse all three
    python3 tools/codeql.py install cpp
    python3 tools/codeql.py run cpp              # the C++, without a build; some minutes

It analyses the files git tracks and the new ones it doesn't ignore, with CodeQL's
`security-extended` rules (static_analysis/D-49), and prints each finding as
`file:line: rule: message` with the rule's document below it. Vendored code is only
read where C++ includes it, and its findings are left out.

A comment on the line above a finding suppresses it: `codeql[py/some-rule] the reason`.
One that matches no finding is a finding itself, but for the C++ only a note
(static_analysis/D-54).

The version and the hash of each language's download are in tools/codeql.json
(static_analysis/D-51). `install` unpacks them in ~/.cache/drivelink/codeql. Linux on
x86-64 only; on Windows tools/validate.py runs it in WSL. Standard library only.

Exit 0 with no finding, 1 with findings, 2 when CodeQL is missing, crashes or can't read
a file; of the C++ it must read three quarters.
"""
from concurrent.futures import ThreadPoolExecutor
import dataclasses
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.parse
import urllib.request

from lint import VENDORED, Finding, LintError, command_line, listed_files

ROOT = Path(__file__).resolve().parent.parent
PINS = Path(__file__).resolve().with_name('codeql.json')
URL = 'https://github.com/github/codeql-action/releases/download/codeql-bundle-v{version}/{name}'
SUITE = 'security-extended'
HOW_TO_SUPPRESS = 'docs/development.md#suppressing-a-finding'
NOT_OURS = (*VENDORED, 'guide/vendor/')
TIMEOUT_S = 1800
DOWNLOAD_TRIES = 3


class CodeqlError(Exception):
    """CodeQL is missing, crashed or didn't read what it should."""

    def __init__(self, message, output=''):
        super().__init__(message)
        self.output = output   # what CodeQL said, which can name findings


@dataclasses.dataclass(frozen=True)
class Language:
    suffixes: tuple
    help: str                  # its folder in CodeQL's documentation of the rules
    also: tuple = ()           # files it reads besides, by name: settings of the project
    folders: tuple = ('',)     # only below these
    vendored: tuple = ()       # vendored files that ours need, by suffix
    options: tuple = ()        # of `codeql database create`
    enough: float = 1.0        # the part of the files it must read, or the run is an error
    exact: bool = True         # two runs agree; if not, an unused suppression is only a note


LANGUAGES = {
    'python': Language(('.py',), 'python'),
    'javascript': Language(('.js', '.mjs', '.cjs', '.jsx', '.ts', '.tsx', '.html'), 'javascript',
                           also=('package.json', 'tsconfig.json')),
    'actions': Language(('.yml', '.yaml'), 'actions', folders=('.github/workflows/', '.github/actions/')),
    # Without a build CodeQL guesses the compiler's options. A file of one microcontroller, whose SDK isn't
    # here, can be beyond it, so the run says how many it read: 84 % on GitHub's runner, 92 % on a PC. A header
    # can get lost in one run and not in the next, and findings with it.
    'cpp': Language(('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx'), 'cpp',
                    vendored=('.h', '.hpp'), options=('--build-mode=none',),
                    enough=0.75, exact=False),
}
PULL_REQUEST = ('python', 'javascript', 'actions')   # the default: what blocks a pull request


# --- The files ---------------------------------------------------------------

def wanted(language, name):
    """Whether this language's analysis reads the file."""
    path = PurePosixPath(name)
    if not name.startswith(language.folders):
        return False
    if name.startswith(NOT_OURS):
        return path.suffix.lower() in language.vendored
    return path.suffix.lower() in language.suffixes or path.name in language.also


def ours(language, names):
    """The first-party source files among `names`."""
    return {name for name in names if not name.startswith(NOT_OURS)
            and PurePosixPath(name).suffix.lower() in language.suffixes}


def stage(root, names, folder):
    """Copy the files, so that CodeQL sees neither build folders nor what git ignores."""
    copied = []
    for name in names:
        source = root / name
        if source.is_symlink() or not source.is_file():   # deleted files stay in git's list until the commit
            continue
        target = folder / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        copied.append(name)
    return copied


# --- Suppressions ------------------------------------------------------------

MARKER = re.compile(r'^\s*(?:#|//)\s*codeql\s*\[(?P<rules>[^\]]*)\]', re.IGNORECASE)


def markers(text):
    """{line it covers: rules}. lint checks that each has a rule and a reason."""
    return {number + 1: {rule.strip() for rule in match['rules'].split(',') if rule.strip()}
            for number, line in enumerate(text.splitlines(), 1) if (match := MARKER.match(line))}


def suppress(findings, texts):
    """(findings left, markers that cover none as findings, how many were suppressed). `texts` is {file: source}."""
    covered = {(name, line, rule) for name, text in texts.items()
               for line, rules in markers(text).items() for rule in rules}
    left = [finding for finding in findings if (finding.file, finding.line, finding.rule) not in covered]
    used = {(finding.file, finding.line, finding.rule) for finding in findings}
    unused = [Finding(name, line - 1, 'unused-suppression', f'`codeql[{rule}]` matches no finding on the next line',
                      f'remove it, or see {HOW_TO_SUPPRESS}') for name, line, rule in covered - used]
    return left, unused, len(findings) - len(left)


# --- CodeQL's results --------------------------------------------------------

NOT_PARSED = ('/syntax-error', '/parse-error', '/extraction-errors', '/extraction-warnings')
LINK = re.compile(r'\[([^\]]*)\]\(\d+\)')     # a link to a related place


def place(item):
    """(file, line) of a result or a notification."""
    where = item['locations'][0]['physicalLocation']
    return urllib.parse.unquote(where['artifactLocation']['uri']), where.get('region', {}).get('startLine', 1)


def parse(name, sarif):
    """(findings, files read) of one language's SARIF; CodeqlError if it isn't one whole run."""
    try:
        run, = sarif['runs']
        if not all(item['executionSuccessful'] for item in run['invocations']):
            raise CodeqlError(f'{name}: CodeQL reports that its run failed')
        findings = []
        for result in run['results']:
            file, line = place(result)
            rule = result['ruleId']
            message = ' '.join(LINK.sub(r'\1', result['message']['text']).split())
            findings.append(Finding(file, line, rule, message, 'https://codeql.github.com/codeql-query-help/'
                                    f'{LANGUAGES[name].help}/{rule.replace("/", "-")}/'))
        notes = [(note['descriptor']['id'], place(note)[0]) for item in run['invocations']
                 for note in item['toolExecutionNotifications'] if note.get('locations')]
        # CodeQL lists each file it opened as extracted, also one it could not parse and so left unanalysed.
        read = ({file for kind, file in notes if kind.endswith('/diagnostics/successfully-extracted-files')}
                - {file for kind, file in notes if kind.endswith(NOT_PARSED)})
    except (KeyError, IndexError, TypeError, ValueError) as error:
        raise CodeqlError(f'{name}: tools/codeql.py cannot read the results ({type(error).__name__}: {error})') from None
    return findings, read


def keep(sarif, findings):
    """The SARIF with these findings only, for GitHub's code scanning."""
    left = {(finding.file, finding.line, finding.rule) for finding in findings}
    run, = sarif['runs']
    results = [result for result in run['results'] if (*place(result), result['ruleId']) in left]
    return {**sarif, 'runs': [{**run, 'results': results}]}


# --- CodeQL itself -----------------------------------------------------------

def pins():
    data = json.loads(PINS.read_text(encoding='utf-8'))
    return data['version'], data['sha256']


def program(name, home=None):
    return (home or Path.home()) / '.cache/drivelink/codeql' / pins()[0] / name / 'codeql/codeql'


def wrong_platform():
    if sys.platform != 'linux' or platform.machine() != 'x86_64':
        return ['CodeQL runs here on Linux on x86-64 only (on Windows inside WSL)']
    return []


def problems(names, home=None):
    """What is missing here to analyse these languages, one line each."""
    if lines := wrong_platform():
        return lines
    missing = [name for name in names if not program(name, home).is_file()]
    found = []
    if missing:
        found.append(f'CodeQL {pins()[0]} for {", ".join(missing)} is not installed: '
                     f'python3 tools/codeql.py install {" ".join(missing)}')
    if 'javascript' in names and not shutil.which('node'):
        found.append('CodeQL needs Node.js for the TypeScript files: install Node.js 22 so that `node` is on PATH')
    return found


def download(url, target):
    for left in range(DOWNLOAD_TRIES - 1, -1, -1):
        try:
            with urllib.request.urlopen(url, timeout=60) as response, open(target, 'wb') as file:
                shutil.copyfileobj(response, file, 1 << 20)
                if response.length:   # what is still to come: reading ends without an error
                    raise OSError('the connection ended early')
            return
        except OSError as error:   # URLError and a broken connection are too
            if not left:
                raise CodeqlError(f'{url}: {error}') from None
            time.sleep(5)


def install_one(name, home=None):
    version, hashes = pins()
    folder = program(name, home).parent.parent
    if program(name, home).is_file():
        return f'{name}: CodeQL {version} is there already'
    folder.parent.mkdir(parents=True, exist_ok=True)
    # Beside its place, so that the rename at the end is one step: an interrupted install leaves nothing usable.
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix=f'.{name}-') as scratch:
        bundle = f'codeql-bundle-{name}-linux64.tar.zst'
        archive = Path(scratch) / bundle
        download(URL.format(version=version, name=bundle), archive)
        with open(archive, 'rb') as file:
            digest = hashlib.file_digest(file, 'sha256').hexdigest()
        if digest != hashes[name]:
            raise CodeqlError(f'{bundle} has the SHA-256 {digest}, not the one in tools/codeql.json')
        with tarfile.open(archive, 'r:zst') as tar:
            tar.extractall(Path(scratch) / 'out', filter='tar')
        (Path(scratch) / 'out').rename(folder)
    return f'{name}: installed CodeQL {version}'


def install(names):
    if lines := wrong_platform():
        raise CodeqlError(lines[0])
    if sys.version_info < (3, 14):
        raise CodeqlError('the install needs Python 3.14 or newer, which can unpack .zst archives')
    with ThreadPoolExecutor(len(names)) as pool:
        for line in pool.map(install_one, names):
            print(line, flush=True)


def codeql(name, *arguments):
    """Run CodeQL; its output only when it fails, since it can name findings."""
    env = {key: value for key, value in os.environ.items() if not key.startswith(('CODEQL_', 'LGTM_', 'SEMMLE_'))}
    try:
        done = subprocess.run([str(program(name)), *map(str, arguments)], env=env, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
    except (OSError, subprocess.SubprocessError) as error:
        raise CodeqlError(f'{name}: CodeQL could not run: {error}') from None
    if done.returncode:
        said = done.stdout.decode('utf-8', 'replace').strip()
        raise CodeqlError(f'{name}: `codeql {" ".join(map(str, arguments[:2]))}` ended with {done.returncode}',
                          said[-3000:])


def share(count):
    """(threads, megabytes) for each of `count` analyses at the same time."""
    memory = os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') // (1 << 20)
    return max(1, -(-(os.cpu_count() or 1) // count)), max(2048, memory * 3 // 4 // count)


def analyse(name, root, names, scratch, threads, memory):
    """The SARIF of one language, and {file: source} of the first-party files it was given."""
    language, folder = LANGUAGES[name], scratch / name
    given = ours(language, stage(root, [file for file in names if wanted(language, file)], folder / 'source'))
    if not given:
        raise CodeqlError(f'{name}: no file to analyse')
    limits = (f'--threads={threads}', f'--ram={memory}')
    codeql(name, 'database', 'create', folder / 'database', f'--language={name}', f'--source-root={folder / "source"}',
           *language.options, *limits)
    codeql(name, 'database', 'analyze', folder / 'database', f'codeql/{name}-queries:codeql-suites/{name}-{SUITE}.qls',
           '--format=sarif-latest', f'--output={folder / "results.sarif"}', *limits)
    texts = {file: (folder / 'source' / file).read_text(encoding='utf-8', errors='replace') for file in given}
    return json.loads((folder / 'results.sarif').read_text(encoding='utf-8')), texts


@dataclasses.dataclass(frozen=True)
class Report:
    findings: list      # after the suppressions
    unused: list        # suppressions that match nothing, where that is a finding
    notes: list         # the same where it isn't
    summary: str
    sarif: dict


def report(name, sarif, texts):
    findings, read = parse(name, sarif)
    given = set(texts)
    unread = sorted(given - read)
    if len(given) - len(unread) < max(1, LANGUAGES[name].enough * len(given)):
        raise CodeqlError(f'{name}: CodeQL could not read {len(unread)} of {len(given)} files: {", ".join(unread[:5])}')
    findings = sorted({finding for finding in findings if not finding.file.startswith(NOT_OURS)})
    left, unused, suppressed = suppress(findings, texts)
    exact = LANGUAGES[name].exact
    return Report(left, sorted(unused) if exact else [], [] if exact else sorted(unused),
                  f'{len(left) or "no"} finding{"" if len(left) == 1 else "s"} in {len(given) - len(unread)} of '
                  f'{len(given)} files, {suppressed} suppressed' + (f', {len(unused)} unused suppressions' if unused else ''),
                  keep(sarif, left))


def run(names, root, files, count_only=False, sarif_folder=None):
    """Analyse the languages at the same time; the exit code."""
    lines = problems(names)
    if lines:
        raise CodeqlError('; '.join(lines))
    threads, memory = share(len(names))
    failed = found = False

    def one(name, scratch):
        started = time.monotonic()
        return report(name, *analyse(name, root, files, scratch, threads, memory)), time.monotonic() - started

    with tempfile.TemporaryDirectory(prefix='drivelink-codeql-') as scratch, ThreadPoolExecutor(len(names)) as pool:
        for name, future in [(name, pool.submit(one, name, Path(scratch))) for name in names]:
            try:
                result, seconds = future.result()
            except (CodeqlError, OSError, ValueError) as error:   # the last two: no or broken results
                print(f'codeql: error: {error if isinstance(error, CodeqlError) else f"{name}: {error!r}"}', file=sys.stderr)
                if said := getattr(error, 'output', ''):
                    print('    (its output can name findings, so --count-only leaves it out)' if count_only else said,
                          file=sys.stderr)
                failed = True
                continue
            if not count_only:   # an unused suppression can name a finding too: one that moved
                for finding in (*result.findings, *result.unused):
                    print(finding)
                for note in result.notes:
                    print(f'note: {note.file}:{note.line}: {note.message}, in this run')
            print(f'codeql: {name}: {result.summary} ({seconds:.0f} s)', flush=True)
            found = found or bool(result.findings or result.unused)
            if sarif_folder:
                sarif_folder.mkdir(parents=True, exist_ok=True)
                (sarif_folder / f'{name}.sarif').write_text(json.dumps(result.sarif), encoding='utf-8')
    return 2 if failed else 1 if found else 0


# --- The command -------------------------------------------------------------

def main(argv=None, root=ROOT):
    parser = command_line(__doc__)
    commands = parser.add_subparsers(dest='command', required=True)

    def command(name, about):
        added = commands.add_parser(name, help=about)
        added.add_argument('languages', nargs='*', metavar='LANGUAGE',
                           help=f'of {", ".join(LANGUAGES)} (default: {", ".join(PULL_REQUEST)})')
        return added
    command('install', 'download CodeQL for these languages at the pinned version')
    command('check', 'say what is missing here, if anything')
    runs = command('run', 'analyse these languages')
    runs.add_argument('--files', type=Path, help='a list of the files, for a checkout whose git cannot be asked')
    runs.add_argument('--count-only', action='store_true', help='print how many findings there are, not which')
    runs.add_argument('--sarif', type=Path, metavar='FOLDER', help='also write the findings left to FOLDER/<language>.sarif')
    listing = commands.add_parser('list', help='write the list for `run --files`')
    listing.add_argument('output', type=Path)
    args = parser.parse_args(argv)
    names = list(dict.fromkeys(getattr(args, 'languages', ()))) or list(PULL_REQUEST)
    if unknown := [name for name in names if name not in LANGUAGES]:
        parser.error(f'unknown language: {", ".join(unknown)}')
    try:
        if args.command == 'list':
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text('\n'.join(listed_files(root)) + '\n', encoding='utf-8', newline='\n')
        elif args.command == 'install':
            install(names)
        elif args.command == 'check':
            if lines := problems(names):
                raise CodeqlError('; '.join(lines))
        else:
            files = args.files.read_text(encoding='utf-8').splitlines() if args.files else listed_files(root)
            return run(names, root, files, args.count_only, args.sarif)
    except (CodeqlError, LintError, OSError, ValueError, tarfile.TarError) as error:
        print(f'codeql: error: {error}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
