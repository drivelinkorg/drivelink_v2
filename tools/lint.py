#!/usr/bin/env python3
"""Lint of the Python, the shell scripts and the workflows: the `lint` check.

    python tools/lint.py                    # everything, as CI does
    python tools/lint.py tools host/test    # only these files or folders
    python tools/lint.py --only ruff        # one tool; --only can repeat
    python tools/lint.py --only suppressions

It runs ruff (Python), shellcheck (shell scripts), actionlint (workflows, with
shellcheck for their `run:` blocks) and zizmor (workflow security), and scans
every first-party source file for suppressions of any analysis tool that name no
rule, give no reason or cover a whole file (static_analysis/D-3,
static_analysis/D-31). Each finding is printed as `file:line: rule: message`,
with the fix or the document of the rule below it.

The files are those git tracks and the new ones it doesn't ignore, without the
vendored folders. The tools' settings are ruff.toml and .github/zizmor.yml, and
their pinned versions tools/requirements-lint.txt.

Standard library only. Exit 0 with no finding, 1 with findings, 2 when a tool is
missing, crashes or gives output this can't read.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import dataclasses
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import time
import tokenize

from validation import workspace

ROOT = Path(__file__).resolve().parent.parent
VENDORED = ('vendor/', 'firmware/test/native/third_party/')
RUFF_CONFIG = 'ruff.toml'
ZIZMOR_CONFIG = '.github/zizmor.yml'
HOW_TO_SUPPRESS = 'docs/development.md#suppressing-a-finding'

C_SUFFIXES = ('.c', '.h', '.cpp', '.cc', '.cxx', '.hpp', '.hh', '.hxx')
SCRIPT_SUFFIXES = ('.qml', '.js', '.mjs', '.cjs', '.jsx', '.ts', '.tsx', '.html')
YAML_SUFFIXES = ('.yml', '.yaml')
SHEBANG = re.compile(rb'#!\s*(?:/usr)?/bin/(?:env\s+(?:-S\s+)?)?(?:ba|da)?sh\b')

TIMEOUT_S = 120
MAX_ARGUMENTS = 24000   # characters of file names per call; Windows takes 32767 for a whole command line
# Settings from outside the commit that would change a result.
OUTSIDE_SETTINGS = re.compile(r'RUFF_|SHELLCHECK_OPTS$|ZIZMOR_|(?:GH|GITHUB)_TOKEN$')


class LintError(Exception):
    """A tool is missing, crashed or gave output that can't be read."""


@dataclasses.dataclass(frozen=True, order=True)
class Finding:
    file: str
    line: int
    rule: str
    message: str
    help: str = ''   # the fix, or the document that explains the rule

    def __str__(self):
        text = f'{self.file}:{self.line}: {self.rule}: {self.message}'
        return text + (f'\n    {self.help}' if self.help else '')


# --- The files ---------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Files:
    python: tuple = ()
    shell: tuple = ()
    workflows: tuple = ()    # what actionlint reads
    ci: tuple = ()           # what zizmor reads: the workflows, the actions and Dependabot's settings
    scanned: tuple = ()      # every source file, for the suppressions


def listed_files(root):
    """Repo-relative paths of the files git tracks and the new ones it doesn't ignore."""
    done = subprocess.run(['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'],
                          cwd=root, capture_output=True)
    if done.returncode:
        raise LintError(f'git ls-files failed: {done.stderr.decode("utf-8", "replace").strip()}')
    return sorted({path for path in done.stdout.decode('utf-8', 'surrogateescape').split('\0') if path})


def is_shell_script(path):
    """Whether a file whose suffix says nothing starts with an sh or bash line."""
    try:
        with open(path, 'rb') as stream:
            return bool(SHEBANG.match(stream.read(80)))
    except OSError:
        return False


def language(root, name):
    """'python', 'shell', 'c', 'script' (QML, JavaScript, TypeScript, HTML) or 'yaml'; None for a file no tool here reads."""
    path = PurePosixPath(name)
    suffix = path.suffix.lower()
    if suffix == '.in':      # a template of a source file
        suffix = PurePosixPath(path.stem).suffix.lower()
    for kind, suffixes in (('python', ('.py',)), ('shell', ('.sh',)), ('c', C_SUFFIXES),
                           ('script', SCRIPT_SUFFIXES), ('yaml', YAML_SUFFIXES)):
        if suffix in suffixes:
            return kind
    return 'shell' if is_shell_script(root / name) else None


