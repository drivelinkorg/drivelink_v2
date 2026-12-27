"""tools/sanitizers.py: reading reports, and the run's result with a fake control and a fake ctest."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import sanitizers

SOURCE = (sanitizers.ROOT / 'host/vdev/src/main.cpp').as_posix()
UNDEFINED = f'''{SOURCE}:12:7: runtime error: load of misaligned address 0x7ffe1 for type 'int'
0x7ffe1: note: pointer points here
    #0 0x5581 in run {SOURCE}:12
'''
ADDRESS = f'''=================================================================
==41==ERROR: AddressSanitizer: heap-use-after-free on address 0x502 at pc 0x55 bp 0x7f sp 0x7e
READ of size 4 at 0x502 thread T0
    #0 0x7f01 in memcpy /usr/src/gcc/libsanitizer/memcpy.inc:115
    #1 0x5581 in drivelink::run(int, char**) {SOURCE}:77
    #2 0x5582 in main {SOURCE}:90
SUMMARY: AddressSanitizer: heap-use-after-free {SOURCE}:77 in drivelink::run(int, char**)
'''
LEAKS = f'''
=================================================================
==42==ERROR: LeakSanitizer: detected memory leaks

Direct leak of 8 byte(s) in 1 object(s) allocated from:
    #0 0x7f01 in operator new(unsigned long) /usr/src/gcc/asan_new_delete.cpp:95
    #1 0x5581 in open {SOURCE}:5

Direct leak of 4 byte(s) in 1 object(s) allocated from:
    #0 0x7f01 in malloc (/lib/libasan.so.8+0x1) (BuildId: 1)
    #1 0x5581 in close {SOURCE}:9

SUMMARY: AddressSanitizer: 12 byte(s) leaked in 2 allocation(s).
'''
THREAD = f'''==================
WARNING: ThreadSanitizer: data race (pid=43)
  Write of size 4 at 0x5570 by main thread:
    #0 main {SOURCE}:30 (vdev+0x1) (BuildId: 2)
SUMMARY: ThreadSanitizer: data race {SOURCE}:30 in main
==================
'''


def findings(text):
    return [(found.place, found.rule, found.message) for found in sanitizers.parse(text, 'vdev')]


class ParseTest(unittest.TestCase):
    def test_each_kind_names_our_own_line(self):
        self.assertEqual(findings(UNDEFINED), [
            ('host/vdev/src/main.cpp:12', 'undefined-behaviour', "load of misaligned address 0x7ffe1 for type 'int'")])
        [(place, rule, message)] = findings(ADDRESS)
        self.assertEqual((place, rule), ('host/vdev/src/main.cpp:77', 'address'))
        self.assertTrue(message.startswith('heap-use-after-free on'))
        self.assertEqual(findings(THREAD), [('host/vdev/src/main.cpp:30', 'thread', 'data race')])

    def test_each_leak_of_a_process_is_a_finding(self):
        self.assertEqual(findings(LEAKS), [
            ('host/vdev/src/main.cpp:5', 'leak', 'Direct leak of 8 byte(s) in 1 object(s)'),
            ('host/vdev/src/main.cpp:9', 'leak', 'Direct leak of 4 byte(s) in 1 object(s)')])

    def test_a_leak_with_only_indirect_parts_has_a_place(self):
        self.assertEqual(findings(LEAKS.replace('Direct', 'Indirect'))[0],
                         ('host/vdev/src/main.cpp:5', 'leak', 'Indirect leak of 8 byte(s) in 1 object(s)'))

    def test_several_reports_of_one_process(self):
        self.assertEqual([rule for _, rule, _ in findings(UNDEFINED + ADDRESS + THREAD)],
                         ['undefined-behaviour', 'address', 'thread'])

    def test_a_report_without_our_files_keeps_the_place_it_has(self):
        self.assertEqual(findings('==1==ERROR: AddressSanitizer: SEGV on unknown address\n    #0 0x1 in f /usr/x.cpp:3\n')[0][0],
                         '/usr/x.cpp:3')
        built = (sanitizers.ROOT / 'build/san/_deps/x.cpp').as_posix()  # a dependency that the build fetched
        self.assertIsNone(sanitizers.in_repository(built))
        self.assertEqual(findings('==1==ERROR: AddressSanitizer: SEGV on unknown address\n')[0][0], 'unknown:0')

    def test_a_text_of_an_unknown_kind_is_a_finding(self):
        self.assertEqual(findings('==9==AddressSanitizer CHECK failed\n'),
                         [('unknown:0', 'sanitizer', 'a report of an unknown kind')])
        self.assertEqual(findings('\n'), [])

    def test_a_thread_the_leak_checker_could_not_read_is_no_finding(self):
        notice = '==link_probe==7==Unable to get registers from thread 9.\n'
        self.assertEqual(findings(notice * 2), [])
        self.assertEqual(findings(notice + LEAKS), findings(LEAKS))
        self.assertEqual(len(findings(notice + 'something else\n')), 1)


class RunTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.build = Path(folder.name).resolve()
        (self.build / sanitizers.CONTROL).touch()
        self.control = {'leak': LEAKS}  # {planted bug: what it reports}
        self.expected = 'leak\tleaked\n'
        self.reports = {}  # {file name: text} that the tests' processes write
        self.ctest_code = 0
        self.ctest = None

    def fake_run(self, argv, env=None, **_):
        folder = env and Path(env['ASAN_OPTIONS'].partition("log_path='")[2].partition("'")[0]).parent
        if argv[0] == 'ctest':
            self.ctest = argv
            for name, text in self.reports.items():
                (folder / name).write_text(text, encoding='utf-8')
            return subprocess.CompletedProcess(argv, self.ctest_code)
        self.assertEqual(argv[0], self.build / sanitizers.CONTROL)
        if len(argv) == 1:
            return subprocess.CompletedProcess(argv, 0, stdout=self.expected)
        if self.control.get(argv[1]):
            (folder / f'report.{sanitizers.CONTROL}.1').write_text(self.control[argv[1]], encoding='utf-8')
        return subprocess.CompletedProcess(argv, 1)

    def run_tool(self, *arguments):
        out = io.StringIO()
        with mock.patch.object(sanitizers.subprocess, 'run', self.fake_run), contextlib.redirect_stdout(out):
            code = sanitizers.main([str(self.build), *arguments])
        return code, out.getvalue()

    def test_unread_threads_are_counted_and_pass(self):
        notice = '==vdev==7==Unable to get registers from thread 9.\n'
        self.reports = {'report.vdev.7': notice * 2, 'report.vdev.8': notice}
        code, out = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('could not read 3 threads of 2 processes', out)

    def test_a_clean_run_passes(self):
        code, out = self.run_tool('--parallel', '2', '--', '-L', 'agent')
        self.assertEqual(code, 0)
        self.assertIn('Control: 1 planted bugs, each reported', out)
        self.assertIn('Tests passed; 0 different sanitizer reports', out)
        self.assertEqual(self.ctest[-4:], ['--parallel', '2', '-L', 'agent'])
        self.assertIn('--no-tests=error', self.ctest)

    def test_a_report_fails_a_run_whose_tests_passed(self):
        self.reports = {'report.drivelink-vdev.7': UNDEFINED, 'report.drivelink-vdev.8': UNDEFINED.replace('7ffe1', '7aaa9'),
                        'report.host_tests.9': UNDEFINED}
        code, out = self.run_tool()
        self.assertEqual(code, 1)
        self.assertEqual(out.count('host/vdev/src/main.cpp:12: undefined-behaviour:'), 1)  # one bug, whatever its address
        self.assertIn('reported 3 times by drivelink-vdev, host_tests', out)
        self.assertIn('Tests passed; 1 different sanitizer reports', out)

    def test_a_failed_test_fails_a_run_without_reports(self):
        self.ctest_code = 8
        self.assertEqual(self.run_tool()[0], 1)

    def test_reports_of_an_earlier_run_do_not_count(self):
        self.reports = {'report.host_tests.9': THREAD}
        self.assertEqual(self.run_tool()[0], 1)
        self.reports = {}
        self.assertEqual(self.run_tool()[0], 0)

    def test_a_build_that_misses_a_planted_bug_runs_no_test(self):
        self.control = {'leak': ''}
        code, out = self.run_tool()
        self.assertEqual((code, self.ctest), (1, None))
        self.assertIn('the planted bug leak was not reported', out)
        self.expected = ''
        self.assertEqual((self.run_tool()[0], self.ctest), (1, None))

    def test_a_build_without_the_control_is_refused(self):
        (self.build / sanitizers.CONTROL).unlink()
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
            self.run_tool()
        self.assertIn('DRIVELINK_SANITIZE', err.getvalue())

    def test_the_options_of_the_caller_stay(self):
        env = sanitizers.environment(self.build, {'ASAN_OPTIONS': 'detect_leaks=0', 'PATH': 'x'})
        self.assertTrue(env['ASAN_OPTIONS'].startswith('detect_leaks=0:detect_stack_use_after_return=1:'))
        self.assertTrue(env['TSAN_OPTIONS'].startswith("suppressions='"))
        self.assertEqual(env['PATH'], 'x')

    def test_each_thread_suppression_names_one_function_and_has_a_reason(self):
        lines = sanitizers.THREAD_SUPPRESSIONS.read_text(encoding='utf-8').splitlines()
        entries = [index for index, line in enumerate(lines) if line and not line.startswith('#')]
        self.assertTrue(entries)
        for index in entries:
            self.assertRegex(lines[index], r'\Arace:[\w:~]+::[\w~]+\Z')
            self.assertRegex(lines[index - 1], r'\A# \w')


if __name__ == '__main__':
    unittest.main()
