"""A run of a main with an aux, and its recovery: the locks, the refusals, and a failure or a kill at each point.

The ST-Link and the F411 behind it are `fake_swd`'s. The fake F411 boots as the real one does: its bootloader starts the
app only when the record names it, and the console says which app that is.
"""
from contextlib import redirect_stderr, redirect_stdout
import functools
import io
import json
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

from runner_fakes import FolderTest, bench_file, case, phases  # first: it puts tools/ on the path
import bench_fw
import hil
from bench import Snapshot, auxes, boards, write_json
from bench.lock import OWNER_ENV, BenchLock, board_lock_path, read_lock, recovery_path
from bench.tests.fake_swd import F411_UID, H723_UID, FakeProgrammer, FakeTarget
from hilrun import pair

SPI, I2C, _ = boards.PAIRS
NODE = 'test_pairs.py::test_aux_boots_its_image'
APP, RECORD = 0x0800C000, 0x08008000


def f411_app(image, build):
    """An app binary as the build leaves it: the GNU note and the descriptor after the vector table."""
    sha = bytes([build]) * 32
    desc = (bench_fw.MAGIC + bytes((bench_fw.FORMAT, bench_fw.STM32F411, 5, 0)) + bytes(4) + b'0.3.2+g1234567'.ljust(32, b'\0')
            + sha[:8] + sha + f'f411_{image}'.encode().ljust(16, b'\0'))
    return bytes(512) + bench_fw.GNU_BUILD_ID + bytes([build]) * 20 + desc + bytes(1000)