def select(root, names, only=()):
    """The files of `names` each tool reads; `only` limits them to these files and folders."""
    python, shell, workflows, ci, scanned = [], [], [], [], []
    for name in names:
        if name.startswith(VENDORED):
            continue
        if only and not any(name == path or path == '.' or name.startswith(path + '/') for path in only):
            continue
        kind = language(root, name)
        # A link's target is listed itself; a deleted file stays in git's list until the commit.
        if kind is None or (root / name).is_symlink() or not (root / name).is_file():
            continue
        scanned.append(name)
        if kind == 'python' and name.endswith('.py'):
            python.append(name)
        elif kind == 'shell':
            shell.append(name)
        elif kind == 'yaml' and name.startswith('.github/'):
            path = PurePosixPath(name)
            if path.parent.as_posix() == '.github/workflows':
                workflows.append(name)
                ci.append(name)
            elif path.stem in ('action', 'dependabot'):
                ci.append(name)
    return Files(*map(tuple, (python, shell, workflows, ci, scanned)))


def relative_paths(root, paths):
    """The arguments as repo-relative paths; LintError for one outside the repo or missing."""
    found = []
    for given in paths:
        path = Path(os.path.abspath(given))
        if not path.exists():
            raise LintError(f'{given} does not exist')
        try:
            found.append(path.relative_to(root).as_posix())
        except ValueError:
            raise LintError(f'{given} is outside {root}') from None
    return found


# --- Suppressions ------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Marker:
    line: int
    name: str                  # as the source writes it, for the message
    rules: tuple = ()
    reason: str = ''
    whole_file: bool = False


# A name of one rule: F401, SC2086, unpinned-uses, bugprone-use-after-move, -Wshadow, py/path-injection.
RULE = re.compile(r'-?[A-Za-z][\w.+=/-]*')
EVERY_RULE = ('all', 'ALL')
RULE_RANGE = re.compile(r'SC\d+-SC\d+')
WORD = re.compile(r'[^\W\d_]{3,}')     # what a reason has at least one of

NOQA = re.compile(r'#\s*noqa\b(?:\s*:\s*(?P<rules>[A-Z]+[0-9]+(?:[\s,]+[A-Z]+[0-9]+\b)*))?', re.IGNORECASE)
FLAKE8 = re.compile(r'#\s*flake8\s*[:=]\s*noqa\b', re.IGNORECASE)
RUFF = re.compile(r'#\s*ruff\s*:\s*(?P<kind>noqa|file-ignore|disable|enable|ignore)\b(?:\s*\[(?P<rules>[^\]]*)\])?',
                  re.IGNORECASE)
TYPE_IGNORE = re.compile(r'#\s*type\s*:\s*ignore\b(?:\s*\[(?P<rules>[^\]]*)\])?')
# shellcheck obeys a directive on its own line, and where a command can start: after `then`, `{`, `(`, `a)` or `;`.
SHELLCHECK = re.compile(r'(?:^|[;&()`]|(?:^|\s)(?:if|elif|then|else|while|until|do|\{)\s)\s*'
                        r'#\s*shellcheck\s+(?P<directives>(?:[\w-]+=\S*\s*)+)')
ZIZMOR = re.compile(r'#\s*zizmor\s*:\s*ignore\b(?:\s*\[(?P<rules>[^\]]*)\])?')
# clang-tidy looks for the word anywhere in a line, so a comment that only mentions it suppresses too.
CLANG_TIDY = re.compile(r'\bNOLINT(?P<kind>NEXTLINE|BEGIN|END)?\b(?:\((?P<rules>[^)]*)\))?')
CPPCHECK = re.compile(r'(?://|/\*)\s*cppcheck-suppress(?P<kind>-begin|-end|-file|-macro)?\b'
                      r'\s*(?:\[(?P<rules>[^\]]*)\]|(?P<rule>[\w*]+))?(?:\s+symbolName=\S+)?')
