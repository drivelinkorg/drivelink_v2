"""Tests for bench.confirm and bench.wiring: what a stored wiring confirmation covers, and when it ends."""
from dataclasses import replace
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import re
import tempfile
import threading
import unittest
from unittest import mock

from bench import confirm, write_json
from bench.inventory import FIXTURE_ROLE_PINS, read_bench
from bench.tests.fakes import EXAMPLE, bench_text, private_locks
from bench.wiring import FIXTURE_ENDS, harness_lines

ROOT = Path(__file__).resolve().parents[4]
NOW = datetime(2027, 1, 4, 9, tzinfo=timezone.utc)
S3_HARNESS = '\n[harness.s3]\nwired = false\n[harness.s3.main]\nreset_target = 0\n'
S3_AUX_HARNESS = '\n[harness.aux]\nwired = false\n' + re.search(
    r'\[harness\.b\.h723\.aux\.s3-aux\.roles\]\n(?:aux_.*\n)+', EXAMPLE.read_text(encoding='utf-8')).group().replace(
    'harness.b.', 'harness.aux.')


class ConfirmationTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.bench_file = self.folder / 'bench.toml'
        patched = mock.patch.dict(os.environ, private_locks(self.folder))
        patched.start()
        self.addCleanup(patched.stop)
        self.write(bench_text('fixture'))

    def write(self, text):
        self.bench_file.write_text(text, encoding='utf-8')

    def change(self, old, new):
        text = self.bench_file.read_text(encoding='utf-8')
        self.assertIn(old, text)
        self.write(text.replace(old, new, 1))

    def wire(self, *names, extra=''):
        self.write(bench_text(*names, text=EXAMPLE.read_text(encoding='utf-8') + extra))

    def confirm(self, name='fixture', by='terminal', now=NOW):
        shown = confirm.question(read_bench(self.bench_file), name)['digest']
        return confirm.confirm(self.bench_file, name, by, shown, now)

    def valid(self, now=NOW):
        return list(confirm.refresh(read_bench(self.bench_file), now))

    def goes_on(self, record):
        return confirm.still_confirmed(record, self.bench_file)

    def files(self):
        return sorted(path.name for path in self.folder.glob('confirm-*.json'))

    def test_a_yes_holds_for_twelve_hours(self):
        record = self.confirm(by='agent')
        self.assertEqual((record.boards, record.fixture, record.by), (('h723', 'main'), True, 'agent'))
        self.assertEqual(json.loads((self.folder / 'confirm-fixture.json').read_text(encoding='utf-8')), record.to_dict())
        self.assertEqual(self.valid(), ['fixture'])
        self.assertEqual(self.valid(NOW + timedelta(hours=12, seconds=-1)), ['fixture'])
        self.assertEqual(self.valid(NOW + timedelta(hours=12)), [])
        # Found ended once, it doesn't come back with a clock that goes back.
        self.assertEqual(self.valid(NOW + timedelta(hours=1)), [])
        self.confirm(now=NOW + timedelta(hours=13))
        self.assertEqual(self.valid(NOW + timedelta(hours=13)), ['fixture'])

    def test_a_time_in_the_future_ends_it(self):
        self.confirm()
        self.assertEqual(self.valid(NOW - timedelta(minutes=1)), [])
        self.assertEqual((self.files(), self.valid()), ([], []))

    def test_a_run_goes_on_over_the_twelve_hours_but_not_over_a_withdrawal(self):
        record = self.confirm()
        self.valid(NOW + timedelta(hours=14))
        self.assertTrue(self.goes_on(record))
        self.assertTrue(confirm.withdraw('fixture'))
        self.assertFalse(self.goes_on(record))
        self.assertFalse(confirm.withdraw('fixture'))
        self.confirm(now=NOW + timedelta(hours=15))
        self.assertTrue(self.goes_on(record))  # a new yes to the same wiring
        text = self.bench_file.read_text(encoding='utf-8')
        self.change('unconnected = [1, 2,', 'unconnected = [2,')
        self.assertFalse(self.goes_on(record))
        self.write(text)  # undone: it ended all the same
        self.assertFalse(self.goes_on(record))
        self.confirm(now=NOW + timedelta(hours=15))
        self.write('broken = ')
        self.assertFalse(self.goes_on(record))

    def test_each_change_of_the_wiring_ends_it_for_good(self):
        for old, new in (
                ('wired = true', 'wired = false'),
                ('servo = 47\n', 'servo = 42\n'),                                # a bare role
                ('unconnected = [1, 2,', 'unconnected = [2,'),
                ('unconnected = []', 'unconnected = ["PB0"]'),                  # of the other board on it
                ('device_id = "02444c010203"', 'device_id = "02444c010204"'),
                ('4bda4c051b115dbb"\npicoboot_serial = "4BDA4C051B115DBB"', '4bda4c051b115dbc"'),
                ('reset_target = 0        #', '#'),
                ('tags = ["bare"]\n# Must', 'tags = ["bare", "imu"]\n# Must'),
                ('driver_supply = false', 'driver_supply = true'),
                ('[harness.fixture]', '[harness.other]'),
        ):
            with self.subTest(old):
                text = bench_text('fixture')
                self.write(text)
                self.confirm()
                self.assertEqual(self.valid(), ['fixture'])
                self.change(old, new)
                if '4bda' in old:
                    self.change('usb_serial = "4BDA4C051B115DBB"', 'usb_serial = "4BDA4C051B115DBC"')
                if 'other' in new:
                    self.write(self.bench_file.read_text(encoding='utf-8').replace('[harness.fixture.', '[harness.other.'))
                self.assertEqual(self.valid(), [])
                self.write(text)
                self.assertEqual(self.valid(), [])

    def test_what_is_no_wiring_keeps_it(self):
        self.confirm()
        for old, new in (
                ('# note = "checked with a meter"', 'note = "checked twice"'),
                ('# note = "bare, no jumpers"', 'note = "on the left"'),
                ('usb_serial = "5A7B000001"', 'port = "COM3"'),
                ('name = "desk-1"', 'name = "desk-2"'),
                ('aux_nrst = "PD10"       # open-drain -> NRST', 'aux_nrst = "PD5"'),  # of a harness that isn't wired
                ('device_id = "0123456789ABCDEF89ABCDEF"\nprotocol = { usb_serial = "0123456789ABCDEF89ABCDEF"',
                 'device_id = "0123456789ABCDEF89ABCDEE"\nprotocol = { usb_serial = "0123456789ABCDEF89ABCDEE"'),
        ):
            with self.subTest(old):
                self.change(old, new)
                self.assertEqual(self.valid(), ['fixture'])

    def test_the_aux_boards_of_a_harness_count(self):
        for old, new in (('console = { usb_serial = "5A7B000002"', 'console = { usb_serial = "5A7B000003"'),
                         ('node = 0x28', 'node = 0x29'),
                         ('device_id = "0123456789ABCDEF89ABCDEF"\nprotocol = { usb_serial = "0123456789ABCDEF89ABCDEF"',
                          'device_id = "0123456789ABCDEF89ABCDEE"\nprotocol = { usb_serial = "0123456789ABCDEF89ABCDEE"')):
            with self.subTest(old):
                self.wire('a')
                self.assertEqual(self.confirm('a').boards, ('f411', 'h723', 'main', 's3-aux'))
                self.assertEqual(self.valid(), ['a'])
                self.change(old, new)
                self.assertEqual(self.valid(), [])

    def test_confirming_withdraws_every_other_harness_that_shares_something(self):
        extra = S3_HARNESS + S3_AUX_HARNESS
        for first, second, withdraws in (('fixture', 'a', True),   # the H723 and the fixture
                                         ('s3', 'fixture', True),  # the S3 and the fixture
                                         ('s3', 'a', True),        # the S3 and the fixture
                                         ('aux', 'a', True),       # the H723 and the aux
                                         ('s3', 'aux', False)):    # nothing
            with self.subTest(first=first, second=second):
                both = [] if withdraws else [first]
                self.wire(first, extra=extra)
                self.confirm(first)
                self.wire(second, *both, extra=extra)  # no command looks at the file in between
                shown = confirm.question(read_bench(self.bench_file), second)
                self.assertEqual(shown['withdraws'], [first] if withdraws else [])
                self.confirm(second)
                self.assertEqual(self.files(), sorted(f'confirm-{name}.json' for name in {second, *both}))
                self.wire(first, extra=extra)
                self.assertEqual(self.valid(), both)
                for name in (first, second):
                    confirm.withdraw(name)

    def test_only_a_shared_aux_board_withdraws_too(self):
        self.confirm()
        path = self.folder / 'confirm-old.json'
        path.write_text(json.dumps(dict(json.loads((self.folder / 'confirm-fixture.json').read_text(encoding='utf-8')),
                                        harness='old', boards=['s3-aux'], fixture=False)), encoding='utf-8')
        self.wire('aux', extra=S3_AUX_HARNESS)
        self.confirm('aux')
        self.assertEqual(self.files(), ['confirm-aux.json'])

    def test_the_old_confirmation_goes_before_the_new_one_is_written(self):
        self.confirm()
        self.wire('a')
        with mock.patch.object(confirm, 'write_json', side_effect=OSError('disk full')), self.assertRaises(OSError):
            self.confirm('a')
        self.assertEqual(self.files(), [])

    def test_a_broken_file_is_no_confirmation(self):
        good = self.confirm().to_dict()
        path = self.folder / 'confirm-fixture.json'
        for name, text in (
                ('no JSON', '{'), ('empty', ''), ('a list', '[]'), ('no field', json.dumps({'harness': 'fixture'})),
                ('longer than 12 h', json.dumps(dict(good, expires='2099-01-01T00:00:00+00:00'))),
                ('no time zone', json.dumps(dict(good, confirmed='2027-01-04T09:00:00'))),
                ('no time', json.dumps(dict(good, confirmed='now'))),
                ('another harness', json.dumps(dict(good, harness='a'))),
                ('an unknown source', json.dumps(dict(good, by='mail'))),
                ('boards as text', json.dumps(dict(good, boards='main'))),
                ('one field more', json.dumps(dict(good, extra=1)))):
            with self.subTest(name):
                path.write_text(text, encoding='utf-8')
                self.assertFalse(self.goes_on(confirm.Confirmation.from_dict(good)))
                self.assertEqual((self.valid(), self.files()), ([], []))
        path.write_text('{', encoding='utf-8')
        self.assertTrue(confirm.withdraw('fixture'))

    def test_a_harness_that_cannot_be_confirmed(self):
        for name, change, message in (
                ('a', None, "harness 'a' is not wired: set wired = true"),
                ('c', None, "no harness 'c' in .*; it has: a, b, fixture"),
                ('fixture', ('driver_supply = false', 'driver_supply = true'), 'main has a motor or a driver supply'),
                ('fixture', ('motor = false\n\n# M14', 'motor = true\n\n# M14'), 'h723 has a motor or a driver supply')):
            with self.subTest(message):
                self.write(bench_text('fixture'))
                if change:
                    self.change(*change)
                with self.assertRaisesRegex(ValueError, message):
                    confirm.question(read_bench(self.bench_file), name)
                with self.assertRaisesRegex(ValueError, message):
                    confirm.confirm(self.bench_file, name, 'terminal', 'whatever', NOW)
                self.assertEqual(self.files(), [])
        self.write(bench_text('fixture'))
        with self.assertRaisesRegex(ValueError, "not 'mail'"):
            self.confirm(by='mail')
        for name in ('../bench', 'Fixture', ''):
            with self.subTest(name), self.assertRaisesRegex(ValueError, 'no harness name'):
                confirm.withdraw(name)

    def test_a_yes_to_a_wiring_that_changed_since_the_question_is_refused(self):
        self.confirm()  # an older yes, which that change ends too
        shown = confirm.question(read_bench(self.bench_file), 'fixture')['digest']
        self.change('servo = 47\n', 'servo = 42\n')
        with self.assertRaisesRegex(ValueError, 'changed in .* since the question'):
            confirm.confirm(self.bench_file, 'fixture', 'terminal', shown, NOW)
        self.assertEqual(self.files(), [])

    def test_a_withdrawal_and_a_new_confirmation_are_one_step_for_the_others(self):
        waited = []

        def write(path, data):
            other = threading.Thread(target=confirm.withdraw, args=('fixture',))
            other.start()
            other.join(.2)
            waited.append(other)
            self.assertTrue(other.is_alive(), 'another command got in between')
            write_json(path, data)

        with mock.patch.object(confirm, 'write_json', side_effect=write):
            self.confirm()
        waited[0].join(10)
        self.assertEqual(self.files(), [])  # the withdrawal came after it

    def test_a_command_uses_it_only_with_the_bench_file_that_it_read(self):
        inventories = [read_bench(self.bench_file).inventory(board) for board in ('main', 'h723')]
        record = self.confirm(now=datetime.now(timezone.utc))
        self.assertEqual([confirm.held_by(inventory) for inventory in inventories], [record, record])
        text = self.bench_file.read_text(encoding='utf-8')
        for inventory in inventories:
            confirm.check_copy(record, inventory)
        with self.assertRaisesRegex(ValueError, "harness 'a' is not for the wiring of main"):
            confirm.check_copy(replace(record, harness='a'), inventories[0])
        self.change('servo = 47\n', 'servo = 42\n')
        with self.assertRaisesRegex(ValueError, 'changed since this command read it'):
            confirm.held_by(inventories[0])
        with self.assertRaisesRegex(ValueError, 'is not for the wiring of main'):
            confirm.check_copy(record, inventories[0])
        self.write(text)  # undone: it ended all the same
        self.assertIsNone(confirm.held_by(inventories[0]))
        # A run of a board on no harness ends it too.
        self.confirm(now=datetime.now(timezone.utc))
        self.wire()
        self.assertIsNone(confirm.held_by(read_bench(self.bench_file).inventory('main')))
        self.assertEqual(self.files(), [])

    def test_without_a_confirmation_nothing_is_created(self):
        self.assertEqual(self.valid(), [])
        self.assertEqual([path.name for path in self.folder.iterdir()], ['bench.toml'])

    def test_the_files_stay_beside_the_shared_lock(self):
        self.confirm()
        other = self.folder / 'other'
        other.mkdir()
        with mock.patch.dict(os.environ, private_locks(other)):
            self.assertEqual(self.valid(), [])
        self.assertEqual(self.valid(), ['fixture'])


