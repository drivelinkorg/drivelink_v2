"""tools/lint.py, with canned tool output: no lint tool is needed.

The suppression samples are strings, which the scan of this file doesn't read.
"""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
from subprocess import CompletedProcess, TimeoutExpired, run as run_process
import sys
import tempfile
import tomllib
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import lint

ROOT = Path('/repo') if sys.platform != 'win32' else Path('C:/repo')


def ruff_item(**changes):
    return {'code': 'F401', 'filename': str(ROOT / 'tools' / 'x.py'), 'location': {'row': 3, 'column': 8},
            'message': '`os` imported but unused', 'fix': {'message': 'Remove unused import: `os`'},
            'url': 'https://docs.astral.sh/ruff/rules/unused-import', **changes}


def zizmor_item(**changes):
    def place(kind, row, annotation):
        return {'symbolic': {'key': {'Local': {'verbatim_path': '.github/workflows/ci.yml'}}, 'kind': kind,
                             'annotation': annotation},
                'concrete': {'location': {'start_point': {'row': row, 'column': 8}}}}
    return {'ident': 'unpinned-uses', 'desc': 'unpinned action reference', 'ignored': False,
            'url': 'https://docs.zizmor.sh/audits/#unpinned-uses',
            'locations': [place('Hidden', 4, 'this step'), place('Primary', 6, 'action is not pinned')], **changes}


class ParserTest(unittest.TestCase):
    def test_ruff(self):
        syntax = ruff_item(code=None, message='Expected an expression', fix=None, url=None)
        first, second = lint.parse_ruff(ROOT, [ruff_item(), syntax])
        self.assertEqual(str(first), 'tools/x.py:3: F401: `os` imported but unused\n    Remove unused import: `os`; '
                                     'https://docs.astral.sh/ruff/rules/unused-import')
        self.assertEqual(str(second), 'tools/x.py:3: syntax-error: Expected an expression')

    def test_shellcheck(self):
        data = {'comments': [{'file': 'tools/x.sh', 'line': 7, 'code': 2086, 'level': 'info',
                              'message': 'Double quote to prevent globbing'}]}
        self.assertEqual([str(item) for item in lint.parse_shellcheck(ROOT, data)],
                         ['tools/x.sh:7: SC2086: Double quote to prevent globbing\n'
                          '    https://www.shellcheck.net/wiki/SC2086'])
        self.assertEqual(lint.parse_shellcheck(ROOT, {'comments': []}), [])

    def test_actionlint(self):
        item = {'message': 'undefined variable "envv"', 'filepath': '.github/workflows/ci.yml', 'line': 9,
                'column': 3, 'kind': 'expression'}
        finding, = lint.parse_actionlint(ROOT, [item])
        self.assertEqual((finding.file, finding.line, finding.rule, finding.message),
                         ('.github/workflows/ci.yml', 9, 'actionlint/expression', 'undefined variable "envv"'))
        self.assertEqual(lint.parse_actionlint(ROOT, []), [])

    def test_actionlint_shellcheck_finding_points_at_the_line_of_the_script(self):
        message = 'shellcheck reported issue in this script: SC2086:info:2:6: Double quote to prevent globbing'
        workflow = 'steps:\n  - run: |\n      true\n      echo $a\n  - run: echo $a\n'
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'w.yml').write_text(workflow, encoding='utf-8')
            for run_line, line in ((2, 4), (5, 5), (99, 99)):
                with self.subTest(run_line=run_line):
                    finding, = lint.parse_actionlint(root, [{'message': message, 'filepath': 'w.yml',
                                                            'line': run_line, 'kind': 'shellcheck'}])
                    self.assertEqual((finding.line, finding.rule, finding.message),
                                     (line, 'SC2086', 'Double quote to prevent globbing'))
                    self.assertEqual(finding.help, 'https://www.shellcheck.net/wiki/SC2086')

    def test_zizmor(self):
        finding, = lint.parse_zizmor(ROOT, [zizmor_item(), zizmor_item(ignored=True)])
        self.assertEqual(str(finding), '.github/workflows/ci.yml:7: zizmor/unpinned-uses: unpinned action reference: '
                                       'action is not pinned\n    https://docs.zizmor.sh/audits/#unpinned-uses')

    def test_output_that_cannot_be_read_is_an_error(self):
        for tool, parse, text in (('ruff', lint.parse_ruff, 'thread panicked'), ('ruff', lint.parse_ruff, ''),
                                  ('ruff', lint.parse_ruff, '[{"code": "F401"}]'),
                                  ('shellcheck', lint.parse_shellcheck, '[]'),
                                  ('actionlint', lint.parse_actionlint, ''),
                                  ('actionlint', lint.parse_actionlint, 'null'),
                                  ('zizmor', lint.parse_zizmor, '{"version": 2}')):
            with self.subTest(tool=tool, text=text), self.assertRaisesRegex(lint.LintError, f'{tool} gave output'):
                lint.parsed(tool, parse, ROOT, 0, text)

    def test_an_exit_code_for_findings_without_one_is_an_error(self):
        with self.assertRaisesRegex(lint.LintError, 'exit code 1 but printed no finding'):
            lint.parsed('ruff', lint.parse_ruff, ROOT, 1, '[]')
        self.assertEqual(lint.parsed('ruff', lint.parse_ruff, ROOT, 0, '[]'), [])