DIAGNOSTIC = re.compile(r'(?:GCC|clang)\s+diagnostic\s+ignored\s+\\?"(?P<rules>[^"\\]*)\\?"')
DIAGNOSTIC_STACK = re.compile(r'(?:GCC|clang)\s+diagnostic\s+(push|pop)\b')
QMLLINT = re.compile(r'//\s*qmllint\s+disable\b(?P<rules>[ \t\w.-]*)')
QMLLINT_ENABLE = re.compile(r'//\s*qmllint\s+enable\b')
# tools/codeql.py obeys the first form, on a line of its own. The second is CodeQL's old one.
CODEQL = re.compile(r'^\s*(?:#|//)\s*codeql\s*\[(?P<rules>[^\]]*)\]', re.IGNORECASE)
LGTM = re.compile(r'^\s*(?:#|//)\s*lgtm\b', re.IGNORECASE)

# A quick look before a file is read in detail.
ANY_PYTHON = re.compile(r'noqa|ruff\s*:|type\s*:\s*ignore', re.IGNORECASE)


def split_rules(text):
    return tuple(rule for rule in re.split(r'[\s,]+', (text or '').strip()) if rule)


def reason_after(text, *others):
    """The reason in the rest of a marker's comment, without the markers that follow it."""
    text = text.partition('*/')[0]
    for other in others:
        text = other.sub(' ', text)
    return text.strip()


def python_comments(text):
    """(line, column, comment) of each comment. A string that holds a marker is not one."""
    try:
        for token in tokenize.generate_tokens(io.StringIO(text).readline):
            if token.type == tokenize.COMMENT:
                yield token.start[0], token.start[1], token.string
    except (tokenize.TokenError, SyntaxError):
        return   # ruff reports the syntax error


def python_markers(text):
    if not ANY_PYTHON.search(text):
        return
    comments = list(python_comments(text))
    enabled = [line for line, _, comment in comments
               if any(match['kind'].lower() == 'enable' for match in RUFF.finditer(comment))]
    for line, column, comment in comments:
        for match in NOQA.finditer(comment):
            yield Marker(line, 'noqa', split_rules(match['rules']),
                         reason_after(comment[match.end():], NOQA, TYPE_IGNORE))
        if FLAKE8.search(comment):
            yield Marker(line, 'flake8: noqa', whole_file=True)
        for match in RUFF.finditer(comment):
            kind = match['kind'].lower()
            if kind == 'enable':
                continue
            open_ended = kind == 'disable' and column == 0 and not any(end > line for end in enabled)
            yield Marker(line, f'ruff: {kind}', split_rules(match['rules']),
                         reason_after(comment[match.end():], RUFF),
                         whole_file=kind in ('noqa', 'file-ignore') or open_ended)
        for match in TYPE_IGNORE.finditer(comment):
            yield Marker(line, 'type: ignore', split_rules(match['rules']),
                         reason_after(comment[match.end():], NOQA, TYPE_IGNORE))


def shellcheck_markers(lines, whole_files=True):
    """shellcheck's directives. One above a script's first command covers the script."""
    started = not whole_files
    for number, line in enumerate(lines, 1):
        comment = line.lstrip().startswith('#')
        started = started or bool(line.strip()) and not comment
        match = SHELLCHECK.match(line) if comment else SHELLCHECK.search(line)
        if not match:
            continue
        directives = [item.partition('=')[::2] for item in match['directives'].split()]
        rules = [value for key, value in directives if key == 'disable']
        if rules:
            yield Marker(number, 'shellcheck disable', split_rules(','.join(rules)), reason_after(line[match.end():]),
                         whole_file=not started)
        if ('source', '/dev/null') in directives:   # it hides SC1091 without naming it
            yield Marker(number, 'shellcheck source=/dev/null')


def yaml_markers(lines):
    # In a workflow, a directive above the first command covers one step's script, not the file.
    yield from shellcheck_markers(lines, whole_files=False)
    for number, line in enumerate(lines, 1):
        for match in ZIZMOR.finditer(line):
            yield Marker(number, 'zizmor: ignore', split_rules(match['rules']),
                         reason_after(line[match.end():], ZIZMOR))