class WiringTest(unittest.TestCase):
    def lines(self, name, text=None):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'bench.toml'
            path.write_text(bench_text(name, text=text), encoding='utf-8')
            bench = read_bench(path)
        return [tuple(line.values()) for line in harness_lines(bench, bench.harnesses[name])]

    def test_the_fixture_ends_are_the_firmware_s(self):
        header = (ROOT / 'fixture' / 'src' / 'board_pins.hpp').read_text(encoding='utf-8')
        pins = {name: int(value) for name, value in re.findall(r'uint8_t (k\w+) = (\d+);', header)}
        names = {
            'esp32s3': dict(pwm='kPwmCap', dir='kDirCap', servo='kServoCap', enc_a='kQuadA', enc_b='kQuadB', reset='kMainEn'),
            'h723': dict(pwm='kH723PwmCap', dir='kH723DirCap', pwm_b='kH723PwmBCap', servo='kH723ServoCap',
                         enc_a='kH723QuadA', enc_b='kH723QuadB', reset='kH723Nrst', led='kH723Led'),
        }
        self.assertEqual(FIXTURE_ENDS, {kind: {role: pins[name] for role, name in roles.items()}
                                        for kind, roles in names.items()})
        for kind, roles in FIXTURE_ROLE_PINS.items():
            self.assertLessEqual(set(roles), set(FIXTURE_ENDS[kind]))

    def test_each_line_names_both_ends(self):
        lines = self.lines('fixture')
        self.assertEqual(len(lines), 5 + 1 + 6 + 2)
        self.assertEqual(lines[0], ('main', 'GPIO39', 'pwm', 'fixture GP6'))
        for line in (('main', 'EN', 'reset', 'fixture GP18'), ('h723', 'PD15', 'pwm_b', 'fixture GP27'),
                     ('h723', 'NRST', 'reset', 'fixture GP22'), ('h723', 'PE3', 'led', 'fixture GP26')):
            self.assertIn(line, lines)

    def test_the_lines_of_an_aux_harness_name_each_aux(self):
        for line in (('h723', 'PB12', 'aux_cs0', 's3-aux GPIO10 CS'), ('h723', 'PD0', 'motor_pwm', 's3-aux GPIO1 PWM')):
            self.assertIn(line, self.lines('b'))
        text = EXAMPLE.read_text(encoding='utf-8')
        for old, new in (('# aux_boot0 = "PD5"', 'aux_boot0 = "PD5"'), ('# aux_nrst = "PE15"', 'aux_nrst = "PE15"')):
            self.assertEqual(text.count(old), 1)
            text = text.replace(old, new)
        lines = self.lines('a', text)
        for line in (('h723', 'PB12', 'aux_cs0', 'f411 PB12 NSS'), ('h723', 'PB9', 'aux_sda', 'f411 PB3 SDA'),
                     ('h723', 'PB9', 'aux_sda', 's3-aux GPIO4 SDA'), ('h723', 'PE15', 'aux_nrst', 's3-aux EN'),
                     ('h723', 'PD5', 'aux_boot0', 'nothing'), ('main', 'GPIO39', 'pwm', 'fixture GP6')):
            self.assertIn(line, lines)
        self.assertNotIn('nothing', [line[3] for line in lines if line[2] != 'aux_boot0'])


if __name__ == '__main__':
    unittest.main()