class RunTest(unittest.TestCase):
    FILES = lint.Files(python=('a.py',), shell=('a.sh',), workflows=('.github/workflows/w.yml',),
                       ci=('.github/workflows/w.yml',))

    def run_with(self, results, names):
        """lint() with a fake tool: {name: (exit code, stdout, stderr) or an exception}."""
        self.calls = {}

        def run(argv, **options):
            name = Path(argv[0]).stem
            self.calls[name] = (argv, options)
            result = results[name]
            if isinstance(result, Exception):
                raise result
            code, out, err = result
            return CompletedProcess(argv, code, out.encode(), err.encode())
        with mock.patch.object(lint, 'program', side_effect=lambda name: f'/bin/{name}'), \
                mock.patch.object(lint.subprocess, 'run', side_effect=run):
            return lint.lint(ROOT, self.FILES, names)

    def test_each_tool_gets_the_repo_settings_and_its_files(self):
        clean = {'ruff': (0, '[]', ''), 'shellcheck': (0, '{"comments": []}', ''), 'actionlint': (0, '[]', ''),
                 'zizmor': (0, '[]', '')}
        self.assertEqual(self.run_with(clean, list(clean)), ([], []))
        ruff, options = self.calls['ruff']
        self.assertEqual(ruff[ruff.index('--config') + 1], 'ruff.toml')
        self.assertEqual((ruff[-1], options['cwd']), ('a.py', ROOT))
        self.assertIn('--norc', self.calls['shellcheck'][0])
        actionlint = self.calls['actionlint'][0]
        self.assertEqual(actionlint[actionlint.index('-shellcheck') + 1], '/bin/shellcheck')
        zizmor = self.calls['zizmor'][0]
        self.assertIn('--offline', zizmor)
        self.assertEqual(zizmor[zizmor.index('--config') + 1], '.github/zizmor.yml')

    def test_a_crash_is_an_error_and_the_other_tools_still_report(self):
        findings, errors = self.run_with({'ruff': (101, '', 'thread main panicked'),
                                          'zizmor': (0, json.dumps([zizmor_item()]), '')}, ['ruff', 'zizmor'])
        self.assertEqual([item.rule for item in findings], ['zizmor/unpinned-uses'])
        self.assertEqual(errors, ['ruff failed with exit code 101:\nthread main panicked'])

    def test_a_tool_that_cannot_start_or_hangs_is_an_error(self):
        for problem in (OSError('no such file'), TimeoutExpired('shellcheck', 120)):
            with self.subTest(problem=problem):
                findings, errors = self.run_with({'shellcheck': problem}, ['shellcheck'])
                self.assertEqual(findings, [])
                self.assertIn('shellcheck could not run', errors[0])

    def test_zizmor_exit_code_1_is_a_crash(self):
        # With --no-exit-codes it ends with 0 also when it has findings.
        _, errors = self.run_with({'zizmor': (1, '[]', 'fatal: no audit was performed')}, ['zizmor'])
        self.assertIn('fatal: no audit was performed', errors[0])

    def test_no_files_run_no_tool(self):
        with mock.patch.object(lint.subprocess, 'run', side_effect=AssertionError('ran a tool')):
            for name in ('ruff', 'shellcheck', 'actionlint', 'zizmor'):
                self.assertEqual(lint.TOOLS[name](ROOT, lint.Files()), [])

    def test_settings_of_the_user_do_not_reach_a_tool(self):
        environ = {'PATH': '/bin', 'RUFF_SELECT': 'E', 'SHELLCHECK_OPTS': '-e SC2086', 'ZIZMOR_CONFIG': 'x',
                   'GH_TOKEN': 'x', 'GITHUB_TOKEN': 'x', 'GITHUB_ACTIONS': 'true'}
        self.assertEqual(lint.tool_environment(environ), {'PATH': '/bin', 'GITHUB_ACTIONS': 'true'})

    def test_batches_fit_a_command_line(self):
        names = [f'folder/file_{number}.py' for number in range(100)]
        batches = list(lint.batches(names, limit=200))
        self.assertEqual([name for batch in batches for name in batch], names)
        self.assertTrue(all(sum(len(name) + 3 for name in batch) <= 200 for batch in batches))
        self.assertEqual(list(lint.batches([])), [])

    def test_a_printed_path_becomes_relative(self):
        self.assertEqual(lint.repo_path(ROOT, str(ROOT / 'a' / 'b.py')), 'a/b.py')
        self.assertEqual(lint.repo_path(ROOT, 'a/b.py'), 'a/b.py')


class SelectionTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, name, text='x\n'):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        return name

    def test_each_tool_gets_its_files(self):
        for name in ('a.py', 'b.sh', 'c.cpp', 'd.qml', 'f.ts', 'version.hpp.in', '.github/workflows/ci.yml',
                     '.github/actions/x/action.yml', '.github/dependabot.yml', '.github/zizmor.yml', 'defs/x.yaml',
                     'vendor/v.py', 'vendor/v.c', 'firmware/test/native/third_party/doctest/doctest.h', 'e.md'):
            self.write(name)
        self.write('deploy/postinst', '#!/bin/sh\n')
        self.write('deploy/bash_env', '#!/usr/bin/env bash\n')
        self.write('deploy/python', '#!/usr/bin/env python3\n')
        self.write('deploy/agent.postinst', '#!/bin/sh\n')
        self.write('deploy/x.bash', '#!/bin/bash\n')
        self.write('deploy/x.service')
        self.write('LICENSE')
        names = sorted(path.relative_to(self.root).as_posix() for path in self.root.rglob('*') if path.is_file())
        files = lint.select(self.root, names)
        self.assertEqual(files.python, ('a.py',))
        self.assertEqual(files.shell, ('b.sh', 'deploy/agent.postinst', 'deploy/bash_env', 'deploy/postinst',
                                       'deploy/x.bash'))
        self.assertEqual(files.workflows, ('.github/workflows/ci.yml',))
        self.assertEqual(files.ci, ('.github/actions/x/action.yml', '.github/dependabot.yml',
                                    '.github/workflows/ci.yml'))
        self.assertEqual(files.scanned, ('.github/actions/x/action.yml', '.github/dependabot.yml',
                                         '.github/workflows/ci.yml', '.github/zizmor.yml', 'a.py', 'b.sh', 'c.cpp',
                                         'd.qml', 'defs/x.yaml', 'deploy/agent.postinst', 'deploy/bash_env',
                                         'deploy/postinst', 'deploy/x.bash', 'f.ts', 'version.hpp.in'))

    def test_only_some_paths(self):
        names = [self.write(name) for name in ('tools/a.py', 'tools/sub/b.py', 'tools2/c.py', 'd.py')]
        self.assertEqual(lint.select(self.root, names, ('tools',)).python, ('tools/a.py', 'tools/sub/b.py'))
        self.assertEqual(lint.select(self.root, names, ('d.py',)).python, ('d.py',))
        self.assertEqual(lint.select(self.root, names, ('.',)).python, tuple(names))

    def test_a_deleted_file_is_left_out(self):
        self.assertEqual(lint.select(self.root, ['gone.py']), lint.Files())

    def test_git_lists_tracked_and_untracked_files_but_not_ignored_ones(self):
        def git(*args):
            run_process(['git', *args], cwd=self.root, check=True, capture_output=True)
        git('init')
        self.write('.gitignore', 'build/\n')
        self.write('tracked.py')
        git('add', '.')
        self.write('new.py')
        self.write('build/out.py')
        self.assertEqual(lint.listed_files(self.root), ['.gitignore', 'new.py', 'tracked.py'])

    def test_a_path_outside_the_repo_or_missing_is_an_error(self):
        with self.assertRaisesRegex(lint.LintError, 'does not exist'):
            lint.relative_paths(self.root, [self.root / 'nope'])
        with self.assertRaisesRegex(lint.LintError, 'is outside'):
            lint.relative_paths(self.root / 'sub', [self.root])