def c_markers(lines):
    pushed = 0
    for number, line in enumerate(lines, 1):
        for match in CLANG_TIDY.finditer(line):
            if match['kind'] != 'END':
                yield Marker(number, f'NOLINT{match["kind"] or ""}', split_rules(match['rules']),
                             reason_after(line[match.end():], CLANG_TIDY))
        for match in CPPCHECK.finditer(line):
            if match['kind'] != '-end':
                yield Marker(number, f'cppcheck-suppress{match["kind"] or ""}',
                             split_rules(match['rules'] or match['rule']), reason_after(line[match.end():], CPPCHECK),
                             whole_file=match['kind'] == '-file')
        for match in DIAGNOSTIC_STACK.finditer(line):
            pushed += 1 if match[1] == 'push' else -1
        for match in DIAGNOSTIC.finditer(line):
            comment = re.search(r'(?://|/\*)(.*)', line[match.end():])
            yield Marker(number, 'diagnostic ignored', split_rules(match['rules']),
                         reason_after(comment[1]) if comment else '', whole_file=pushed <= 0)


def qml_markers(lines):
    """qmllint reads every word after `disable` as a rule, so the reason is in the comment above."""
    enabled = [number for number, line in enumerate(lines, 1) if QMLLINT_ENABLE.search(line)]
    for number, line in enumerate(lines, 1):
        match = QMLLINT.search(line)
        if not match:
            continue
        above = lines[number - 2].strip() if number > 1 else ''
        reason = above[2:] if above.startswith('//') and 'qmllint' not in above else ''
        own_line = not line[:match.start()].strip()
        yield Marker(number, 'qmllint disable', split_rules(match['rules']), reason.strip(),
                     whole_file=own_line and not any(end > number for end in enabled))


def codeql_markers(lines):
    for number, line in enumerate(lines, 1):
        if match := CODEQL.match(line):
            yield Marker(number, 'codeql', split_rules(match['rules']), reason_after(line[match.end():]))
        elif LGTM.match(line):
            yield Marker(number, 'lgtm (write codeql[rule])')


MARKERS = {
    'python': python_markers,
    'shell': lambda text: shellcheck_markers(text.splitlines()),
    'yaml': lambda text: yaml_markers(text.splitlines()),
    'c': lambda text: c_markers(text.splitlines()),
    'script': lambda text: qml_markers(text.splitlines()),
}


def marker_problem(marker):
    """What is wrong with a suppression, or ''."""
    if marker.whole_file:
        return 'covers the whole file; put it on the lines that need it'
    if not marker.rules or any(rule in EVERY_RULE or RULE_RANGE.fullmatch(rule) or not RULE.fullmatch(rule)
                               for rule in marker.rules):
        return 'does not name each rule it switches off'
    if not WORD.search(marker.reason):
        where = 'on the comment line above it' if marker.name.startswith('qmllint') else 'on the same line'
        return f'gives no reason; write it {where}'
    return ''


def suppression_findings(name, kind, text):
    findings = []
    for marker in (*MARKERS[kind](text), *codeql_markers(text.splitlines())):
        problem = marker_problem(marker)
        if problem:
            findings.append(Finding(name, marker.line, 'suppression', f'`{marker.name}` {problem}',
                                    f'how to suppress a finding: {HOW_TO_SUPPRESS}'))
    return findings


def run_suppressions(root, files):
    findings = []
    for name in files.scanned:
        try:
            text = (root / name).read_bytes().decode('utf-8', 'replace')
        except OSError as error:
            raise LintError(f'{name}: {error}') from None
        findings += suppression_findings(name, language(root, name), text)
    return findings


# --- The tools ---------------------------------------------------------------

def program(name):
    """The tool at its pinned version (tools/validation/workspace.py)."""
    try:
        return str(workspace.lint_program(f'lint.{name}'))
    except workspace.WorkspaceError as error:
        raise LintError(str(error)) from None


