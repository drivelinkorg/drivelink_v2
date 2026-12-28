"""Tests for bench.ota_return and for the OTA campaign that uses it, on a made-up board with two slots."""
import io
from contextlib import redirect_stdout
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import ota_smoke
from bench.cli import CliError
from bench.ota_return import bring_back, is_home
from bench.tests.fakes import OtaBoard
from ota_fixture import ota_fixture


class OtaReturnTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.a, self.b, self.c = (self.image(Path(folder.name) / f'{seed}.bin', seed) for seed in (11, 77, 5))
        (_, self.sha_a), (_, self.sha_b) = ota_smoke.identity(self.a), ota_smoke.identity(self.b)

    @staticmethod
    def image(path, seed):
        path.write_bytes(ota_fixture(seed, 'made-up', 4096, board_id=1, hwcaps_hash=7))
        return path

    def board(self, slot=0):
        return OtaBoard(ota_smoke.CORE_PROTOCOL_VERSION, self.sha_a, slot)

    def back(self, board, slot=0):
        bring_back(board, self.a, self.sha_a, self.sha_b, slot)

    def campaign(self, board, candidate=None):
        out = io.StringIO()
        with patch.object(ota_smoke, 'Device', side_effect=AssertionError('opened its own device')), redirect_stdout(out):
            try:
                ota_smoke.run('cli', None, self.a, candidate or self.b, cli=board)
            except (AssertionError, CliError) as error:
                return error, out.getvalue()
        return None, out.getvalue()

    def test_every_state_of_the_campaign_leads_back(self):
        states = {
            'home': (lambda board: None, []),
            'open upload': (lambda board: board('ota-begin', 512, '00' * 32), ['ota-abort']),
            'prepared upload': (lambda board: board('ota-upload', self.b, '--upload-only'), ['ota-abort']),
            'b pending': (lambda board: board('ota-upload', self.b, '--no-confirm'), ['reboot']),
            'b confirmed': (lambda board: board('ota-upload', self.b), ['ota-upload']),
            'b confirmed, upload of a open': (lambda board: (
                board('ota-upload', self.b), board('ota-upload', self.a, '--upload-only')),
                ['ota-abort', 'ota-upload']),
            'a pending': (lambda board: (
                board('ota-upload', self.b), board('ota-upload', self.a, '--no-confirm')), ['ota-confirm']),
        }
        for slot in (0, 1):
            for name, (leave, steps) in states.items():
                with self.subTest(state=name, slot=slot):
                    board = self.board(slot)
                    leave(board)
                    board.commands.clear()
                    self.back(board, slot)
                    self.assertTrue(is_home(board.status(), self.sha_a, slot))
                    self.assertEqual([op for op, *_ in board.commands if op not in ('ota-status', 'disarm')], steps)

    def test_a_trial_that_the_loader_could_not_record_takes_one_more_boot(self):
        for images, steps in (((self.b,), ['reboot', 'reboot']), ((self.b, self.a), ['ota-confirm', 'reboot', 'ota-confirm'])):
            board = self.board()
            for image in images[:-1]:
                board('ota-upload', image)
            board('ota-upload', images[-1], '--no-confirm')
            board.unrecorded = True
            board.commands.clear()
            with self.subTest(steps=steps):
                self.back(board, None)
                self.assertTrue(is_home(board.status(), self.sha_a, 0))
                self.assertEqual([op for op, *_ in board.commands if op not in ('ota-status', 'disarm')], steps)

    def test_a_lost_reply_to_the_confirmation_is_no_refusal(self):
        board = self.board()
        board('ota-upload', self.b)
        board('ota-upload', self.a, '--no-confirm')
        board.commands.clear()
        board.fail_at = 4  # ota-status, disarm, ota-status, ota-confirm
        with self.assertRaisesRegex(CliError, 'made to fail'):
            self.back(board)
        self.assertEqual(board.commands[-1], ('ota-confirm',))

    def test_without_a_slot_the_images_alone_say_what_the_campaign_left(self):
        """The H723's slot is a bit that an install flips, also one that its loader finished alone."""
        for slot in (0, 1):
            board = self.board(slot)
            self.back(board, None)
            board('ota-upload', self.b)
            self.back(board, None)
            self.assertTrue(is_home(board.status(), self.sha_a, None))
            board('ota-upload', self.c)
            with self.assertRaisesRegex(RuntimeError, 'did not leave this image or slot'):
                self.back(board, None)

    def test_another_image_or_slot_is_refused_untouched(self):
        def install(board, *images):
            for image in images:
                board('ota-upload', image)

        for name, leave, slot in (('another image', lambda board: install(board, self.c), 0),
                                  ('another image in the slot of a', lambda board: install(board, self.b, self.c), 0),
                                  ('a in the other slot', lambda board: None, 1),
                                  ('b in the slot of a', lambda board: install(board, self.b), 1),
                                  ('another image, unconfirmed', lambda board: board('ota-upload', self.c, '--no-confirm'), 0),
                                  ('a committed update', lambda board: setattr(board, 'boot', 1), 0)):
            with self.subTest(name):
                board = self.board()
                leave(board)
                before = board.status()
                board.commands.clear()
                with self.assertRaisesRegex(RuntimeError, 'did not leave this image or slot'):
                    self.back(board, slot)
                self.assertEqual((board.commands, board.status()), ([('ota-status',)], before))

    def test_an_armed_board_is_disarmed_first(self):
        board = self.board()
        board('ota-upload', self.b)
        board.arm_state = 1
        self.back(board)
        self.assertTrue(is_home(board.status(), self.sha_a, 0))

    def test_the_campaign_ends_where_it_started(self):
        for slot in (0, 1):
            board = self.board(slot)
            error, out = self.campaign(board)
            self.assertIsNone(error, out)
            self.assertIn('PASS', out)
            # The H723's loader copies flash first, and a second REBOOT would roll an unconfirmed image back.
            self.assertEqual(set(board.reboots), {(False, 'ota-status', 45)})
            self.assertTrue(is_home(board.status(), self.sha_a, slot))

    def test_the_campaign_fails_when_the_candidate_is_the_baseline(self):
        board = self.board()
        error, _ = self.campaign(board, self.a)
        self.assertIn('different ELF build hashes', str(error))
        self.assertTrue(is_home(board.status(), self.sha_a, 0))
        self.assertNotIn('ota-begin', [op for op, *_ in board.commands])

    def test_a_failure_at_any_command_brings_the_board_back(self):
        whole = self.board()
        self.campaign(whole)
        for lost_reply in (False, True):
            for number in range(1, len(whole.commands) + 1):
                board = self.board()
                board.fail_at, board.lost_reply = number, lost_reply
                error, out = self.campaign(board)
                with self.subTest(command=whole.commands[number - 1][0], number=number, lost_reply=lost_reply):
                    self.assertIsNotNone(error)
                    self.assertTrue(is_home(board.status(), self.sha_a, 0), out)


if __name__ == '__main__':
    unittest.main()