NO_RULE = 'does not name each rule'
NO_REASON = 'gives no reason'
WHOLE_FILE = 'covers the whole file'
PUSH = '#pragma GCC diagnostic push\n'


class SuppressionTest(unittest.TestCase):
    def problems(self, kind, text):
        return [(item.line, item.message) for item in lint.suppression_findings('x', kind, text)]

    def check(self, kind, text, problem=None):
        with self.subTest(kind=kind, text=text):
            found = self.problems(kind, text)
            if problem is None:
                self.assertEqual(found, [])
            else:
                self.assertEqual(len(found), 1, found)
                self.assertIn(problem, found[0][1])

    def test_with_a_rule_and_a_reason(self):
        for kind, text in (
            ('python', 'import os  # noqa: F401 (kept for its effect)\n'),
            ('python', 'import os  # noqa: F401, E402 - kept for its effect\n'),
            ('python', 'import os  # NOQA:F401 kept for its effect\n'),
            ('python', 'import os  # ruff: ignore[F401] kept for its effect\n'),
            ('python', '# ruff: disable[F401] kept for its effect\nimport os\n# ruff: enable[F401]\n'),
            ('python', 'x = y  # type: ignore[arg-type]  # a fake port\n'),
            ('python', 'x = y  # type: ignore[arg-type]  # noqa: F821 a fake port\n'),   # one reason for both
            ('shell', 'set -e\n# shellcheck disable=SC2086 # a word list\necho $a\n'),
            ('shell', 'set -e\n# shellcheck disable=SC2086,SC1090 # a word list\n. $a\n'),
            ('shell', 'set -e\n# shellcheck disable=SC1090 disable=SC2086 # a word list\n. $a\n'),
            ('shell', 'if x; then # shellcheck disable=SC2086 # a word list\n  echo $a\nfi\n'),
            ('yaml', '- run: |\n    # shellcheck disable=SC2016 # the shell in the container expands it\n    x\n'),
            ('yaml', '- uses: a/b@v1 # zizmor: ignore[unpinned-uses] our own action\n'),
            ('c', 'f(x);  // NOLINT(bugprone-use-after-move): moved back above\n'),
            ('c', '// NOLINTNEXTLINE(bugprone-use-after-move) moved back above\nf(x);\n'),
            ('c', '// NOLINTBEGIN(bugprone-macro-parentheses) a list of fields\n'
                  '// NOLINTEND(bugprone-macro-parentheses)\n'),
            ('c', '// cppcheck-suppress nullPointer ; checked by the caller\n'),
            ('c', '/* cppcheck-suppress[nullPointer,uninitvar] checked by the caller */\n'),
            ('c', PUSH + '#pragma GCC diagnostic ignored "-Wshadow"  // the vendor header shadows\n'),
            ('script', '// the context property is set in main.cpp\nfoo: bar // qmllint disable unqualified\n'),
            ('script', '// set in main.cpp\n// qmllint disable unqualified\nfoo: bar\n// qmllint enable unqualified\n'),
            ('python', '# codeql[py/path-injection] the path is fixed\nopen(x)\n'),
            ('yaml', '    # codeql[actions/untrusted-checkout/medium, actions/cache-poisoning] our own branch\n'),
            ('c', '    // codeql[cpp/use-after-free] moved back above\n    f(x);\n'),
            ('script', '// codeql[js/xss] escaped by the caller\nf(x)\n'),
        ):
            self.check(kind, text)

    def test_without_a_reason(self):
        for kind, text in (
            ('python', 'import os  # noqa: F401\n'),
            ('python', 'import os  # noqa: F401 --\n'),
            ('python', 'import os  # ruff: ignore[F401]\n'),
            ('python', 'x = y  # type: ignore[arg-type]\n'),
            ('shell', 'set -e\n# shellcheck disable=SC2086\necho $a\n'),
            ('shell', 'set -e\n# shellcheck disable=SC1090 disable=SC2086\n. $a\n'),
            ('shell', 'set -e\n# shellcheck disable=SC2086 shell=sh\necho $a\n'),
            *(('shell', f'{start} # shellcheck disable=SC2086\n  echo $a\n') for start in (
                'if', 'if x; then', 'elif', 'else', 'while', 'until', 'while x; do', 'f() {', '(', 'x=$(', 'a)',
                'true;', 'true &', 'x=`')),
            ('shell', 'true;# shellcheck disable=SC2086\necho $a\n'),
            ('yaml', '- run: |\n    # shellcheck disable=SC2016\n    x\n'),
            ('yaml', '- run: |\n    if x; then # shellcheck disable=SC2016\n      y\n    fi\n'),
            ('yaml', '- uses: a/b@v1 # zizmor: ignore[unpinned-uses]\n'),
            ('c', 'f(x);  // NOLINT(bugprone-use-after-move)\n'),
            ('c', '/* NOLINT(bugprone-use-after-move) */ call_with_a_name(x);\n'),
            ('c', '// NOLINTNEXTLINE(bugprone-use-after-move)\nf(x);\n'),
            ('c', '// NOLINTBEGIN(bugprone-macro-parentheses)\n'),
            ('c', '// cppcheck-suppress nullPointer\n'),
            ('c', '// cppcheck-suppress nullPointer symbolName=buffer\n'),
            ('c', PUSH + '#pragma GCC diagnostic ignored "-Wshadow"\n'),
            ('c', PUSH + '// the vendor header shadows\n#pragma GCC diagnostic ignored "-Wshadow"\n'),
            ('script', 'foo: bar // qmllint disable unqualified\n'),
            ('script', 'a: b\nfoo: bar // qmllint disable unqualified\n'),
            ('python', '# codeql[py/path-injection]\nopen(x)\n'),
            ('c', '// codeql[cpp/use-after-free] --\nf(x);\n'),
        ):
            self.check(kind, text, NO_REASON)

    def test_without_a_rule(self):
        for kind, text in (
            ('python', 'import os  # noqa\n'),
            ('python', 'import os  # noqa kept for its effect\n'),
            ('python', 'import os  # noqa: kept for its effect\n'),
            ('python', 'import os  # ruff: ignore kept for its effect\n'),
            ('python', 'x = y  # type: ignore  # a fake port\n'),
            ('shell', 'set -e\n# shellcheck disable=all # a word list\n'),
            ('shell', 'set -e\n# shellcheck disable=SC2000-SC2999 # a word list\n'),
            ('shell', 'set -e\n# shellcheck source=/dev/null # not in the repo\n. /etc/os-release\n'),
            ('yaml', '- uses: a/b@v1 # zizmor: ignore our own action\n'),
            ('c', 'f(x);  // NOLINT moved back above\n'),
            ('c', 'f(x);  // NOLINT() moved back above\n'),
            ('c', 'f(x);  // NOLINT(*) moved back above\n'),
            ('c', 'f(x);  // NOLINT(bugprone-*) moved back above\n'),
            ('c', '// a comment that only mentions NOLINT switches off every check of its line\n'),
            ('c', '// cppcheck-suppress *\n'),
            ('c', PUSH + '#pragma GCC diagnostic ignored ""  // the vendor header shadows\n'),
            ('script', '// set in main.cpp\nfoo: bar // qmllint disable\n'),
            ('python', '# codeql[] the path is fixed\nopen(x)\n'),
            ('c', '// codeql[cpp/*] moved back above\nf(x);\n'),
            ('python', '# lgtm[py/path-injection] the path is fixed\nopen(x)\n'),
        ):
            self.check(kind, text, NO_RULE)

    def test_for_a_whole_file(self):
        for kind, text in (
            ('python', '# ruff: noqa\n'),
            ('python', '# ruff: noqa: F401 kept for its effect\n'),
            ('python', '# ruff: file-ignore[F401] kept for its effect\n'),
            ('python', '# ruff: disable[F401] kept for its effect\nimport os\n'),
            ('python', '# flake8: noqa\n'),
            ('shell', '#!/bin/sh\n\n# shellcheck disable=SC2086 # word lists\nset -e\necho $a\n'),
            ('c', '// cppcheck-suppress-file nullPointer ; checked by the caller\n'),
            ('c', '#pragma GCC diagnostic ignored "-Wshadow"  // the vendor header shadows\n'),
            ('c', PUSH + '#pragma GCC diagnostic pop\n'
                         '#pragma GCC diagnostic ignored "-Wshadow"  // the vendor header shadows\n'),
            ('script', '// set in main.cpp\n// qmllint disable unqualified\nfoo: bar\n'),
        ):
            self.check(kind, text, WHOLE_FILE)

    def test_text_that_only_mentions_a_marker(self):
        for kind, text in (
            ('python', '"""Write # noqa: F401 there."""\nx = "# type: ignore"\ny = "# ruff: noqa"\n'),
            ('python', '# a noqa marker needs a reason, and ruff: too\n'),
            ('shell', 'echo "add # shellcheck disable=SC2086 above it"\n'),
            ('shell', 'set -e\n# see above; # shellcheck disable=SC2086 is not needed\n'),
            ('shell', 'set -e\n# shellcheck source=tools/common.sh\n. "$common"\n'),
            ('yaml', '# zizmor finds it, and shellcheck reads the script\n'),
            ('c', '// cppcheck finds this; see cppcheck-suppress in its manual\n'),
            ('script', '// qmllint warns here\n'),
            ('python', '# codeql finds it; a codeql[py/x] marker goes on its own line\nx = "# codeql[py/x]"\n'),
        ):
            self.check(kind, text)

    def test_the_line_and_the_document(self):
        finding, = lint.suppression_findings('a/x.py', 'python', 'import re\nimport os  # noqa: F401\n')
        self.assertEqual(str(finding).splitlines()[0],
                         'a/x.py:2: suppression: `noqa` gives no reason; write it on the same line')
        self.assertIn(lint.HOW_TO_SUPPRESS, finding.help)

    def test_a_python_syntax_error_is_left_to_ruff(self):
        self.assertEqual(self.problems('python', 'x = (\n  # noqa\n'), [(2, mock.ANY)])
        self.assertEqual(self.problems('python', '  x = """ noqa\n'), [])