def tool_environment(environ=None):
    environ = os.environ if environ is None else environ
    return {name: value for name, value in environ.items() if not OUTSIDE_SETTINGS.match(name)}


def run_tool(root, argv, found_codes=(1,)):
    """The output of a tool that ended as it does without (0) or with findings (`found_codes`)."""
    name = Path(argv[0]).stem
    try:
        done = subprocess.run([str(arg) for arg in argv], cwd=root, env=tool_environment(), stdin=subprocess.DEVNULL,
                              capture_output=True, timeout=TIMEOUT_S)
    except (OSError, subprocess.SubprocessError) as error:
        raise LintError(f'{name} could not run: {error}') from None
    if done.returncode not in (0, *found_codes):
        said = (done.stderr or done.stdout).decode('utf-8', 'replace').strip()
        raise LintError(f'{name} failed with exit code {done.returncode}:\n{said[-4000:]}')
    return done.returncode, done.stdout.decode('utf-8', 'replace')


def batches(names, limit=MAX_ARGUMENTS):
    """`names` in lists that each fit on a command line."""
    batch, size = [], 0
    for name in names:
        if batch and size + len(name) + 3 > limit:
            yield batch
            batch, size = [], 0
        batch.append(name)
        size += len(name) + 3
    if batch:
        yield batch


def repo_path(root, name):
    """A path a tool printed, repo-relative with forward slashes."""
    path = Path(name)
    if path.is_absolute():
        try:
            path = path.relative_to(root)
        except ValueError:
            path = Path(os.path.relpath(path.resolve(), root.resolve()))
    return PurePosixPath(*path.parts).as_posix()


def parsed(tool, parse, root, code, text):
    """What `parse` reads from a tool's JSON. An exit code that disagrees with it is an error."""
    try:
        findings = parse(root, json.loads(text or 'null'))
    except (ValueError, KeyError, IndexError, TypeError, AttributeError) as error:
        raise LintError(f'{tool} gave output that lint.py cannot read ({type(error).__name__}: {error}):\n'
                        f'{text[:2000]}') from None
    if code and not findings:
        raise LintError(f'{tool} ended with exit code {code} but printed no finding:\n{text[:2000]}')
    return findings


def parse_ruff(root, data):
    findings = []
    for item in data:
        fix = (item.get('fix') or {}).get('message')
        findings.append(Finding(repo_path(root, item['filename']), item['location']['row'],
                                item['code'] or 'syntax-error', item['message'],
                                '; '.join(filter(None, (fix, item.get('url'))))))
    return findings


def parse_shellcheck(root, data):
    return [Finding(repo_path(root, item['file']), item['line'], f'SC{item["code"]}', item['message'],
                    f'https://www.shellcheck.net/wiki/SC{item["code"]}') for item in data['comments']]


# actionlint 1.7.12 doesn't know a key that GitHub documents for `concurrency` (distribution design, section 6). This
# goes when a later version does.
ACTIONLINT_IGNORES = ('unexpected key "queue" for "concurrency" section',)
# actionlint reports shellcheck's findings at the step's `run:`, with the place in the script in the message.
IN_SCRIPT = re.compile(r'shellcheck reported issue in this script: (?P<rule>SC\d+):\w+:(?P<line>\d+):\d+: (?P<text>.*)',
                       re.DOTALL)


def script_line(root, name, run_line, line_in_script):
    """The file's line for a line of a `run: |` script; the `run:` line for any other form."""
    try:
        lines = (root / name).read_text(encoding='utf-8').splitlines()
        header = lines[run_line - 1]
    except (OSError, IndexError, UnicodeDecodeError):
        return run_line
    return run_line + line_in_script if re.search(r'run:\s*\|[-+\d]*\s*(?:#.*)?$', header) else run_line


def parse_actionlint(root, data):
    findings = []
    for item in data:
        name = repo_path(root, item['filepath'])
        match = IN_SCRIPT.fullmatch(item['message'])
        if match:
            line = script_line(root, name, item['line'], int(match['line']))
            findings.append(Finding(name, line, match['rule'], match['text'],
                                    f'https://www.shellcheck.net/wiki/{match["rule"]}'))
        else:
            findings.append(Finding(name, item['line'], f'actionlint/{item["kind"]}', item['message'],
                                    'https://github.com/rhysd/actionlint/blob/main/docs/checks.md'))
    return findings


