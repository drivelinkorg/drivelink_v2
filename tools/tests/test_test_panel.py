"""Case selection, verdicts, and cancellation for the VS Code software adapter."""

import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_panel
from validation import plans


class SoftwareTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.stopped = threading.Event()
        self.suite = test_panel.Suite(
            'sample', [sys.executable, '-m', 'unittest', 'discover', '-s', '.'], self.folder,
            plans.unit_test_env(), 30,
        )

    def collect(self, selected=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            test_panel.forward_suite(self.suite, selected, self.stopped)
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
        [result] = self.collect(['test_example.Example.test_gone'])
        self.assertEqual((result['id'], result['state']), ('sample|test_example.Example.test_gone', 'errored'))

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
            return threading.Event.is_set(self.stopped)

        with mock.patch.object(self.stopped, 'is_set', side_effect=stop):
            self.assertEqual([event['event'] for event in self.collect(['test_example.Example.test_wait'])], ['start'])
        # Waiting by spawning an independent process keeps the verdict valid on Windows too.
        subprocess.run([sys.executable, '-c', 'import time; time.sleep(2.1)'], check=True)
        self.assertTrue(self.stopped.is_set())
        self.assertFalse(done.exists())

    def test_missing_ctest_build_explains_setup(self):
        with mock.patch.object(test_panel, 'ROOT', self.folder):
            with self.assertRaisesRegex(ValueError, 'tools/dev.py host build'):
                list(test_panel.vdev_suites(False))
