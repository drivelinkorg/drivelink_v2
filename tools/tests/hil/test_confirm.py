"""`hil.py confirm`, and the state of each harness in `status`. No board and no port."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import unittest
from unittest.mock import patch

from runner_fakes import FolderTest, bench_file  # first: it puts tools/ on the path
import hil
from bench import confirm
from bench.lock import BenchLock, bench_lock_path
from hilrun import wiring


class ConfirmTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.inventory = bench_file(self.folder, 'fixture')

    def hil(self, *argv, terminal=False, typed=''):
        """The exit code and the output of a command, at a terminal where a person types `typed`."""
        out = io.StringIO()
        with patch.object(hil, 'is_terminal', return_value=terminal), patch('sys.stdin', io.StringIO(typed)), \
                redirect_stdout(out), redirect_stderr(out):
            code = hil.main([*argv, '--inventory', str(self.inventory)])
        return code, out.getvalue()

    def stored(self):
        return sorted(path.name for path in self.folder.glob('confirm-*.json'))

    def by(self):
        return confirm.read_json(self.folder / 'confirm-fixture.json')['by']

    def test_the_list_names_each_harness_and_its_state(self):
        code, out = self.hil('confirm')
        self.assertEqual((code, out.splitlines()), (0, ['fixture: wired (h723, main, the fixture), not confirmed',
                                                        'a: not wired (f411, h723, main, s3-aux, the fixture)',
                                                        'b: not wired (h723, s3-aux)']))
        self.hil('confirm', 'fixture', '--by-agent')
        self.assertRegex(self.hil('confirm')[1], r'fixture: wired .*, confirmed until 20\d\d-\d\d-\d\d \d\d:\d\d\S+ by agent')

    def test_a_person_at_a_terminal_sees_the_lines_and_says_yes(self):
        code, out = self.hil('confirm', 'fixture', terminal=True, typed='yes\nconfirm\n')
        self.assertEqual(code, 0, out)
        for text in ("Harness 'fixture' should connect:", 'main  GPIO39  -> fixture GP6  (pwm)', 'h723  NRST    -> fixture GP22  (reset)',
                     'for 12 hours. [confirm/skip]', 'Type one of: confirm, skip', 'fixture: confirmed until 20'):
            self.assertIn(text, out)
        self.assertEqual((self.stored(), self.by()), (['confirm-fixture.json'], 'terminal'))

    def test_anything_else_at_the_terminal_stores_nothing(self):
        for typed in ('skip\n', ''):
            with self.subTest(typed):
                code, out = self.hil('confirm', 'fixture', terminal=True, typed=typed)
                self.assertEqual((code, self.stored()), (2, []))
                self.assertIn('Nothing was stored.', out)

    def test_without_a_terminal_it_names_the_ways(self):
        code, out = self.hil('confirm', 'fixture', typed='confirm\n')
        self.assertEqual((code, self.stored()), (3, []))
        self.assertIn('run `python tools/hil.py confirm fixture` at a terminal, or pass --by-agent', out)

    def test_an_agent_and_the_extension_pass_a_yes_on(self):
        for option, by in ((('--by-agent',), 'agent'), (('--client', 'vscode'), 'vscode')):
            with self.subTest(by):
                code, out = self.hil('confirm', 'fixture', *option)
                self.assertEqual((code, self.by()), (0, by), out)

    def test_the_question_and_the_yes_name_what_they_take_back(self):
        self.hil('confirm', 'fixture', '--by-agent')
        text = self.inventory.read_text(encoding='utf-8')
        # A harness of the S3 alone, wired instead: it shares the S3 and the fixture.
        self.inventory.write_text(text.replace('[harness.fixture]\nwired = true', '[harness.fixture]\nwired = false')
                                  + '\n[harness.s3]\nwired = true\n[harness.s3.main]\nreset_target = 0\n', encoding='utf-8')
        with patch.object(wiring, 'states'):  # as if nothing had looked at the changed file yet
            code, out = self.hil('confirm', 's3', terminal=True, typed='confirm\n')
        self.assertEqual((code, self.stored()), (0, ['confirm-s3.json']), out)
        self.assertIn('This takes back the confirmation of fixture', out)
        self.assertIn('fixture: confirmation withdrawn', out)

    def test_a_withdrawal_needs_no_bench_file_and_no_lock(self):
        self.hil('confirm', 'fixture', '--by-agent')
        self.inventory.write_text('broken = ', encoding='utf-8')
        with BenchLock(bench_lock_path()):
            self.assertEqual(self.hil('confirm', 'fixture', '--withdraw'), (0, 'fixture: confirmation withdrawn\n'))
        self.assertEqual(self.stored(), [])
        self.assertEqual(self.hil('confirm', 'fixture', '--withdraw'), (0, 'fixture: there was no confirmation\n'))

    def test_json_is_what_a_dialog_shows_and_stores_nothing(self):
        data = json.loads(self.hil('confirm', '--json')[1])
        self.assertEqual((data['version'], data['bench'], self.stored()), (1, str(self.inventory), []))
        fixture, other, _ = data['harnesses']
        self.assertEqual((fixture['harness'], fixture['wired'], fixture['confirmed'], fixture['refused']),
                         ('fixture', True, None, None))
        question = fixture['question']
        self.assertEqual((question['boards'], question['withdraws'], question['hours']), (['h723', 'main'], [], 12))
        self.assertIn({'board': 'main', 'pin': 'GPIO39', 'role': 'pwm', 'to': 'fixture GP6'}, question['lines'])
        self.assertIn('not wired', other['refused'])
        self.assertIsNone(other['question'])
        self.hil('confirm', 'fixture', '--client', 'vscode')
        [fixture] = json.loads(self.hil('confirm', 'fixture', '--json')[1])['harnesses']
        self.assertEqual((fixture['by'], bool(fixture['expires'])), ('vscode', True))

    def test_what_is_refused(self):
        for argv, message in ((('confirm', 'a', '--by-agent'), 'is not wired'),
                              (('confirm', 'c', '--by-agent'), "no harness 'c'"),
                              (('confirm', 'c'), "no harness 'c'"),
                              (('confirm', '../b', '--withdraw'), 'no harness name')):
            with self.subTest(argv):
                code, out = self.hil(*argv)
                self.assertEqual((code, self.stored()), (3, []))
                self.assertIn(message, out)
        for argv in (('confirm', '--by-agent'), ('confirm', '--withdraw'), ('confirm', '--client', 'vscode'),
                     ('confirm', 'fixture', '--client', 'someone'), ('confirm', 'fixture', '--by-agent', '--withdraw'),
                     ('confirm', 'fixture', '--by-agent', '--json')):
            with self.subTest(argv), self.assertRaises(SystemExit):
                self.hil(*argv)
        self.assertEqual(self.stored(), [])

    def test_the_status_shows_each_harness_and_ends_what_has_ended(self):
        self.hil('confirm', 'fixture', '--by-agent')
        with patch.object(hil, 'connected_port', return_value=None), patch.object(hil, 'last_passes', return_value={}):
            self.assertIn('harness fixture: wired (h723, main, the fixture), confirmed until', self.hil('status', '--all')[1])
            [fixture, other, _] = json.loads(self.hil('status')[1])['harnesses']
            self.assertEqual((fixture['by'], other['wired'], other['confirmed']), ('agent', False, None))
            text = self.inventory.read_text(encoding='utf-8')
            self.inventory.write_text(text.replace('servo = 47\n', 'servo = 42\n'), encoding='utf-8')
            self.assertIn('not confirmed', self.hil('status', '--all')[1])
        self.assertEqual(self.stored(), [])


if __name__ == '__main__':
    unittest.main()