class PairTests(FolderTest):
    def setUp(self):
        super().setUp()
        self.bench = bench_file(self.folder)
        self.f411 = FakeTarget('f411', F411_UID)
        self.programmer = FakeProgrammer(FakeTarget('h723', H723_UID), self.f411)
        self.steps = []  # what the run did, in order
        self.interrupt_read = False
        self.at, self.left = None, {}  # where the run is killed, and the records it leaves then
        self.pytest = Mock(side_effect=self.passing)
        self.main_restore = Mock(side_effect=self.restored)
        (self.folder / 'cli.exe').touch()
        main = Mock()
        main.connect.return_value = {'device_id': H723_UID}
        image = Mock(elf_sha='a' * 64, version='v', path=self.folder / 'normal.bin')

        def prepare_flash(run, port, rows):
            self.step('build-main')
            run.images['normal'] = image
            return Mock(used=None), {}

        for patched in (
                patch.object(auxes.swd, 'open_probe', functools.partial(auxes.swd.open_probe, run=self.programmer, sleep=Mock())),
                patch.object(auxes, 'capture', self.console), patch.object(auxes.F411Aux, 'boot_wait_s', 0),
                patch.object(bench_fw, 'f411_build_dir', self.build_dir), patch.object(bench_fw, 'f411_build_steps', return_value=['x']),
                patch.object(bench_fw.runner, 'run_step', lambda *a, **k: self.step('build-aux')),
                patch.object(bench_fw, 'f411_check_app'),
                patch.object(hil, 'collect', return_value=[case(NODE, group='aux', auxes=['f411'], boards=(SPI, I2C))]),
                patch.object(hil, 'connected_port', side_effect=lambda resolve: self.ports.get(resolve.__self__.role)),
                patch('bench.inventory.PortSpec.resolve', lambda spec: 'COM98'),
                patch.object(hil, 'cli_defaults', return_value=(self.folder / 'cli.exe', {})),
                patch.object(hil, 'device_for', return_value=main), patch.object(hil, 'stack_reference'),
                patch.object(hil, 'checked_board', return_value=({}, [], {'elf_sha256': 'a' * 64, 'running_slot': 0})),
                patch.object(hil, 'snapshot_board', return_value=Snapshot(H723_UID, [], [], [])),
                patch.object(hil, 'verify_snapshot'), patch.object(hil.Run, 'prepare_flash', prepare_flash),
                patch.object(hil, 'restore_board', self.main_restore), patch.object(hil, 'invoke', self.pytest)):
            self.enterContext(patched)
        self.ports = {'h723': 'COM97', 'f411': 'COM98'}
        self.programmer.on_call = lambda arguments: self.step('write' if '-w' in arguments else
                                                              'find' if '-l' in arguments else None)

    def record(self, kind):
        return recovery_path(board_lock_path(kind), kind)

    def step(self, name):
        """Note a step of the run. With `at`, keep the records as a kill at this step leaves them."""
        if name:
            self.steps.append(name)
            if name == self.at:
                self.left = {kind: self.record(kind).read_text() for kind in ('h723', 'f411') if self.record(kind).exists()}

    def build_dir(self, base, startup_test='off', image='spi'):
        folder = self.folder / f'built-{image}'
        folder.mkdir(exist_ok=True)
        (folder / bench_fw.F411_APP_BIN).write_bytes(f411_app(image, 0xab))
        (folder / bench_fw.F411_BOOT_BINS[image]).write_bytes(b'bootloader')
        return folder

    def console(self, port, *, seconds, dtr):
        """What the fake F411 says: nothing unless its record names its app."""
        self.step('read')
        if self.interrupt_read and 'restore-main' in self.steps:
            raise KeyboardInterrupt
        app = self.f411.flash.get(APP)
        if app is None or self.f411.flash.get(RECORD) != bench_fw.f411_record(app):
            return 'noise\n'
        image = app[app.index(b'f411_') + 5:].split(b'\0')[0].decode()
        _, build = bench_fw.f411_app_image(self.write_app(app), image)
        link = 'transport=spi node_id=0x00 straps=0x0' if image == 'spi' else 'transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000'
        return (f'aux boot board=blackpill-{image} {link} session=0x{self.f411.resets:04x} version=0.3.2 build_id={build} '
                f'link=started boot_csr=0x14000000 window=0 requested=0 installed=0 sha_us=31000 image_bytes={len(app)} '
                'bootloader=0.3.2\n')

    def write_app(self, app):
        path = self.folder / 'read-back.bin'
        path.write_bytes(app)
        return path

    def passing(self, argv, logfile, **kwargs):
        self.step('case')
        self.child = argv, kwargs['env'], read_lock(board_lock_path('f411'))
        (logfile.parent / 'junit.xml').touch()
        write_json(logfile.parent / 'session.json', {'results': {NODE: phases()}, 'guard_errors': {}})
        write_json(logfile.parent / 'deferred.json', {'deferred': []})
        return 0

    def restored(self, device, flash, slot, normal, snapshot, result, **_):
        self.step('restore-main')
        result.update(image_verified=True, layout_verified=True, disarmed=True, bench_refused=True)

    def hil(self, *argv):
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(out):
            code = hil.main([*argv, '--inventory', str(self.bench)])
        return code, out.getvalue()

    def start(self, target=SPI, at=None):
        """The exit code of a run of the pair, its report and what it printed."""
        self.steps.clear()
        self.at, before = at, set(self.folder.glob('*/report.json'))
        code, out = self.hil('run', target, 'aux')
        path, = set(self.folder.glob('*/report.json')) - before
        return code, hil.read_json(path), out

    def no_records(self):
        return not any(self.record(kind).exists() for kind in ('h723', 'f411'))

    def test_a_run_writes_checks_and_leaves_the_aux_image(self):
        for target, image in ((SPI, 'spi'), (I2C, 'i2c')):
            code, report, out = self.start(target)
            self.assertEqual((code, report['verdict']), (0, 'pass'), out)
            self.assertEqual((report['run']['target'], report['run']['board_kind']), (target, 'h723'))
            aux = report['boards']['aux']
            self.assertEqual({key: aux[key] for key in ('kind', 'name', 'device_id', 'port')},
                             dict(kind='f411', name='f411', device_id=F411_UID, port='COM98'))
            written, = aux['images']
            self.assertEqual((written['mode'], written['via'], written['boot']['transport'], written['boot']['build_id']),
                             (image, 'swd', image, 'abababab'))
            self.assertEqual(report['restore']['aux_verified'], True)
            self.assertTrue(self.no_records())
            self.assertIsNone(read_lock(board_lock_path('f411')))
            self.assertEqual([self.f411.flash[address] for address in (0x08000000, APP)], [b'bootloader', f411_app(image, 0xab)])
            row = hil.draft_log(report, self.folder / report['run']['id'])
            self.assertIn(f"HIL {target} aux", row)
            self.assertIn(f'f411 {image} {"ab" * 8}', row)
            self.assertEqual(hil.read_report(self.folder / report['run']['id'])['verdict'], 'pass')

    def test_the_order_of_a_run(self):
        """The aux is found before a build, and both records are there before the first write."""
        _, _, out = self.start(at='write')
        self.assertEqual(self.steps, ['find', 'build-main', 'build-aux', 'find', 'write', 'read', 'case', 'restore-main', 'read'], out)
        self.assertEqual(set(self.left), {'h723', 'f411'})

    def test_the_cases_reach_both_boards_with_one_token(self):
        self.start()
        argv, env, lock = self.child
        self.assertEqual(argv[argv.index('--pair') + 1], SPI)
        self.assertEqual((env[OWNER_ENV], env['DRIVELINK_F411_BENCH_LOCK']), (lock.token, str(board_lock_path('f411'))))

    def test_a_refusal_changes_nothing_and_leaves_no_record(self):
        def busy():
            self.enterContext(BenchLock(board_lock_path('f411')))

        def powered():
            text = self.bench.read_text(encoding='utf-8')
            self.addCleanup(self.bench.write_text, text, encoding='utf-8')
            self.bench.write_text(text.replace('driver_supply = false', 'driver_supply = true', 1), encoding='utf-8')

        for name, arrange, message in (
                ('recovery', lambda: write_json(self.record('f411'), {}), 'unresolved bench recovery'),
                ('no probe', lambda: self.programmer.targets.pop(), 'no ST-Link reaches'),
                ('another F411', lambda: self.programmer.targets.append(FakeTarget('f411', 'ff' * 12)), 'reaches another'),
                ('powered', powered, 'declares a motor or driver supply'), ('busy', busy, 'held by pid')):
            with self.subTest(name):
                arrange()
                code, report, out = self.start()
                self.assertEqual((code, report['verdict']), (3, 'error'), out)
                self.assertIn(message, out)
                self.assertNotIn('build-main', self.steps)
                self.assertFalse(report['restore']['attempted'])
                self.record('f411').unlink(missing_ok=True)
                self.assertTrue(self.no_records())
                self.assertEqual(self.f411.flash, {})

    def test_without_its_console_the_case_is_not_run(self):
        self.ports['f411'] = None
        code, report, _ = self.start()
        self.assertEqual((code, report['tests'][0]['reasons']), (2, ['f411 console port unavailable']))
        self.assertEqual(self.steps, [])

    def test_a_failed_write_or_a_wrong_image_keeps_the_record_and_restores_the_main(self):
        def write_fails():
            self.programmer.fail = lambda arguments: 'USB lost' if '-w' in arguments else None

        def old_app_stays():
            old = f411_app('spi', 0x11)
            self.f411.flash.update({APP: old, RECORD: bench_fw.f411_record(old)})
            self.enterContext(patch.object(auxes.swd.Probe, 'program'))

        for arrange, message in ((write_fails, 'USB lost'), (old_app_stays, 'build_id 11111111, not abababab')):
            arrange()
            code, report, out = self.start()
            self.assertEqual((code, report['verdict']), (3, 'error'), out)
            self.assertIn(message, out)
            self.assertNotIn('case', self.steps)
            self.assertIn('restore-main', self.steps)
            self.assertEqual((self.record('h723').exists(), self.record('f411').exists()), (False, True))
            self.assertIs(report['restore']['aux_verified'], False)
            self.assertFalse(hil.restored(report['restore']))
            self.assertIn('recover f411', report['restore']['aux_recovery'])
            self.programmer.fail = None
            self.record('f411').unlink()

    def test_the_aux_is_checked_after_a_main_that_was_not_restored(self):
        self.main_restore.side_effect = RuntimeError('offline')
        code, report, _ = self.start()
        self.assertEqual((code, report['restore']['aux_verified']), (3, True))
        self.assertEqual((self.record('h723').exists(), self.record('f411').exists()), (True, False))

    def test_an_interrupted_restore_names_the_recovery_of_the_aux(self):
        def main():
            self.main_restore.side_effect = KeyboardInterrupt

        def aux():
            self.main_restore.side_effect = self.restored
            self.interrupt_read = True

        for arrange, left in ((main, {'h723', 'f411'}), (aux, {'f411'})):
            with self.subTest(arrange.__name__):
                arrange()
                code, report, out = self.start()
                self.assertNotEqual(code, 0)
                self.assertEqual({kind for kind in ('h723', 'f411') if self.record(kind).exists()}, left)
                self.assertIs(report['restore']['aux_verified'], False)
                command = report['restore']['aux_recovery']
                self.assertIn(f'recover f411 --lock-path {board_lock_path("f411")}', command)
                self.assertIn(command, out)
                for kind in left:
                    self.record(kind).unlink()

    def kill(self, at):
        """Leave the bench as a run that was killed at a step does."""
        _, _, out = self.start(at=at)
        self.assertIn(at, self.steps, out)
        for kind, text in self.left.items():
            self.record(kind).write_text(text)
        self.steps.clear()
        return self.left

    def recover(self, *target, main=None):
        """`recover`, with a stand-in for the main's own, which other tests cover."""
        def recover_board(kind, lock_path):
            self.step('recover-main')
            if main:
                raise main
            self.record(kind).unlink()
            return 'restored'

        with patch.object(hil, 'recover_board', side_effect=recover_board):
            return self.hil('recover', *target)

    def test_recover_after_a_kill_at_each_point(self):
        for at, pending, steps in (('build-aux', set(), []), ('write', {'h723', 'f411'}, ['recover-main', 'find', 'write', 'read']),
                                   ('case', {'h723', 'f411'}, ['recover-main', 'find', 'write', 'read'])):
            with self.subTest(at):
                self.assertEqual(set(self.kill(at)), pending)
                if at == 'write':
                    self.f411.flash = {0x08000000: b'boot'}  # cut in the middle of it
                code, out = self.recover()
                self.assertEqual((code, self.steps), (0, steps), out)
                self.assertTrue(self.no_records())
                if steps:
                    self.assertEqual(self.f411.flash[APP], f411_app('spi', 0xab))
                    self.assertIn('f411: Wrote the spi image', out)
                    result, = self.folder.glob('*/recovery-aux-result.json')
                    self.assertEqual(hil.read_json(result)['boot']['build_id'], 'abababab')
                    result.unlink()

    def test_a_kill_before_the_aux_record_leaves_the_aux_alone(self):
        written = pair.AuxSide.flash

        def flash(side):
            self.step('before-aux-record')
            return written(side)

        with patch.object(pair.AuxSide, 'flash', flash):
            self.assertEqual(set(self.kill('before-aux-record')), {'h723'})
        self.assertEqual(self.recover()[0], 0)
        self.assertEqual(self.steps, ['recover-main'])

    def test_a_main_that_fails_to_recover_keeps_both_records(self):
        self.kill('case')
        for target in ((), ('f411',)):  # naming the aux doesn't go around it
            code, out = self.recover(*target, main=RuntimeError('offline'))
            self.assertEqual(code, 3)
            self.assertIn('is not recovered yet and comes first', out)
            self.assertNotIn('write', self.steps)
            self.assertTrue(self.record('h723').exists() and self.record('f411').exists())

    def test_a_main_with_another_lock_is_named_by_its_own_command(self):
        other = self.folder / 'other'
        other.mkdir()
        self.main_restore.side_effect = RuntimeError('offline')
        self.hil('run', SPI, 'aux', '--lock-path', str(other / 'my.lock'))
        record = recovery_path(other / 'my.lock', 'h723')
        self.assertTrue(record.exists())
        write_json(self.record('f411'), dict(main=dict(kind='h723', lock=str(other / 'my.lock'))))
        code, out = self.recover()
        self.assertEqual(code, 3)
        self.assertIn(f"Run {hil.read_json(record)['command']}", out)
        self.assertIn(str(other / 'my.lock'), out)

    def test_the_recovery_holds_the_main_and_waits_for_a_killed_runs_case(self):
        self.kill('case')
        self.record('h723').unlink()
        with BenchLock(board_lock_path('h723')):
            code, out = self.recover('f411')
        self.assertEqual((code, self.steps), (3, []), out)
        self.assertIn('held by pid', out)
        with patch.object(pair, 'wait_for_child', side_effect=RuntimeError('process 1 of the killed run')) as wait:
            code, out = self.recover('f411')
        self.assertEqual((code, self.steps), (3, []), out)
        wait.assert_called_once_with(Path(json.loads(self.left['f411'])['run']))
        self.assertTrue(self.record('f411').exists())

    def test_a_recovery_that_ends_with_another_image_keeps_the_record(self):
        self.kill('case')
        self.record('h723').unlink()
        old = f411_app('spi', 0x11)
        self.f411.flash.update({APP: old, RECORD: bench_fw.f411_record(old)})
        with patch.object(auxes.swd.Probe, 'program'):
            code, out = self.recover('f411')
        self.assertEqual((code, self.record('f411').exists()), (3, True), out)
        self.assertIn('build_id 11111111, not abababab', out)

    def test_either_board_alone_can_be_pending(self):
        self.kill('case')
        self.record('f411').unlink()
        self.assertEqual(self.recover()[0], 0)
        self.assertEqual(self.steps, ['recover-main'])
        self.kill('case')
        self.record('h723').unlink()
        self.assertEqual(self.recover('f411')[0], 0)
        self.assertEqual(self.steps, ['find', 'write', 'read'])
        code, out = self.recover('f411')
        self.assertEqual((code, out), (0, 'f411: no recovery is pending\n'))

    def test_recover_refuses_other_files_and_another_board(self):
        record = json.loads(self.kill('case')['f411'])
        self.record('h723').unlink()
        app = Path(record['run']) / record['folder'] / bench_fw.F411_APP_BIN
        built = app.read_bytes()

        def refused(message):
            self.steps.clear()
            code, out = self.recover('f411')
            self.assertEqual((code, self.record('f411').exists()), (3, True), out)
            self.assertIn(message, out)
            self.assertNotIn('write', self.steps)

        app.write_bytes(built + b'x')
        refused('differs from the file of the run')
        app.write_bytes(built)
        self.programmer.targets[1] = FakeTarget('f411', 'ff' * 12)
        refused('reaches another')
        self.programmer.targets[1] = self.f411
        self.bench.write_text(self.bench.read_text(encoding='utf-8').replace(F411_UID.upper(), 'ee' * 12), encoding='utf-8')
        refused('no longer has the f411')

    def test_a_write_that_fails_in_the_recovery_keeps_the_record(self):
        self.kill('case')
        self.record('h723').unlink()
        self.programmer.fail_at = lambda command, values: 'USB lost' if command == '-w' and values[1] == '0x0800C000' else None
        self.assertEqual(self.recover('f411')[0], 3)
        self.assertTrue(self.record('f411').exists())
        self.programmer.fail_at = None
        self.assertEqual(self.recover('f411')[0], 0)
        self.assertTrue(self.no_records())

    def test_the_commands_of_one_board_refuse_a_pair(self):
        for command in ('recover', 'status', 'lock'):
            code, out = self.hil(command, SPI)
            self.assertEqual(code, 3)
            self.assertIn('takes one board', out)


if __name__ == '__main__':
    unittest.main()
