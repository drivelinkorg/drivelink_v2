"""Hardware-free checks of the H723 OTA writer and its DFU fallback (multi_controller/D-146)."""
import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TOOLS.parent / 'host' / 'test'))
import bench_fw
import h723_ota
from bench.inventory import PortUnavailable

OLD = 'aa' * 32
NEW = 'bb' * 32
UID = '1f0041000851333037363634'


def ota_status(**changes):
    return {'state': 0, 'running_slot': 0, 'boot_slot': 0, 'pending_confirm': 0, 'capacity': 917504,
            'elf_sha256': OLD, **changes}


class FakeDevice:
    """Scripted CLI: `answers` maps a command to a value, a list of values or an exception."""

    def __init__(self, **answers):
        self.answers = {'status': {'arm_state': 0}, 'ota-status': ota_status(), 'ota-abort': {'aborted': True},
                        'ota-upload': {'rebooted': True, 'confirmed': True}, 'reboot': {'accepted': True},
                        'connect': {'device_id': UID, 'firmware_version': '0.3', 'mcu_kind': 3, 'board_id': 4},
                        **answers}
        self.commands = []

    def answer(self, name):
        value = self.answers[name]
        if isinstance(value, list):
            value = value.pop(0) if len(value) > 1 else value[0]
        if isinstance(value, BaseException):
            raise value
        return value

    def __call__(self, *command, timeout=None):
        self.commands.append(command)
        return self.answer(command[0])

    def connect(self, timeout=20):
        self.commands.append(('connect',))
        return self.answer('connect')


class ReadyTest(unittest.TestCase):
    def test_refusals_and_unavailability(self):
        cases = [
            (dict(status={'arm_state': 2}), h723_ota.OtaUnavailable, 'latched'),
            (dict(status={'arm_state': 1}), h723_ota.OtaRefused, 'disarmed'),
            (dict(**{'ota-status': ota_status(capacity=0)}), h723_ota.OtaUnavailable, 'NOR'),
            (dict(**{'ota-status': ota_status(capacity=100)}), h723_ota.OtaRefused, 'at most 100'),
            (dict(**{'ota-status': ota_status(pending_confirm=1)}), h723_ota.OtaRefused, 'unconfirmed'),
            (dict(**{'ota-status': ota_status(boot_slot=1)}), h723_ota.OtaRefused, 'unconfirmed'),
        ]
        for answers, error, message in cases:
            with self.subTest(message), self.assertRaisesRegex(error, message):
                h723_ota.ota_ready(FakeDevice(**answers), 1000)

    def test_a_latched_fault_does_not_send_a_pending_install_to_dfu(self):
        cases = [
            (ota_status(pending_confirm=1), 'unconfirmed or committed'),
            (ota_status(boot_slot=1), 'unconfirmed or committed'),
            (ota_status(state=2), 'latched fault and an upload'),
        ]
        for ota, message in cases:
            device = FakeDevice(status={'arm_state': 2}, **{'ota-status': ota})
            with self.subTest(message), self.assertRaisesRegex(h723_ota.OtaRefused, message):
                h723_ota.ota_ready(device, 1000)
            self.assertNotIn(('ota-abort',), device.commands)

    def test_a_leftover_upload_is_aborted(self):
        device = FakeDevice(**{'ota-status': [ota_status(state=1), ota_status()]})
        log = io.StringIO()
        self.assertEqual(h723_ota.ota_ready(device, 1000, log)['state'], 0)
        self.assertIn(('ota-abort',), device.commands)
        self.assertIn('aborting', log.getvalue())

    def test_an_abort_that_fails_or_does_not_clear_refuses(self):
        device = FakeDevice(**{'ota-status': ota_status(state=3), 'ota-abort': AssertionError('committed')})
        with self.assertRaisesRegex(h723_ota.OtaRefused, 'could not be aborted'):
            h723_ota.ota_ready(device, 1000)
        device = FakeDevice(**{'ota-status': ota_status(state=3)})
        with self.assertRaisesRegex(h723_ota.OtaRefused, 'stayed busy'):
            h723_ota.ota_ready(device, 1000)


class UpdateTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.image = Path(folder.name) / 'app.bin'
        self.image.write_bytes(b'x' * 1000)

    def test_uploads_and_returns_the_flipped_slot(self):
        device = FakeDevice(**{'ota-status': [ota_status(), ota_status(running_slot=1, boot_slot=1,
                                                                         elf_sha256=NEW.upper())]})
        checked = []
        self.assertEqual(h723_ota.ota_update(device, self.image, NEW, check=checked.append), 1)
        upload = next(command for command in device.commands if command[0] == 'ota-upload')
        self.assertEqual(upload, ('ota-upload', str(self.image)))
        self.assertEqual(len(checked), 1)

    def test_the_running_image_is_not_uploaded_again(self):
        with self.assertRaisesRegex(h723_ota.OtaAlreadyRunning, 'already runs') as caught:
            h723_ota.ota_update(FakeDevice(**{'ota-status': ota_status(running_slot=1, boot_slot=1)}),
                                self.image, OLD)
        self.assertEqual(caught.exception.slot, 1)

    def test_a_board_that_cannot_be_verified_after_the_upload_fails(self):
        cases = {
            'no reconnect': dict(connect=AssertionError('gone')),
            'status unreadable': {'ota-status': [ota_status(), AssertionError('no answer')]},
        }
        for name, answers in cases.items():
            device = FakeDevice(**answers)
            with self.subTest(name), self.assertRaisesRegex(h723_ota.OtaFailed, 'could not be verified') as caught:
                h723_ota.ota_update(device, self.image, NEW)
            # An app on a loader older than its boot ABI holds without USB; the error says so.
            self.assertIn('15 blinks', str(caught.exception))
            self.assertIn('bench_fw.py h723 --erase', str(caught.exception))
        with self.assertRaisesRegex(h723_ota.OtaFailed, 'could not be verified'):
            h723_ota.ota_update(FakeDevice(**{'ota-status': [ota_status(), ota_status()]}), self.image, NEW,
                                check=mock.Mock(side_effect=RuntimeError('expected physical board')))

    def test_a_failed_upload_reports_the_ota_state_and_tries_nothing_else(self):
        device = FakeDevice(**{'ota-upload': AssertionError('timed out'),
                               'ota-status': [ota_status(), ota_status(state=1)]})
        with self.assertRaisesRegex(h723_ota.OtaFailed, 'timed out.*state=1'):
            h723_ota.ota_update(device, self.image, NEW)
        self.assertEqual([c[0] for c in device.commands].count('ota-upload'), 1)

    def test_an_unexpected_result_fails(self):
        results = {
            'old image': ota_status(running_slot=1, boot_slot=1),
            'pending': ota_status(running_slot=1, boot_slot=1, elf_sha256=NEW, pending_confirm=1),
            'same slot': ota_status(elf_sha256=NEW),
        }
        for name, after in results.items():
            with self.subTest(name), self.assertRaises(h723_ota.OtaFailed):
                h723_ota.ota_update(FakeDevice(**{'ota-status': [ota_status(), after]}), self.image, NEW)


class FlashTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.app = self.root / 'normal.bin'
        self.app.write_bytes(b'app bytes')
        self.image = bench_fw.AppImage(self.app, NEW, '0.3', 'drivelink_h723_app')
        self.lock = mock.Mock(info='token', path=self.root / 'bench-h723.lock')
        locks = mock.Mock()
        locks.require_board_access.return_value = 'token'
        patch = mock.patch.object(bench_fw, 'bench_lock_module', return_value=locks)
        patch.start()
        self.addCleanup(patch.stop)
        self.board = mock.Mock(device_id=UID)
        self.dfu = mock.Mock(allow_existing_dfu=False)

    def flash(self, device):
        return h723_ota.H723OtaFlash(self.dfu, self.board, device, self.root / 'flash.log', self.lock,
                                     {'flash': {'app': {'size_bytes': 917504}}},
                                     {'normal.bin': hashlib.sha256(b'app bytes').hexdigest(),
                                      'bench.bin': hashlib.sha256(b'bench bytes').hexdigest()})

    def test_ota_install_returns_the_new_slot(self):
        device = FakeDevice(**{'ota-status': [ota_status(), ota_status(), ota_status(
            running_slot=1, boot_slot=1, elf_sha256=NEW)]})
        flash = self.flash(device)
        self.assertEqual(flash.write(0, self.image), 1)
        self.assertEqual(flash.used, 'ota')
        self.dfu.write.assert_not_called()
        upload = next(command for command in device.commands if command[0] == 'ota-upload')
        self.assertEqual(Path(upload[1]).read_bytes(), b'app bytes')
        # Not in the boot that confirmed it: one reboot, and the image and slot read again.
        self.assertEqual([c[0] for c in device.commands][-6:],
                         ['ota-upload', 'connect', 'ota-status', 'reboot', 'connect', 'ota-status'])

    def test_each_image_has_its_own_digest(self):
        for name, data, written in (('bench.bin', b'bench bytes', True), ('bench.bin', b'app bytes', False),
                                    ('normal.bin', b'bench bytes', False), ('other.bin', b'app bytes', False)):
            path = self.root / name
            path.write_bytes(data)
            device = FakeDevice(**{'ota-status': [ota_status(), ota_status(), ota_status(
                running_slot=1, boot_slot=1, elf_sha256=NEW)]})
            image = bench_fw.AppImage(path, NEW, '0.3', 'drivelink_h723_app')
            with self.subTest(name=name, data=data):
                if written:
                    self.assertEqual(self.flash(device).write(0, image), 1)
                else:
                    with self.assertRaisesRegex(bench_fw.FlashNotStarted, f'{name} differs'):
                        self.flash(device).write(0, image)
                    self.assertEqual(device.commands, [])

    def test_a_board_that_does_not_come_back_from_the_last_reboot_fails(self):
        installed = ota_status(running_slot=1, boot_slot=1, elf_sha256=NEW)
        found = FakeDevice().answers['connect']
        statuses = [ota_status(), ota_status(), installed]
        cases = {
            'refused': ({'reboot': AssertionError('refused')}, 'the reboot after it failed'),
            'gone': ({'connect': [found, found, AssertionError('no answer')]}, 'could not be verified'),
            'another board': ({'connect': [found, found, {**found, 'device_id': 'ff' * 12}]}, 'could not be verified'),
            'rolled back': ({'ota-status': [*statuses, ota_status()]}, 'does not run the uploaded image'),
            'other slot': ({'ota-status': [*statuses, ota_status(elf_sha256=NEW)]}, 'confirmed in slot 1'),
        }
        for name, (answers, message) in cases.items():
            with self.subTest(name), self.assertRaisesRegex(h723_ota.OtaFailed, message) as caught:
                self.flash(FakeDevice(**{'ota-status': list(statuses), **answers})).write(0, self.image)
            self.assertNotIn('15 blinks', str(caught.exception))  # the image has already run
        self.dfu.write.assert_not_called()

    def test_dfu_runs_when_ota_is_unavailable_or_the_port_is_gone(self):
        flash = self.flash(FakeDevice(**{'ota-status': ota_status(capacity=0)}))
        self.assertEqual(flash.write(0, self.image), 0)
        self.assertEqual(flash.used, 'dfu')
        self.dfu.write.assert_called_once_with(0, self.image)
        self.dfu.reset_mock()
        self.board.protocol.resolve.side_effect = PortUnavailable('gone')
        flash = self.flash(FakeDevice())
        self.assertEqual(flash.write(1, self.image), 1)
        self.dfu.write.assert_called_once_with(1, self.image)
        self.assertIn('using DFU', (self.root / 'flash.log').read_text(encoding='utf-8'))

    def test_refusals_never_write(self):
        cases = [
            (FakeDevice(status={'arm_state': 1}), 0, 'disarmed'),
            (FakeDevice(), 1, 'another slot'),
            (FakeDevice(connect={'device_id': 'ff' * 12, 'firmware_version': '0.3', 'mcu_kind': 3, 'board_id': 4}),
             0, 'expected physical'),
        ]
        for device, slot, message in cases:
            with self.subTest(message), self.assertRaisesRegex((bench_fw.FlashNotStarted, RuntimeError), message):
                self.flash(device).write(slot, self.image)
            self.assertNotIn('ota-upload', [c[0] for c in device.commands])
        self.dfu.write.assert_not_called()
        self.app.write_bytes(b'changed')
        with self.assertRaisesRegex(bench_fw.FlashNotStarted, 'differs'):
            self.flash(FakeDevice()).write(0, self.image)
        with self.assertRaisesRegex(bench_fw.FlashNotStarted, 'logical slot'):
            self.flash(FakeDevice()).write(2, self.image)

    def test_failures_before_the_upload_are_flash_not_started(self):
        cases = [
            (FakeDevice(**{'ota-status': AssertionError('no answer')}), 'preflight failed'),
            (FakeDevice(status=AssertionError('refused')), 'preflight failed'),
            (FakeDevice(connect={'device_id': UID, 'firmware_version': '0.3', 'mcu_kind': 2, 'board_id': 4}),
             'preflight failed'),
        ]
        for device, message in cases:
            with self.subTest(message), self.assertRaisesRegex(bench_fw.FlashNotStarted, message):
                self.flash(device).write(0, self.image)
            self.assertNotIn('ota-upload', [c[0] for c in device.commands])
        self.dfu.write.assert_not_called()

    def test_a_failed_upload_is_not_retried_over_dfu(self):
        device = FakeDevice(**{'ota-upload': AssertionError('timed out')})
        flash = self.flash(device)
        with self.assertRaises(h723_ota.OtaFailed):
            flash.write(0, self.image)
        self.dfu.write.assert_not_called()
        self.assertIsNone(flash.used)

    def test_allow_existing_dfu_reaches_the_dfu_writer(self):
        flash = self.flash(FakeDevice())
        flash.allow_existing_dfu = True
        self.assertTrue(self.dfu.allow_existing_dfu)
        self.assertTrue(flash.allow_existing_dfu)


if __name__ == '__main__':
    unittest.main()
