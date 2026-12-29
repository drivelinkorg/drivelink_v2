"""Case selection, verdicts, and cancellation for the VS Code software adapter."""

from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Event
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import panel_tests
from validation import plans


class SoftwareTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(TemporaryDirectory()))
        self.stopped = Event()
        self.suite = panel_tests.Suite(
            'sample', [sys.executable, '-m', 'unittest', 'discover', '-s', '.'], self.folder,
            plans.unit_test_env(), 30,
        )

    def collect(self, selected=None):
        out = StringIO()
        with redirect_stdout(out):
            panel_tests.forward_suite(self.suite, selected, self.stopped)
        return [json.loads(line) for line in out.getvalue().splitlines()]

    def test_discovery_and_exact_selection(self):
        (self.folder / 'test_example.py').write_text(
            'import unittest\n'
            'class Example(unittest.TestCase):\n'
            '    def test_case(self): self.fail("first case")\n'
            '    def test_case_longer(self): pass\n'
            '    @unittest.skip("missing feature")\n'
            '    def test_skip(self): pass\n',
            encoding='utf-8',
        )
        names = [entry['id'].split('|', 1)[1] for entry in self.collect()]
        self.assertEqual(names, ['test_example.Example.' + name for name in ('test_case', 'test_case_longer', 'test_skip')])
        failure, skipped = [entry for entry in self.collect([names[0], names[2]]) if entry['event'] == 'result']
        self.assertEqual((failure['id'], failure['state']), ('sample|' + names[0], 'failed'))
        self.assertIn('first case', failure['message'])
        self.assertEqual((skipped['state'], skipped['message']), ('skipped', 'missing feature'))

    def test_missing_case_cannot_pass(self):
        (self.folder / 'test_example.py').write_text(
            'import unittest\nclass Example(unittest.TestCase):\n    def test_one(self): pass\n', encoding='utf-8')
        [result] = [event for event in self.collect(['test_example.Example.test_gone']) if event['event'] == 'result']
        self.assertEqual((result['id'], result['state']), ('sample|test_example.Example.test_gone', 'errored'))

    def test_fixture_verdicts_override_body_results_and_keep_output(self):
        (self.folder / 'test_example.py').write_text(
            'import unittest\n'
            'class Failure(unittest.TestCase):\n'
            '    def test_body(self): print("body output")\n'
            '    @classmethod\n'
            '    def tearDownClass(cls): raise RuntimeError("fixture failed")\n'
            'class Skip(unittest.TestCase):\n'
            '    @classmethod\n'
            '    def setUpClass(cls): raise unittest.SkipTest("class disabled")\n'
            '    def test_body(self): pass\n', encoding='utf-8')
        events = self.collect([f'test_example.{cls}.test_body' for cls in ('Failure', 'Skip')])
        failure, skip = [event for event in events if event['event'] == 'result']
        self.assertEqual(failure['state'], 'errored')
        self.assertIn('fixture failed', failure['message'])
        self.assertEqual((skip['state'], skip['message']), ('skipped', 'class disabled'))
        self.assertIn('body output', next(event['text'] for event in events if event['event'] == 'output'))

    def test_pytest_failure_includes_the_vdev_diagnostics_section(self):
        emitted = []
        reporter = panel_tests.PytestResults(False, lambda **event: emitted.append(event))
        reporter.pytest_runtest_logreport(SimpleNamespace(
            when='call', outcome='failed', longrepr=None, longreprtext='Expected 1', nodeid='test_vdev',
            sections=[('module vdev stderr', 'transport closed')],
        ))
        reporter.pytest_runtest_logfinish('test_vdev')
        self.assertEqual(emitted[0]['message'], 'Expected 1\n\nmodule vdev stderr\ntransport closed')

    def test_cancelling_ends_the_test_and_its_child(self):
        done = self.folder / 'child-ran'
        child = f'from pathlib import Path; import time; time.sleep(2); Path({str(done)!r}).touch()'
        cmd = [sys.executable, '-c', child]
        (self.folder / 'test_example.py').write_text(
            'import subprocess, time, unittest\nfrom pathlib import Path\n'
            'class Example(unittest.TestCase):\n'
            '    def test_wait(self):\n'
            f'        subprocess.Popen({cmd!r})\n'
            '        Path("child-started").touch()\n'
            '        time.sleep(60)\n',
            encoding='utf-8',
        )

        def stop():
            if (self.folder / 'child-started').is_file():
                self.stopped.set()
            return Event.is_set(self.stopped)

        with mock.patch.object(self.stopped, 'is_set', side_effect=stop):
            self.assertEqual([event['event'] for event in self.collect(['test_example.Example.test_wait'])
                              if event['event'] != 'output'], ['start'])
        # Waiting by spawning an independent process keeps the verdict valid on Windows too.
        subprocess.run([sys.executable, '-c', 'import time; time.sleep(2.1)'], check=True)
        self.assertTrue(self.stopped.is_set())
        self.assertFalse(done.exists())

    def test_missing_ctest_build_explains_setup(self):
        with mock.patch.object(panel_tests, 'ROOT', self.folder):
            with self.assertRaisesRegex(ValueError, 'tools/dev.py host build'):
                list(panel_tests.vdev_suites(False))
