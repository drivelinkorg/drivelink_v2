"""tools/codeql.py, with canned results: neither CodeQL nor a download is needed."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import re
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import codeql

RULE = 'py/path-injection'


def location(name, line=None):
    region = {} if line is None else {'region': {'startLine': line}}
    return [{'physicalLocation': {'artifactLocation': {'uri': name}, **region}}]


def result(name, line, rule=RULE, text='This path depends on a [user value](1).\nAnd more.'):
    return {'ruleId': rule, 'message': {'text': text}, 'locations': location(name, line)}


def sarif(results=(), read=('a.py',), ok=True, language='py'):
    notes = [{'descriptor': {'id': f'{language}/diagnostics/successfully-extracted-files'}, 'locations': location(name)}
             for name in read]
    notes.append({'descriptor': {'id': 'cli/platform'}, 'message': {'text': ''}})   # has no place
    return {'version': '2.1.0', 'runs': [{'results': list(results),
                                          'invocations': [{'executionSuccessful': ok, 'toolExecutionNotifications': notes}]}]}


class FilesTest(unittest.TestCase):
    def chosen(self, language, *names):
        return [name for name in names if codeql.wanted(codeql.LANGUAGES[language], name)]

    def test_each_language_reads_its_files(self):
        names = ('tools/a.py', 'guide/x.mjs', 'guide/y.ts', 'guide/package.json', 'guide/data.json', '.github/workflows/ci.yml',
                 '.github/actions/x/action.yml', '.github/dependabot.yml', 'defs/x.yaml', 'src/a.cpp', 'src/a.hpp')
        self.assertEqual(self.chosen('python', *names), ['tools/a.py'])
        self.assertEqual(self.chosen('javascript', *names), ['guide/x.mjs', 'guide/y.ts', 'guide/package.json'])
        self.assertEqual(self.chosen('actions', *names), ['.github/workflows/ci.yml', '.github/actions/x/action.yml'])
        self.assertEqual(self.chosen('cpp', *names), ['src/a.cpp', 'src/a.hpp'])

    def test_vendored_files_are_left_out_but_for_the_headers_that_ours_include(self):
        names = ('vendor/x/a.py', 'vendor/x/a.c', 'vendor/x/a.h', 'guide/vendor/x/a.js',
                 'firmware/test/native/third_party/doctest/doctest.h')
        self.assertEqual(self.chosen('python', *names) + self.chosen('javascript', *names), [])
        self.assertEqual(self.chosen('cpp', *names), ['vendor/x/a.h', 'firmware/test/native/third_party/doctest/doctest.h'])
        self.assertEqual(codeql.ours(codeql.LANGUAGES['cpp'], ['vendor/x/a.h', 'src/a.h']), {'src/a.h'})

    def test_the_copy_holds_the_files_that_exist(self):
        with tempfile.TemporaryDirectory() as folder:
            root, target = Path(folder) / 'repo', Path(folder) / 'copy'
            (root / 'sub').mkdir(parents=True)
            (root / 'sub/a.py').write_text('x', encoding='utf-8')
            self.assertEqual(codeql.stage(root, ['sub/a.py', 'deleted.py'], target), ['sub/a.py'])
            self.assertEqual((target / 'sub/a.py').read_text(encoding='utf-8'), 'x')


    def test_a_hidden_folder_is_named_to_the_javascript_analysis(self):
        # Without its name CodeQL leaves .vscode/ out, and the run fails on the unread files.
        self.assertEqual(codeql.hidden_folders({'guide/a.mjs', '.vscode/x/src/b.ts', '.vscode/c.ts', 'x/.y/d.js'}),
                         ['.vscode', 'x/.y'])
        seen = {}

        def run(_name, *arguments):
            if arguments[1] == 'create':
                seen['config'] = [json.loads(Path(option.partition('=')[2]).read_text(encoding='utf-8'))
                                  for option in map(str, arguments) if option.startswith('--codescanning-config=')]
            else:
                Path(next(str(option) for option in arguments if str(option).startswith('--output='))
                     .partition('=')[2]).write_text('{}', encoding='utf-8')

        for language, name, config in (('javascript', '.vscode/a.ts', [{'paths': ['.', '.vscode']}]),
                                       ('javascript', 'guide/a.ts', []), ('python', '.vscode/a.py', [])):
            with tempfile.TemporaryDirectory() as folder, mock.patch.object(codeql, 'codeql', side_effect=run):
                root = Path(folder) / 'repo'
                (root / name).parent.mkdir(parents=True)
                (root / name).write_text('x', encoding='utf-8')
                codeql.analyse(language, root, [name], Path(folder) / 'scratch', 1, 2048)
            self.assertEqual(seen['config'], config, name)


class ResultsTest(unittest.TestCase):
    def test_a_finding(self):
        finding, = codeql.parse('python', sarif([result('a%20b.py', 7)]))[0]
        self.assertEqual(str(finding), f'a b.py:7: {RULE}: This path depends on a user value. And more.\n'
                                       '    https://codeql.github.com/codeql-query-help/python/py-path-injection/')

    def test_a_run_that_failed_or_cannot_be_read_is_an_error(self):
        for data in (sarif(ok=False), {}, {'runs': []}, sarif([{'ruleId': RULE}])):
            with self.subTest(data), self.assertRaises(codeql.CodeqlError):
                codeql.parse('python', data)

    def test_a_file_that_was_not_read_is_an_error(self):
        with self.assertRaisesRegex(codeql.CodeqlError, r'could not read 1 of 2 files: b\.py'):
            codeql.report('python', sarif(), {'a.py': '', 'b.py': ''})
        # The C++ of a microcontroller can be beyond an analysis without a build, but not all of it.
        files = ['a.cpp', 'b.cpp', 'c.cpp', 'd.cpp']
        done = codeql.report('cpp', sarif(read=files[:3], language='cpp'), dict.fromkeys(files, ''))
        self.assertIn('in 3 of 4 files', done.summary)
        for read, given in (([], files[:1]), (files[:2], files)):
            with self.assertRaisesRegex(codeql.CodeqlError, f'could not read {len(given) - len(read)} of {len(given)}'):
                codeql.report('cpp', sarif(read=read), dict.fromkeys(given, ''))

    def test_a_file_that_could_not_be_parsed_was_not_read(self):
        # CodeQL names it among the extracted files too, and finds nothing in it.
        for kind in ('py/diagnostics/syntax-error', 'py/diagnostics/extraction-warnings', 'js/parse-error',
                     'js/diagnostics/extraction-errors'):
            data = sarif(read=['a.py', 'b.py'])
            data['runs'][0]['invocations'][0]['toolExecutionNotifications'].append(
                {'descriptor': {'id': kind}, 'locations': location('b.py', 3), 'message': {'text': ''}})
            with self.subTest(kind), self.assertRaisesRegex(codeql.CodeqlError, r'could not read 1 of 2 files: b\.py'):
                codeql.report('python', data, {'a.py': '', 'b.py': ''})

    def test_findings_in_vendored_headers_are_left_out(self):
        data = sarif([result('vendor/x/a.h', 3), result('a.cpp', 4)], read=['a.cpp'], language='cpp')
        done = codeql.report('cpp', data, {'a.cpp': ''})
        self.assertEqual([finding.file for finding in done.findings], ['a.cpp'])
        self.assertEqual([codeql.place(item) for item in done.sarif['runs'][0]['results']], [('a.cpp', 4)])


class SuppressionTest(unittest.TestCase):
    def report(self, text, *results, name='a.py'):
        return codeql.report('python', sarif(results, read=[name]), {name: text})

    def test_a_marker_covers_its_rule_on_the_next_line(self):
        for text in (f'x\n# codeql[{RULE}] the path is fixed\nopen(x)\n', f'x\n    // codeql[{RULE}] fixed\nopen(x)\n',
                     f'x\n# codeql[py/other, {RULE}] fixed\nopen(x)\n'):
            done = self.report(text, result('a.py', 3), result('a.py', 3, 'py/other'))
            self.assertEqual(done.findings if 'other' in text else [item.rule for item in done.findings],
                             [] if 'other' in text else ['py/other'], text)
            self.assertEqual((done.unused, len(done.sarif['runs'][0]['results'])), ([], len(done.findings)))

    def test_one_marker_covers_two_findings_of_its_rule(self):
        done = self.report(f'# codeql[{RULE}] fixed\nopen(x, y)\n', result('a.py', 2), result('a.py', 2, text='another'))
        self.assertEqual((done.findings, done.unused), ([], []))
        self.assertIn('2 suppressed', done.summary)

    def test_another_line_or_a_marker_behind_code_does_not_cover_it(self):
        for text in (f'# codeql[{RULE}] fixed\n\nopen(x)\n', f'\n\nopen(x)  # codeql[{RULE}] fixed\n',
                     f'\nx = 1  # codeql[{RULE}] fixed\nopen(x)\n'):
            self.assertEqual(len(self.report(text, result('a.py', 3)).findings), 1, text)

    def test_a_marker_that_matches_nothing_is_a_finding(self):
        done = self.report(f'x\n# codeql[{RULE}] fixed\nopen(x)\n')
        self.assertEqual([(item.file, item.line, item.rule) for item in done.unused], [('a.py', 2, 'unused-suppression')])

    def test_in_the_cpp_it_is_a_note(self):
        # Without a build, two runs can differ by a finding.
        done = codeql.report('cpp', sarif(read=['a.cpp']), {'a.cpp': '// codeql[cpp/some-rule] fixed\nopen(x);\n'})
        self.assertEqual((done.findings, done.unused, len(done.notes)), ([], [], 1))


class RunTest(unittest.TestCase):
    def main(self, *argv, reports=(), missing=()):
        def analyse(name, *_args):
            answer = dict(reports)[name]
            if isinstance(answer, Exception):
                raise answer
            return answer
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(codeql, 'analyse', side_effect=analyse), \
                mock.patch.object(codeql, 'problems', return_value=list(missing)), \
                mock.patch.object(codeql, 'share', return_value=(1, 2048)), \
                mock.patch.object(codeql, 'listed_files', return_value=['a.py']), \
                redirect_stdout(out), redirect_stderr(err):
            code = codeql.main(list(argv))
        return code, out.getvalue(), err.getvalue()

    def test_the_exit_code_and_the_output(self):
        clean, bad = (sarif(), {'a.py': ''}), (sarif([result('a.py', 1)]), {'a.py': ''})
        code, out, _ = self.main('run', 'python', reports={'python': clean})
        self.assertEqual((code, 'no findings in 1 of 1 files' in out), (0, True))
        code, out, _ = self.main('run', 'python', reports={'python': bad})
        self.assertEqual((code, f'a.py:1: {RULE}: ' in out), (1, True))

    def test_a_note_does_not_fail_the_run(self):
        text = '// codeql[cpp/some-rule] fixed\nopen(x);\n'
        code, out, _ = self.main('run', 'cpp', reports={'cpp': (sarif(read=['a.cpp']), {'a.cpp': text})})
        self.assertEqual((code, 'note: a.cpp:1: ' in out), (0, True), out)

    def test_only_the_count_is_public(self):
        with tempfile.TemporaryDirectory() as folder:
            code, out, err = self.main('run', 'python', '--count-only', '--sarif', folder,
                                       reports={'python': (sarif([result('a.py', 1)]), {'a.py': ''})})
            written = json.loads((Path(folder) / 'python.sarif').read_text(encoding='utf-8'))
        self.assertEqual((code, err), (1, ''))
        self.assertRegex(out, r'\Acodeql: python: 1 finding in 1 of 1 files, 0 suppressed \(\d+ s\)\n\Z')
        self.assertEqual(len(written['runs'][0]['results']), 1)
        # A finding that moved off its marker, and CodeQL's own output, would say where one is.
        text = '// codeql[cpp/some-rule] fixed\n\nopen(x);\n'
        code, out, _ = self.main('run', 'cpp', '--count-only', reports={'cpp': (
            sarif([result('a.cpp', 3, 'cpp/some-rule')], read=['a.cpp']), {'a.cpp': text})})
        self.assertRegex(out, r'\Acodeql: cpp: 1 finding in 1 of 1 files, 0 suppressed, 1 unused suppressions \(\d+ s\)\n\Z')
        crash = codeql.CodeqlError('cpp: it crashed', 'at a.cpp:3')
        for options, shown in (((), True), (('--count-only',), False)):
            code, _, err = self.main('run', 'cpp', *options, reports={'cpp': crash})
            self.assertEqual((code, 'it crashed' in err, 'a.cpp' in err), (2, True, shown))

    def test_a_crash_is_an_error_and_the_other_languages_still_report(self):
        code, out, err = self.main('run', 'python', 'actions', reports={
            'python': (sarif([result('a.py', 1)]), {'a.py': ''}), 'actions': codeql.CodeqlError('actions: it crashed')})
        self.assertEqual((code, RULE in out, 'actions: it crashed' in err), (2, True, True))
        code, _, err = self.main('run', 'python', reports={'python': json.JSONDecodeError('cut off', '{', 1)})
        self.assertEqual((code, 'python: JSONDecodeError' in err), (2, True))

    def test_what_is_missing_ends_the_run_with_the_fix(self):
        code, _, err = self.main('run', missing=['CodeQL is not installed'])
        self.assertEqual((code, 'CodeQL is not installed' in err), (2, True))

    def test_a_failed_command_shows_what_codeql_said(self):
        with mock.patch.object(codeql.subprocess, 'run', return_value=mock.Mock(returncode=2, stdout=b'out of memory')), \
                self.assertRaisesRegex(codeql.CodeqlError, r'`codeql database create` ended with 2') as caught:
            codeql.codeql('python', 'database', 'create', 'x')
        self.assertEqual(caught.exception.output, 'out of memory')


class InstallTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)

    @unittest.skipIf(sys.version_info < (3, 14), 'only Python 3.14 unpacks .zst')
    def test_the_hash_decides_whether_it_is_unpacked(self):
        with tarfile.open(self.home / 'bundle', 'w:zst') as tar:
            info = tarfile.TarInfo('codeql/codeql')
            info.size = 4
            tar.addfile(info, io.BytesIO(b'tool'))
        data = (self.home / 'bundle').read_bytes()

        def download(url, target):
            self.assertEqual(url, 'https://github.com/github/codeql-action/releases/download/codeql-bundle-v1.2.3/'
                                  'codeql-bundle-python-linux64.tar.zst')
            target.write_bytes(data)
        with mock.patch('pinned_download.download', side_effect=download) as downloads:
            with mock.patch.object(codeql, 'pins', return_value=('1.2.3', {'python': '0' * 64})), \
                    self.assertRaisesRegex(codeql.DownloadError, 'not the one in tools/codeql.json'):
                codeql.install_one('python', self.home)
            self.assertEqual(list((self.home / '.cache/drivelink/codeql/1.2.3').iterdir()), [])
            with mock.patch.object(codeql, 'pins', return_value=('1.2.3', {'python': hashlib.sha256(data).hexdigest()})):
                self.assertIn('installed', codeql.install_one('python', self.home))
                self.assertEqual(codeql.program('python', self.home).read_bytes(), b'tool')
                self.assertIn('there already', codeql.install_one('python', self.home))
        self.assertEqual(downloads.call_count, 2)

    def test_only_linux_installs(self):
        with mock.patch.object(codeql.sys, 'platform', 'win32'), mock.patch.object(codeql, 'install_one') as one, \
                self.assertRaisesRegex(codeql.CodeqlError, 'inside WSL'):
            codeql.install(['python'])
        one.assert_not_called()

    def test_what_is_missing_names_the_command(self):
        with mock.patch.object(codeql.sys, 'platform', 'linux'), \
                mock.patch.object(codeql.platform, 'machine', return_value='x86_64'), \
                mock.patch.object(codeql.shutil, 'which', return_value=None):
            install, node = codeql.problems(['python', 'javascript'], self.home)
            self.assertIn('python3 tools/codeql.py install python javascript', install)
            self.assertIn('Node.js', node)
            self.assertEqual(len(codeql.problems(['python'], self.home)), 1)
        with mock.patch.object(codeql.sys, 'platform', 'win32'):
            self.assertIn('inside WSL', codeql.problems(['python'], self.home)[0])

    def test_each_language_has_a_pin(self):
        version, hashes = codeql.pins()
        self.assertRegex(version, r'\A\d+\.\d+\.\d+\Z')
        self.assertEqual(sorted(hashes), sorted(codeql.LANGUAGES))
        self.assertTrue(all(re.fullmatch('[0-9a-f]{64}', value) for value in hashes.values()))


if __name__ == '__main__':
    unittest.main()