def parse_zizmor(root, data):
    findings = []
    for item in data:
        if item['ignored']:
            continue
        place = next((place for place in item['locations'] if place['symbolic']['kind'] == 'Primary'),
                     item['locations'][0])
        annotation = place['symbolic']['annotation']
        findings.append(Finding(repo_path(root, place['symbolic']['key']['Local']['verbatim_path']),
                                place['concrete']['location']['start_point']['row'] + 1, f'zizmor/{item["ident"]}',
                                item['desc'] + (f': {annotation}' if annotation else ''), item['url']))
    return findings


def run_ruff(root, files):
    findings = []
    for batch in batches(files.python):
        argv = [program('ruff'), 'check', '--config', RUFF_CONFIG, '--no-cache', '--no-fix', '--quiet',
                '--output-format', 'json', '--', *batch]
        findings += parsed('ruff', parse_ruff, root, *run_tool(root, argv))
    return findings


def run_shellcheck(root, files):
    findings = []
    for batch in batches(files.shell):
        argv = [program('shellcheck'), '--norc', '--format', 'json1', '--', *batch]
        findings += parsed('shellcheck', parse_shellcheck, root, *run_tool(root, argv))
    return findings


def run_actionlint(root, files):
    if not files.workflows:
        return []
    argv = [program('actionlint'), '-shellcheck', program('shellcheck'), '-pyflakes', '', '-format', '{{json .}}',
            *(part for text in ACTIONLINT_IGNORES for part in ('-ignore', re.escape(text))), *files.workflows]
    return parsed('actionlint', parse_actionlint, root, *run_tool(root, argv))


def run_zizmor(root, files):
    if not files.ci:
        return []
    argv = [program('zizmor'), '--offline', '--no-progress', '--quiet', '--no-exit-codes', '--strict-collection',
            '--config', ZIZMOR_CONFIG, '--format', 'json-v1', '--', *files.ci]
    return parsed('zizmor', parse_zizmor, root, *run_tool(root, argv, found_codes=()))


TOOLS = {'ruff': run_ruff, 'shellcheck': run_shellcheck, 'actionlint': run_actionlint, 'zizmor': run_zizmor,
         'suppressions': run_suppressions}


# --- The command -------------------------------------------------------------

def lint(root, files, names):
    """(findings, errors) of these tools. One that fails doesn't stop the others."""
    findings, errors = set(), []
    with ThreadPoolExecutor(len(names)) as pool:
        for future in [pool.submit(TOOLS[name], root, files) for name in names]:
            try:
                findings.update(future.result())
            except LintError as error:
                errors.append(str(error))
    return sorted(findings), errors


def command_line(description):
    """An argument parser with this help text, and output in UTF-8 also on Windows."""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(encoding='utf-8', errors='replace')
    return argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)


def main(argv=None, root=ROOT):
    parser = command_line(__doc__)
    parser.add_argument('paths', nargs='*', help='files or folders to look at (default: the whole repository)')
    parser.add_argument('--only', action='append', choices=TOOLS, metavar='TOOL',
                        help=f'run one of: {", ".join(TOOLS)}; can repeat')
    args = parser.parse_args(argv)
    started = time.monotonic()
    try:
        files = select(root, listed_files(root), relative_paths(root, args.paths))
        if args.paths and not files.scanned:
            raise LintError('no file that lint reads in ' + ', '.join(args.paths))
        findings, errors = lint(root, files, args.only or list(TOOLS))
    except LintError as error:
        findings, errors = [], [str(error)]
    for finding in findings:
        print(finding)
    for error in errors:
        print(f'lint: error: {error}', file=sys.stderr)
    if errors:
        return 2
    print(f'lint: {len(findings) or "no"} finding{"" if len(findings) == 1 else "s"} in {len(files.python)} Python, '
          f'{len(files.shell)} shell and {len(files.ci)} CI files; suppressions read in '
          f'{len(files.scanned)} source files ({time.monotonic() - started:.1f} s)')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