class MainTest(unittest.TestCase):
    def main(self, findings, errors, *argv):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(lint, 'lint', return_value=(findings, errors)) as run, \
                mock.patch.object(lint, 'listed_files', return_value=['tools/lint.py']), \
                redirect_stdout(out), redirect_stderr(err):
            code = lint.main(argv)
        self.names = run.call_args.args[2] if run.called else None
        return code, out.getvalue(), err.getvalue()

    def test_exit_codes_and_output(self):
        code, out, _ = self.main([], [])
        self.assertEqual(code, 0)
        self.assertIn('lint: no findings in 1 Python, 0 shell and 0 CI files', out)
        self.assertEqual(self.names, ['ruff', 'shellcheck', 'actionlint', 'zizmor', 'suppressions'])
        code, out, _ = self.main([lint.Finding('a.py', 1, 'F401', 'unused')], [])
        self.assertEqual(code, 1)
        self.assertTrue(out.startswith('a.py:1: F401: unused\nlint: 1 finding in'))

    def test_an_error_is_never_a_pass(self):
        code, out, err = self.main([lint.Finding('a.py', 1, 'F401', 'unused')], ['zizmor crashed'])
        self.assertEqual(code, 2)
        self.assertIn('a.py:1: F401', out)
        self.assertIn('lint: error: zizmor crashed', err)

    def test_only_some_tools_and_paths(self):
        code, _, _ = self.main([], [], '--only', 'ruff', '--only', 'suppressions', str(lint.ROOT / 'tools'))
        self.assertEqual((code, self.names), (0, ['ruff', 'suppressions']))
        code, _, err = self.main([], [], str(lint.ROOT / 'docs'))
        self.assertEqual((code, self.names), (2, None))
        self.assertIn('no file that lint reads', err)


class SettingsTest(unittest.TestCase):
    """Nothing is suppressed for a file or folder (static_analysis/D-3)."""

    def test_ruff_switches_off_no_rule_for_a_file(self):
        settings = tomllib.loads((lint.ROOT / lint.RUFF_CONFIG).read_text(encoding='utf-8'))
        self.assertEqual(settings['lint'], {'select': ['F', 'E9', 'B', 'RUF100']})   # static_analysis/D-28
        self.assertEqual({folder + '/' for folder in settings['extend-exclude']}, set(lint.VENDORED))

    def test_zizmor_switches_off_one_rule(self):
        text = (lint.ROOT / lint.ZIZMOR_CONFIG).read_text(encoding='utf-8')
        lines = [line.strip() for line in text.splitlines() if line.strip() and not line.lstrip().startswith('#')]
        self.assertEqual(lines, ['rules:', 'self-repository:', 'disable: true'])      # static_analysis/D-29

    def test_no_tool_has_other_settings_in_the_repo(self):
        names = [Path(name).name for name in lint.listed_files(lint.ROOT) if not name.startswith(lint.VENDORED)]
        for name in ('.ruff.toml', '.shellcheckrc', 'shellcheckrc', 'actionlint.yaml', 'actionlint.yml'):
            self.assertNotIn(name, names)


if __name__ == '__main__':
    unittest.main()
