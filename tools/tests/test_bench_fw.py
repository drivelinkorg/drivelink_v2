"""Hardware-free checks of bench flashing isolation and fail-closed guards."""
import contextlib
import functools
import hashlib
import json
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench_fw
from bin2uf2 import bin_to_uf2
import s3_images
from validation import config, plans, runner, toolchains


def image_of(argv):
    """The image a fake build was asked for, from its SDKCONFIG_DEFAULTS."""
    defaults = next(a for a in argv if a.startswith('SDKCONFIG_DEFAULTS=')).split('=', 1)[1].split(';')
    return next((image for image, fragment in s3_images.IMAGES.items() if fragment in defaults), 'generic')


def temp_root(case):
    """A folder for one test, by its long name: a Windows temp folder can have a short one."""
    folder = tempfile.TemporaryDirectory()
    case.addCleanup(folder.cleanup)
    return Path(folder.name).resolve()


def setUpModule():
    """Name Qt's CMake and Ninja without needing them: nothing here runs a build."""
    for name in ('qt_cmake', 'qt_ninja'):
        patch = mock.patch.object(bench_fw.workspace, name, return_value=Path(f'C:/Qt/Tools/{name}.exe'))
        patch.start()
        unittest.addModuleCleanup(patch.stop)


class BenchTest(unittest.TestCase):
    def setUp(self):
        self.root = temp_root(self)
        self.firmware = self.root / 'firmware'
        self.firmware.mkdir()
        self.normal_config = self.firmware / 'sdkconfig'
        self.normal_config.write_text('# CONFIG_CORE_BENCH_CRASH is not set\n')
        self.calls = []
        self.enabled = False
        self.debug = False
        self.built_as = None  # an image whose settings the fake build writes instead of the requested one
        for name, value in [('FIRMWARE', self.firmware), ('OUT', self.root / 'logs')]:
            patch = mock.patch.object(bench_fw, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.lock_path = self.root / 'hil' / 'bench.lock'
        environ = mock.patch.dict('os.environ', {'DRIVELINK_BENCH_LOCK': str(self.lock_path)})
        environ.start()
        self.addCleanup(environ.stop)
        self.lock = bench_fw.bench_lock_module()
        # --port auto as an inventory whose board is on COM3 resolves it
        patch = mock.patch.object(bench_fw.bench_port, 'resolve',
                                  side_effect=lambda value, **_: 'COM3' if value == 'auto' else value)
        patch.start()
        self.addCleanup(patch.stop)

    def run_step(self, name, step, log, verbose):
        self.calls.append(step)
        if step.title == 'build':
            build = step.argv[step.argv.index('-B') + 1]
            header = self.firmware / build / 'config' / 'sdkconfig.h'
            header.parent.mkdir(parents=True, exist_ok=True)
            content = '#define CONFIG_CORE_BENCH_CRASH 1\n' if self.enabled else '/* #undef CONFIG_CORE_BENCH_CRASH */\n'
            content += ''.join(f'#define CONFIG_{x} 1\n' for x in (
                'PARTITION_TABLE_CUSTOM', 'BOOTLOADER_APP_ROLLBACK_ENABLE', 'USJ_ENABLE_USB_SERIAL_JTAG'))
            content += '#define CONFIG_PARTITION_TABLE_CUSTOM_FILENAME "partitions.csv"\n'
            content += ('#define CONFIG_HEAP_POISONING_COMPREHENSIVE 1\n' if self.debug
                        else '#define CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK 1\n')
            image = self.built_as or image_of(step.argv)
            content += ''.join(f'#define CONFIG_{x} 1\n' for x, on in
                               s3_images.expected(image, debug=self.debug).items() if on)
            content += f'#define CONFIG_DRIVELINK_IMAGE_NAME "{s3_images.NAMES[image]}"\n'
            header.write_text(content)

    def run_main(self, *args):
        with mock.patch.object(toolchains, 'idf_env', return_value={'IDF_PATH': 'idf'}), \
                mock.patch.object(runner, 'run_step', side_effect=self.run_step), \
                contextlib.redirect_stdout(io.StringIO()):
            return bench_fw.main(args)

    def test_bench_uses_only_isolated_config_and_build(self):
        self.enabled = True
        before = self.normal_config.read_bytes()
        self.assertEqual(self.run_main('bench'), 0)
        self.assertEqual([s.title for s in self.calls], ['build', 'flash'])
        for step in self.calls:
            self.assertEqual(step.cwd, self.firmware)
            self.assertIn('SDKCONFIG=build_bench_r8-xip/sdkconfig', step.argv)
            self.assertIn('SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.r8-xip;sdkconfig.bench', step.argv)
        self.assertEqual(self.normal_config.read_bytes(), before)
        self.assertIn('COM3', self.calls[-1].argv)

    def test_every_mode_and_image_builds_in_its_own_directory_with_its_fragments(self):
        folders = {
            ('normal', 'generic'): ('build', 'sdkconfig', 'sdkconfig.defaults'),
            ('normal', 'r8-xip'): ('build_r8-xip', 'build_r8-xip/sdkconfig', 'sdkconfig.defaults;sdkconfig.r8-xip'),
            ('normal', 'r2-xip'): ('build_r2-xip', 'build_r2-xip/sdkconfig', 'sdkconfig.defaults;sdkconfig.r2-xip'),
            ('bench', 'generic'): ('build_bench', 'build_bench/sdkconfig', 'sdkconfig.defaults;sdkconfig.bench'),
            ('bench', 'r2-xip'): ('build_bench_r2-xip', 'build_bench_r2-xip/sdkconfig',
                                  'sdkconfig.defaults;sdkconfig.r2-xip;sdkconfig.bench'),
            ('debug', 'generic'): ('build_debug', 'build_debug/sdkconfig', 'sdkconfig.defaults;sdkconfig.debug'),
            ('debug', 'r8-xip'): ('build_debug_r8-xip', 'build_debug_r8-xip/sdkconfig',
                                  'sdkconfig.defaults;sdkconfig.r8-xip;sdkconfig.debug'),
            ('ota-image', 'generic'): ('build_ota', 'build_ota/sdkconfig', 'sdkconfig.defaults'),
            ('ota-image', 'r2-xip'): ('build_ota_r2-xip', 'build_ota_r2-xip/sdkconfig',
                                      'sdkconfig.defaults;sdkconfig.r2-xip'),
        }
        for (mode, image), (folder, sdkconfig, defaults) in folders.items():
            with self.subTest(mode=mode, image=image):
                self.assertEqual(bench_fw.build_dir(mode, image), folder)
                options = bench_fw.idf_options(mode, image)
                self.assertEqual(options[:6], ['-B', folder, '-D', f'SDKCONFIG={sdkconfig}',
                                               '-D', f'SDKCONFIG_DEFAULTS={defaults}'])
        every = {bench_fw.build_dir(mode, image) for mode in bench_fw.S3_MODES for image in s3_images.IMAGES}
        self.assertEqual(len(every), len(bench_fw.S3_MODES) * len(s3_images.IMAGES))
        self.assertEqual(bench_fw.partition_table('generic'), self.firmware / 'build/partition_table/partition-table.bin')
        self.assertEqual(bench_fw.partition_table(), self.firmware / 'build_r8-xip/partition_table/partition-table.bin')

    def test_each_image_flashes_only_with_its_own_settings(self):
        for image in s3_images.IMAGES:
            for built in s3_images.IMAGES:
                with self.subTest(image=image, built=built):
                    self.calls.clear()
                    self.built_as = built
                    self.assertEqual(self.run_main('normal', '--image', image), 0 if built == image else 1)
                    self.assertEqual([s.title for s in self.calls], ['build', 'flash'] if built == image else ['build'])
                    if built == image:
                        self.assertIn(f'SDKCONFIG_DEFAULTS={s3_images.defaults(image)}', self.calls[-1].argv)

    def test_the_default_image_is_r8_xip_and_xip_mode_is_gone(self):
        self.assertEqual(bench_fw.DEFAULT_IMAGE, 'r8-xip')
        self.assertEqual(self.run_main('normal'), 0)
        self.assertIn('SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.r8-xip', self.calls[0].argv)
        self.assertTrue((self.root / 'logs' / 'normal-r8-xip.log').is_file())
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.run_main('xip')
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.run_main('normal', '--image', 'r16-xip')
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.run_main('hil-app', '--image', 'generic')

    def test_auto_port_without_an_inventory_stops_before_building(self):
        error = bench_fw.bench_port.PortError('--port auto needs bench.local.toml; ... or pass the port itself')
        with mock.patch.object(bench_fw.bench_port, 'resolve', side_effect=error), \
                mock.patch.object(toolchains, 'idf_env') as idf_env, contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(bench_fw.main(['normal']), 2)
        idf_env.assert_not_called()
        self.assertIn('FAIL normal: --port auto needs bench.local.toml', out.getvalue())
        self.assertEqual(self.calls, [])

    def test_an_explicit_port_is_used_as_given(self):
        self.assertEqual(self.run_main('normal', '--port', '/dev/ttyACM0'), 0)
        self.assertIn('/dev/ttyACM0', self.calls[-1].argv)

    def test_manual_flash_holds_the_bench_lock_and_respects_owners(self):
        seen = []
        original = self.run_step

        def record(name, step, log, verbose):
            if step.title == 'flash':
                seen.append(self.lock.read_lock(self.lock_path))
            return original(name, step, log, verbose)

        self.run_step = record
        self.assertEqual(self.run_main('normal'), 0)
        self.assertEqual(seen[0].command, 'bench_fw.py normal --image r8-xip')
        self.assertFalse(self.lock_path.exists())
        self.calls.clear()
        with self.lock.BenchLock(self.lock_path, command='hil.py run', pid_alive=lambda _pid: True):
            with mock.patch.object(self.lock, '_pid_alive', return_value=True), \
                    mock.patch.object(self.lock.os, 'getpid', return_value=-5):
                self.assertEqual(self.run_main('normal'), 1)
        self.assertEqual(self.calls, [])

    def test_pending_recovery_blocks_bench_but_not_the_normal_restore(self):
        self.lock_path.parent.mkdir(parents=True)
        record = self.lock.recovery_path(self.lock_path)
        record.write_text('{}', encoding='utf-8')
        self.enabled = True
        self.assertEqual(self.run_main('bench'), 1)
        self.assertEqual(self.calls, [])
        self.enabled = False
        self.assertEqual(self.run_main('normal'), 0)
        self.assertEqual([s.title for s in self.calls], ['build', 'flash'])
        self.assertTrue(record.exists())

    def test_a_pending_recovery_restores_only_the_runner_s_image_or_generic(self):
        self.lock_path.parent.mkdir(parents=True)
        self.lock.recovery_path(self.lock_path).write_text('{}', encoding='utf-8')
        for image, allowed in (('r8-xip', True), ('generic', True), ('r2-xip', False)):
            with self.subTest(image=image):
                self.calls.clear()
                self.assertEqual(self.run_main('normal', '--image', image), 0 if allowed else 1)
                self.assertEqual([s.title for s in self.calls], ['build', 'flash'] if allowed else [])

    def test_a_stale_settings_failure_names_the_build_s_own_sdkconfig(self):
        self.enabled = True
        self.built_as = 'generic'
        for image, sdkconfig in (('r8-xip', 'build_bench_r8-xip/sdkconfig'), ('generic', None)):
            with self.subTest(image=image):
                out = io.StringIO()
                with mock.patch.object(toolchains, 'idf_env', return_value={'IDF_PATH': 'idf'}), \
                        mock.patch.object(runner, 'run_step', side_effect=self.run_step), \
                        contextlib.redirect_stdout(out):
                    code = bench_fw.main(['bench', '--image', image])
                if sdkconfig:
                    self.assertEqual(code, 1)
                    self.assertIn(f'delete {self.firmware / sdkconfig}', out.getvalue())
                else:
                    self.assertEqual(code, 0)
        self.enabled = False
        self.built_as = 'r8-xip'
        self.assertEqual(self.run_main('normal', '--image', 'generic'), 1)
        with self.assertRaises(config.Failed) as caught:
            bench_fw.check_config('normal', 'generic')
        self.assertIn(f'delete {self.firmware / "sdkconfig"} ', str(caught.exception))

    def test_normal_reconfigures_before_check_and_flash(self):
        for image, sdkconfig in (('generic', 'SDKCONFIG=sdkconfig'), ('r8-xip', 'SDKCONFIG=build_r8-xip/sdkconfig')):
            with self.subTest(image=image):
                self.calls.clear()
                self.assertEqual(self.run_main('normal', '--port', 'COM9', '--image', image), 0)
                self.assertEqual([s.title for s in self.calls], ['build', 'flash'])
                self.assertEqual(self.calls[0].argv[-2:], ['reconfigure', 'build'])
                self.assertIn(sdkconfig, self.calls[0].argv)
                self.assertIn('COM9', self.calls[-1].argv)

    def test_normal_never_flashes_bench_enabled_firmware(self):
        self.enabled = True
        self.assertEqual(self.run_main('normal'), 1)
        self.assertEqual([s.title for s in self.calls], ['build'])

    def test_bench_never_flashes_without_bench_enabled(self):
        self.assertEqual(self.run_main('bench'), 1)
        self.assertEqual([s.title for s in self.calls], ['build'])

    def test_missing_header_fails_before_flash(self):
        self.run_step = lambda *args, **kwargs: None
        self.assertEqual(self.run_main('normal'), 1)

    def test_a_build_with_another_image_s_settings_never_flashes(self):
        # A stale sdkconfig in the image's directory, e.g. generic settings in build_bench_r8-xip.
        for mode in ('bench', 'debug'):
            with self.subTest(mode=mode):
                self.calls.clear()
                self.enabled, self.debug = mode == 'bench', mode == 'debug'
                self.built_as = 'generic'
                self.assertEqual(self.run_main(mode), 1)
                self.assertEqual([s.title for s in self.calls], ['build'])
                self.built_as = None
                self.calls.clear()
                self.assertEqual(self.run_main(mode), 0)

    def test_debug_is_isolated_and_other_modes_reject_it(self):
        self.debug = True
        before = self.normal_config.read_bytes()
        self.assertEqual(self.run_main('debug', '--image', 'generic'), 0)
        self.assertEqual([s.title for s in self.calls], ['build', 'flash'])
        for step in self.calls:
            self.assertIn('SDKCONFIG=build_debug/sdkconfig', step.argv)
            self.assertIn('SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.debug', step.argv)
        self.assertEqual(self.normal_config.read_bytes(), before)
        self.calls.clear()
        self.assertEqual(self.run_main('normal'), 1)
        self.assertEqual([s.title for s in self.calls], ['build'])

    def test_debug_refuses_missing_debug_or_bench_enabled(self):
        self.assertEqual(self.run_main('debug'), 1)
        self.debug = self.enabled = True
        self.assertEqual(self.run_main('debug'), 1)
        self.assertNotIn('flash', [s.title for s in self.calls])

    def test_build_failure_does_not_flash(self):
        def fail(name, step, log, verbose):
            self.calls.append(step)
            raise config.Failed('build failed')
        self.run_step = fail
        self.assertEqual(self.run_main('normal'), 1)
        self.assertEqual([s.title for s in self.calls], ['build'])

    def test_ota_candidate_is_isolated_and_never_flashes(self):
        before = self.normal_config.read_bytes()
        for image, folder in (('r8-xip', 'build_ota_r8-xip'), ('generic', 'build_ota')):
            with self.subTest(image=image):
                self.calls.clear()
                self.assertEqual(self.run_main('ota-image', '--image', image), 0)
                self.assertEqual([s.title for s in self.calls], ['build'])
                self.assertIn('PROJECT_VER=f9-candidate', self.calls[0].argv)
                self.assertIn(f'SDKCONFIG={folder}/sdkconfig', self.calls[0].argv)
        self.assertEqual(self.normal_config.read_bytes(), before)

    def test_rollback_guard_fails_before_flash(self):
        original = self.run_step
        def missing_rollback(*args, **kwargs):
            original(*args, **kwargs)
            header = self.firmware / bench_fw.build_dir('normal') / 'config' / 'sdkconfig.h'
            header.write_text(header.read_text().replace('#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1', ''))
        self.run_step = missing_rollback
        self.assertEqual(self.run_main('normal'), 1)
        self.assertEqual([s.title for s in self.calls], ['build'])

    def test_build_app_builds_the_default_image_for_the_hil_runner(self):
        def fake_run(name, step, log, verbose):
            self.run_step(name, step, log, verbose)
        with mock.patch.object(toolchains, 'idf_env', return_value={'IDF_PATH': 'idf'}), \
                mock.patch.object(runner, 'run_step', side_effect=fake_run), \
                mock.patch.object(bench_fw, 'app_image', side_effect=lambda path: bench_fw.AppImage(
                    path, 'a' * 64, 'v', 'drivelink_v2')):
            self.root.joinpath('logs').mkdir()
            built = bench_fw.build_app('normal', self.root / 'logs' / 'build.log')
            self.assertEqual(built.path, self.firmware / 'build_r8-xip' / 'drivelink_v2.bin')
            self.enabled = True
            built = bench_fw.build_app('bench', self.root / 'logs' / 'build.log', image='r2-xip')
            self.assertEqual(built.path, self.firmware / 'build_bench_r2-xip' / 'drivelink_v2.bin')
            self.enabled = False
            self.built_as = 'generic'
            with self.assertRaises(config.Failed):
                bench_fw.build_app('normal', self.root / 'logs' / 'build.log')

    def test_dry_runs_and_help_never_export_idf_or_run_commands(self):
        out = io.StringIO()
        with mock.patch.object(toolchains, 'idf_env') as export, \
                mock.patch.object(runner, 'run_step') as run, \
                contextlib.redirect_stdout(out):
            for mode in ('bench', 'normal', 'debug', 'ota-image'):
                for image in s3_images.IMAGES:
                    self.assertEqual(bench_fw.main([mode, '--image', image, '--dry-run']), 0)
                    self.assertIn(f'image {image},', out.getvalue().splitlines()[-1 if mode == 'ota-image' else -2])
                    self.assertIn(f'SDKCONFIG_DEFAULTS={s3_images.defaults(image)}', out.getvalue())
            with self.assertRaises(SystemExit) as caught:
                bench_fw.main(['--help'])
            self.assertEqual(caught.exception.code, 0)
        export.assert_not_called()
        run.assert_not_called()
        self.assertFalse(bench_fw.OUT.exists())


class H723BenchTest(unittest.TestCase):
    def setUp(self):
        self.root = temp_root(self)
        self.h723 = self.root / 'h723'
        self.h723.mkdir()
        (self.h723 / 'memory_map.json').write_text(
            '{"flash_sector_bytes":131072,'
            '"flash":{"loader":{"origin":"0x08000000","size_bytes":131072},'
            '"app":{"origin":"0x08020000","size_bytes":917504}},'
            '"loader_descriptor":{"offset":1024,"boot_abi":1}}\n',
            encoding='utf-8',
        )
        self.prog = self.root / 'STM32_Programmer_CLI.exe'
        self.prog.write_text('stub', encoding='utf-8')
        self.s3_lock = self.root / 'hil' / 'bench.lock'
        self.h723_lock = self.root / 'hil' / 'bench-h723.lock'
        inventory = mock.patch.object(bench_fw.bench_port, 'inventory_path',
                                      return_value=self.root / 'bench.local.toml')
        inventory.start()
        self.addCleanup(inventory.stop)
        self.calls = []
        # What the fake programmer reads at the loader descriptor: a boot ABI 1 loader.
        self.loader = bench_fw.H723_LOADER_MAGIC + bytes((1, 1, 0, 0))
        for name, value in [('H723_FIRMWARE', self.h723), ('OUT', self.root / 'logs')]:
            patch = mock.patch.object(bench_fw, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        environ = mock.patch.dict('os.environ', {
            'DRIVELINK_BENCH_LOCK': str(self.s3_lock),
            'DRIVELINK_H723_BENCH_LOCK': str(self.h723_lock),
            'DRIVELINK_STM32_PROGRAMMER_CLI': str(self.prog),
        })
        environ.start()
        self.addCleanup(environ.stop)
        self.lock = bench_fw.bench_lock_module()

    def stamp_app(self, bdir, mode='off'):
        (bdir / 'CMakeCache.txt').write_text(
            f'DRIVELINK_H723_BENCH_STARTUP:STRING={mode}\n', encoding='utf-8')
        app = bdir / 'drivelink_h723_app.bin'
        if app.exists():
            app.with_suffix('.bin.mode').write_text(
                f'{mode}\n{hashlib.sha256(app.read_bytes()).hexdigest()}\n', encoding='utf-8')

    def read_loader(self, step):
        """A fake `-u` loader read: write `self.loader` where the command asks for it."""
        argv = step.argv
        if step.title == 'read-loader':
            at = argv.index('-u')
            self.assertEqual(argv[at + 1:at + 3], ['0x08000400', '12'])
            Path(argv[at + 3]).write_bytes(self.loader)

    def fake_run_step(self, name, step, log, verbose):
        self.calls.append(step)
        self.read_loader(step)
        if step.title == 'build':
            bdir = self.h723 / 'build'
            bdir.mkdir(parents=True, exist_ok=True)
            (bdir / 'drivelink_h723_loader.bin').write_bytes(b'\x00' * 256)
            (bdir / 'drivelink_h723_app.bin').write_bytes(b'\x00' * 512)
            self.stamp_app(bdir)

    def run_h723(self, *args):
        buf = io.StringIO()
        with mock.patch.object(toolchains, 'arm_toolchain_env', return_value={'PATH': ''}), \
                mock.patch.object(runner, 'run_step', side_effect=self.fake_run_step), \
                contextlib.redirect_stdout(buf):
            rc = bench_fw.main(['h723', *args])
        return rc, buf.getvalue()

    UID = bytes.fromhex('1f0041000851333037363634')

    def test_hil_h723_flash_rejects_changed_binary_and_targets_only_matching_app(self):
        app = self.root / 'normal.bin'
        identity = bytes.fromhex('ab' * 32)
        description = bytearray(bench_fw.SIZE)
        description[:8] = bench_fw.MAGIC
        description[8:12] = bytes((bench_fw.FORMAT, bench_fw.STM32H723, 4, 0))
        description[16:19] = b'0.3'
        description[bench_fw.FIELDS] = identity[:8] + identity
        blob = bytes(description) + bytes(range(256)) * 600  # over one 128 KiB sector
        app.write_bytes(blob)
        image = bench_fw.h723_app_image(app)
        self.assertEqual(image.elf_sha, identity.hex())
        uid = self.UID.hex()
        board = mock.Mock(device_id=uid)
        device = mock.Mock(cli_path='cli.exe', env={})
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4)
        device.return_value = {'arm_state': 0}
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock,
                                        bench_fw.h723_memory_map(self.h723), hashlib.sha256(blob).hexdigest())
            with mock.patch.object(bench_fw, 'h723_enter_dfu', return_value=('USB2', 'matched')) as dfu, \
                    mock.patch.object(runner, 'run_step', side_effect=self.keep_writes) as run:
                board.protocol.resolve.return_value = 'COM10'
                flash.write(0, image)
                self.assertEqual(dfu.call_args.kwargs['expected_uid'], uid)
                command = run.call_args.args[1].argv
                self.assertIn('sn=matched', command)
                self.assertEqual(command[command.index('-e') + 1:command.index('-w')], ['[1', '7]'])
                self.assert_head_last(command, blob)
                app.write_bytes(blob + b'changed after preflight')
                with self.assertRaises(bench_fw.FlashNotStarted):
                    flash.write(0, image)
                self.assertEqual([c.args[1].title for c in run.call_args_list], ['read-loader', 'flash-app'])

    def keep_writes(self, name, step, log, verbose=False):
        """A fake `run_step`: keep the bytes of each `-w` file, which exist only during the call."""
        argv = step.argv
        self.read_loader(step)
        if step.title == 'read-loader':
            return
        self.written = {argv[i + 1]: Path(argv[i + 1]).read_bytes() for i, arg in enumerate(argv) if arg == '-w'}

    def assert_head_last(self, command, blob):
        """The app is written after the erase, tail first, then the first sector (vector table), each verified;
        the temporary parts are gone afterwards."""
        writes = [(command[i + 1], command[i + 2], command[i + 3]) for i, arg in enumerate(command) if arg == '-w']
        self.assertEqual([(address, verify) for _, address, verify in writes],
                         [('0x08040000', '-v'), ('0x08020000', '-v')])
        self.assertEqual([self.written[path] for path, _, _ in writes], [blob[0x20000:], blob[:0x20000]])
        self.assertFalse(any(Path(path).exists() for path, _, _ in writes))
        self.assertLess(command.index('-e'), command.index('-w'))
        self.assertGreater(command.index('-s'), len(command) - 3)

    @staticmethod
    def rom_dfu(command, flash, *, writes=None, origin=0x08000000, sector=0x20000):
        """Apply a CubeProgrammer DFU command to `flash` as ROM DFU does: `-e` erases its sectors, and each
        `-w` erases every sector it touches before writing. `writes` stops after that many writes."""
        i, done = 0, 0
        while i < len(command):
            arg = command[i]
            if arg == '-e':
                if command[i + 1].startswith('['):
                    first, last = int(command[i + 1][1:]), int(command[i + 2][:-1])
                    i += 1
                else:
                    first = last = int(command[i + 1])
                for index in range(first, last + 1):
                    flash[index * sector:(index + 1) * sector] = b'\xff' * sector
            elif arg == '-w':
                if writes is not None and done == writes:
                    return flash
                data = Path(command[i + 1]).read_bytes()
                start = int(command[i + 2], 16) - origin
                for index in range(start // sector, (start + len(data) - 1) // sector + 1):
                    flash[index * sector:(index + 1) * sector] = b'\xff' * sector
                flash[start:start + len(data)] = data
                done += 1
            i += 1
        return flash

    def test_h723_dfu_parts_leave_the_whole_app_and_an_erased_vector_sector_when_cut(self):
        mmap = bench_fw.h723_memory_map(self.h723)
        origin, sector = 0x20000, 0x20000
        capacity = int(mmap['flash']['app']['size_bytes'])
        args = bench_fw.h723_app_args()
        args.port = 'USB1'
        for size in (sector - 100, sector, sector + 1, 3 * sector + 5, capacity):
            with self.subTest(size=size):
                blob = bytes((i * 7 + i // 251) & 0xFF for i in range(size))
                image = self.root / f'app-{size}.bin'
                image.write_bytes(blob)
                parts = bench_fw.h723_head_last_parts(blob, image, mmap)
                command = bench_fw.h723_programmer_args('cli', args, mmap, self.h723, 'sn', app_parts=parts)
                flash = self.rom_dfu(command, bytearray(b'\x00' * 0x100000))
                self.assertEqual(bytes(flash[origin:origin + size]), blob)
                self.assertTrue(all(b == 0xFF for b in flash[origin + size:]))
                if size > sector:
                    # Cut after the tail: the vector-table sector is still erased, so the loader holds.
                    cut = self.rom_dfu(command, bytearray(b'\x00' * 0x100000), writes=1)
                    self.assertTrue(all(b == 0xFF for b in cut[origin:origin + sector]))
                    self.assertEqual(bytes(cut[origin + sector:origin + size]), blob[sector:])
                else:
                    self.assertEqual(len(parts), 1)

    def h723_app(self):
        identity = bytes.fromhex('cd' * 32)
        description = bytearray(bench_fw.SIZE)
        description[:8] = bench_fw.MAGIC
        description[8:12] = bytes((bench_fw.FORMAT, bench_fw.STM32H723, 4, 0))
        description[16:19] = b'0.3'
        description[bench_fw.FIELDS] = identity[:8] + identity
        app = self.root / 'normal.bin'
        app.write_bytes(bytes(description) + bytes(range(256)) * 600)  # over one 128 KiB sector
        return bench_fw.h723_app_image(app)

    def test_hil_h723_flash_uses_existing_rom_dfu_only_after_a_recorded_write(self):
        image = self.h723_app()
        uid = self.UID.hex()
        serial = bench_fw.stm32_dfu_serial(self.UID)
        board = mock.Mock(device_id=uid)
        # CDC is gone: an interrupted write left the board in ROM DFU.
        from bench.inventory import PortUnavailable
        board.protocol.resolve.side_effect = PortUnavailable('absent')
        device = mock.Mock(cli_path='cli.exe', env={})
        listing = self.dfu_listing(('USB1', 'FFFF00000000'), ('USB3', serial.lower()))
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock,
                                        bench_fw.h723_memory_map(self.h723),
                                        hashlib.sha256(image.path.read_bytes()).hexdigest())
            with mock.patch.object(bench_fw, 'capture', return_value=listing) as listed, \
                    mock.patch.object(bench_fw, 'h723_enter_dfu') as dfu, \
                    mock.patch.object(runner, 'run_step', side_effect=self.keep_writes) as run:
                # Nothing was written yet, so a missing CDC port must not lead to programming.
                with self.assertRaisesRegex(bench_fw.FlashNotStarted, 'CDC disappeared'):
                    flash.write(0, image)
                listed.assert_not_called()
                run.assert_not_called()

                flash.allow_existing_dfu = True
                flash.write(0, image)
                dfu.assert_not_called()
                device.connect.assert_not_called()
                command = run.call_args.args[1].argv
                self.assertIn('port=USB3', command)
                self.assertIn(f'sn={serial}', command)
                self.assertEqual(command[command.index('-e') + 1:command.index('-w')], ['[1', '7]'])
                self.assert_head_last(command, image.path.read_bytes())

                # Another board's DFU device alone is never programmed. With neither port, the loader
                # is holding, and the error says how to reach ROM DFU.
                listed.return_value = self.dfu_listing(('USB1', 'FFFF00000000'))
                run.reset_mock()
                with self.assertRaisesRegex(bench_fw.FlashNotStarted, 'loader is probably holding.*K1.*BOOT0'):
                    flash.write(0, image)
                run.assert_not_called()

    def test_hil_h723_erase_app_erases_the_app_span_and_stays_in_rom_dfu(self):
        image = self.h723_app()
        serial = bench_fw.stm32_dfu_serial(self.UID)
        board = mock.Mock(device_id=self.UID.hex())
        from bench.inventory import PortUnavailable
        board.protocol.resolve.side_effect = PortUnavailable('absent')
        device = mock.Mock(cli_path='cli.exe', env={})
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock,
                                        bench_fw.h723_memory_map(self.h723),
                                        hashlib.sha256(image.path.read_bytes()).hexdigest())
            flash.allow_existing_dfu = True
            with mock.patch.object(bench_fw, 'capture', return_value=self.dfu_listing(('USB2', serial))), \
                    mock.patch.object(runner, 'run_step') as run:
                with self.assertRaises(bench_fw.FlashNotStarted):
                    flash.erase_app(2)
                run.assert_not_called()
                flash.erase_app(0)
        command = run.call_args.args[1].argv
        self.assertEqual(run.call_args.args[1].title, 'erase-app')
        self.assertIn('port=USB2', command)
        self.assertEqual(command[command.index('-e') + 1:], ['[1', '7]'])
        self.assertNotIn('-w', command)
        self.assertNotIn('-s', command)  # nothing starts the loader; the caller pulses NRST

    def test_h723_wait_dfu_returns_the_matching_port_or_none_at_the_timeout(self):
        serial = bench_fw.stm32_dfu_serial(self.UID)
        listings = [self.dfu_listing(('USB1', 'FFFF00000000')), self.dfu_listing(('USB4', serial))]
        now, slept = [0.0], []

        def sleep(seconds):
            slept.append(seconds)
            now[0] += seconds

        log = io.StringIO()
        with mock.patch.object(bench_fw, 'capture', side_effect=listings):
            self.assertEqual(bench_fw.h723_wait_dfu('cli', self.UID.hex(), log, timeout=5, sleep=sleep,
                                                    clock=lambda: now[0]), 'USB4')
        self.assertEqual(slept, [0.5])
        with mock.patch.object(bench_fw, 'capture', return_value=listings[0]) as listed:
            self.assertIsNone(bench_fw.h723_wait_dfu('cli', self.UID.hex(), log, timeout=0, sleep=sleep,
                                                     clock=lambda: now[0]))
        listed.assert_called_once()

    def test_hil_h723_flash_stops_with_guidance_when_cdc_does_not_answer(self):
        from bench.cli import CliError

        image = self.h723_app()
        board = mock.Mock(device_id=self.UID.hex())
        board.protocol.resolve.return_value = 'COM10'
        device = mock.Mock(cli_path='cli.exe', env={})
        device.connect.side_effect = CliError(('info',), 4, None, '', 'no response')
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock,
                                        bench_fw.h723_memory_map(self.h723),
                                        hashlib.sha256(image.path.read_bytes()).hexdigest())
            flash.allow_existing_dfu = True
            with mock.patch.object(bench_fw, 'capture') as listed, \
                    mock.patch.object(bench_fw, 'h723_enter_dfu') as dfu, \
                    mock.patch.object(runner, 'run_step') as run, \
                    self.assertRaisesRegex(bench_fw.FlashNotStarted, 'COM10 enumerates but does not answer.*K1'):
                flash.write(0, image)
        device.assert_not_called()
        for untouched in (listed, dfu, run):
            untouched.assert_not_called()

    def dfu_listing(self, *devices):
        lines = ['=====  DFU Interface   =====']
        for index, serial in devices:
            lines += [f'  Device Index           : {index}', '  Product ID             : DFU in FS Mode',
                      f'  Serial number          : {serial}', '  Device ID              : 0x0483']
        return '\n'.join(lines) + '\n'

    def test_stm32_dfu_serial_and_listing(self):
        word0, word1, word2 = 0x0041001F, 0x30335108, 0x34363637
        self.assertEqual(bench_fw.stm32_dfu_serial(self.UID), f'{(word0 + word2) & 0xFFFFFFFF:08X}{word1 >> 16:04X}')
        # The bench WeAct: CDC UID 13003B00...35 and the DFU SN the M7b run logged.
        self.assertEqual(bench_fw.stm32_dfu_serial(bytes.fromhex('13003B000251353036343835')), '357334493035')
        with self.assertRaises(ValueError):
            bench_fw.stm32_dfu_serial(b'\x00' * 11)
        devices = bench_fw.parse_dfu_devices(self.dfu_listing(('USB1', 'AAAA'), ('USB2', 'bbbb')))
        self.assertEqual(devices, [('USB1', 'AAAA'), ('USB2', 'bbbb')])
        self.assertEqual(bench_fw.select_dfu_device(devices, 'BBBB'), 'USB2')
        with self.assertRaisesRegex(ValueError, 'found 0'):
            bench_fw.select_dfu_device(devices, 'CCCC')
        with self.assertRaisesRegex(ValueError, 'found 2'):
            bench_fw.select_dfu_device([('USB1', 'AAAA'), ('USB3', 'aaaa')], 'AAAA')

    def via_port(self, listings, *args):
        """Run --via-port with a fake CLI and programmer listing."""
        cli = self.root / 'drivelink-cli.exe'
        cli.write_text('stub', encoding='utf-8')
        seen = []
        held = []

        def fake_capture(argv, log, timeout=30, env=None):
            if argv[0] == str(cli):
                # The CLI needs Qt's MinGW runtime first on PATH on Windows.
                self.assertEqual(env, {'PATH': 'qt-runtime'})
            seen.append(argv)
            held.append(self.h723_lock.exists())
            if argv[0] == str(cli) and argv[-1] == 'info':
                return '{"ok":true,"data":{"mcu_kind":3,"board_id":4,"device_id":"' + self.UID.hex() + '"}}'
            if argv[0] == str(cli):
                return '{"ok":true}'
            return listings.pop(0) if len(listings) > 1 else listings[0]

        with mock.patch.object(bench_fw, 'capture', side_effect=fake_capture), \
                mock.patch.object(bench_fw.workspace, 'host_runtime_env', return_value={'PATH': 'qt-runtime'}), \
                mock.patch.object(bench_fw.time, 'sleep'):
            rc, out = self.run_h723('--via-port', 'COM9', '--cli', str(cli), *args)
        return rc, out, seen, held

    def test_h723_via_port_flashes_only_the_matching_dfu_device_under_one_lock(self):
        serial = bench_fw.stm32_dfu_serial(self.UID)
        before = self.dfu_listing(('USB1', 'OTHER0000000'))
        after = self.dfu_listing(('USB1', 'OTHER0000000'), ('USB2', serial))
        rc, out, seen, held = self.via_port([before, after], '--app-only', '--dfu')
        self.assertEqual(rc, 0, out)
        self.assertEqual(seen[0][-1], 'info')
        self.assertEqual(seen[2][-1], 'reboot-to-loader')
        argv = self.calls[-1].argv
        self.assertEqual(argv[:4], [str(self.prog), '-c', 'port=USB2', f'sn={serial}'])
        self.assertTrue(all(held))  # every step ran with the H723 lock held

    def test_h723_via_port_refuses_ambiguity_and_a_missing_device(self):
        serial = bench_fw.stm32_dfu_serial(self.UID)
        # Already in DFU before the reboot: which board is which is unknowable.
        rc, out, seen, _ = self.via_port([self.dfu_listing(('USB1', serial))], '--app-only', '--dfu')
        self.assertEqual(rc, 1)
        self.assertNotIn('reboot-to-loader', [argv[-1] for argv in seen])
        self.calls.clear()
        # Two DFU devices claim the serial after the reboot.
        rc, out, _, _ = self.via_port([self.dfu_listing(), self.dfu_listing(('USB1', serial), ('USB2', serial))],
                                      '--app-only', '--dfu')
        self.assertEqual(rc, 1)
        self.assertIn('found 2', out)
        self.assertNotIn('flash', [s.title for s in self.calls])
        self.calls.clear()
        # It never appears.
        with mock.patch.object(bench_fw, 'H723_DFU_TIMEOUT_S', 0):
            rc, out, _, _ = self.via_port([self.dfu_listing()], '--app-only', '--dfu')
        self.assertEqual(rc, 1)
        self.assertIn('found 0', out)
        self.assertNotIn('flash', [s.title for s in self.calls])

    def test_h723_via_port_app_only_updates_over_ota_without_the_programmer(self):
        cli = self.root / 'drivelink-cli.exe'
        cli.write_text('stub', encoding='utf-8')
        held = []

        def ota(args, build_dir, log):
            held.append(self.h723_lock.exists())
            self.assertEqual(build_dir, self.h723 / 'build')
            return 1, True

        with mock.patch.object(bench_fw, 'h723_ota_flash', side_effect=ota) as flash, \
                mock.patch.object(bench_fw, 'find_stm32_programmer', side_effect=AssertionError('no DFU')):
            rc, out = self.run_h723('--via-port', 'COM9', '--cli', str(cli), '--app-only')
        self.assertEqual(rc, 0, out)
        self.assertIn('OTA, running confirmed in slot 1', out)
        flash.assert_called_once()
        self.assertEqual(held, [True])
        self.assertNotIn('flash', [s.title for s in self.calls])

    def test_h723_via_port_passes_when_the_board_already_runs_the_image(self):
        cli = self.root / 'drivelink-cli.exe'
        cli.write_text('stub', encoding='utf-8')
        with mock.patch.object(bench_fw, 'h723_ota_flash', return_value=(0, False)), \
                mock.patch.object(bench_fw, 'find_stm32_programmer', side_effect=AssertionError('no DFU')):
            rc, out = self.run_h723('--via-port', 'COM9', '--cli', str(cli), '--app-only')
        self.assertEqual(rc, 0, out)
        self.assertIn('already running this image confirmed in slot 0', out)

    def test_h723_via_port_falls_back_to_dfu_when_ota_is_unavailable(self):
        serial = bench_fw.stm32_dfu_serial(self.UID)
        before = self.dfu_listing(('USB1', 'OTHER0000000'))
        after = self.dfu_listing(('USB1', 'OTHER0000000'), ('USB2', serial))
        with mock.patch.object(bench_fw, 'h723_ota_flash', return_value=None) as flash:
            rc, out, seen, _ = self.via_port([before, after], '--app-only')
        self.assertEqual(rc, 0, out)
        flash.assert_called_once()
        self.assertEqual(seen[2][-1], 'reboot-to-loader')
        self.assertIn(f'sn={serial}', self.calls[-1].argv)

    def test_h723_ota_is_used_only_for_a_normal_app_without_an_erase(self):
        base = dict(via_port='COM9', app_only=True, startup_test='off', erase=False, erase_all=False, dfu=False,
                    start=True)
        self.assertTrue(bench_fw.h723_uses_ota(mock.Mock(**base)))
        for change in (dict(via_port=None), dict(app_only=False), dict(startup_test='crash'), dict(erase=True),
                       dict(erase_all=True), dict(dfu=True), dict(start=False)):
            with self.subTest(change):
                self.assertFalse(bench_fw.h723_uses_ota(mock.Mock(**{**base, **change})))

    def test_h723_dfu_flag_needs_via_port_and_app_only(self):
        for extra in (('--app-only',), ('--via-port', 'COM9')):
            with self.subTest(extra):
                rc, out = self.run_h723('--dfu', *extra)
                self.assertEqual(rc, 1)
                self.assertIn('--dfu', out)
                self.assertEqual(self.calls, [])

    def test_h723_ota_flash_maps_outcomes(self):
        import h723_ota
        self.fake_run_step('bench_fw', mock.Mock(title='build'), None, False)
        app = self.h723_app()
        build = self.h723 / 'build'
        (build / 'drivelink_h723_app.bin').write_bytes(app.path.read_bytes())
        args = mock.Mock(via_port='COM9', cli='cli.exe')
        log = io.StringIO()
        with mock.patch.object(bench_fw, 'h723_cli', return_value='cli.exe'), \
                mock.patch.object(bench_fw.workspace, 'host_runtime_env', return_value={'PATH': 'qt-runtime'}), \
                mock.patch('bench.cli.Device') as device_class, \
                mock.patch.object(h723_ota, 'ota_update') as update:
            device = device_class.return_value
            device.connect.return_value = {'mcu_kind': 3, 'board_id': 4}
            update.return_value = 0
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(bench_fw.h723_ota_flash(args, build, log), (0, True))
                self.assertEqual(device_class.call_args.args[1], 'serial://COM9')
                self.assertEqual(device_class.call_args.kwargs['env'], {'PATH': 'qt-runtime'})
                self.assertEqual(update.call_args.args[2], app.elf_sha)
                update.side_effect = h723_ota.OtaUnavailable('capacity 0')
                self.assertIsNone(bench_fw.h723_ota_flash(args, build, log))
                update.side_effect = h723_ota.OtaAlreadyRunning(1)
                self.assertEqual(bench_fw.h723_ota_flash(args, build, log), (1, False))
                update.side_effect = h723_ota.OtaFailed('not verified')
                with self.assertRaisesRegex(h723_ota.OtaFailed, 'not verified'):
                    bench_fw.h723_ota_flash(args, build, log)
                update.side_effect = h723_ota.OtaRefused('armed')
                with self.assertRaisesRegex(ValueError, 'OTA refused: armed'):
                    bench_fw.h723_ota_flash(args, build, log)
                update.side_effect = None
                device.connect.return_value = {'mcu_kind': 2, 'board_id': 4}
                with self.assertRaisesRegex(ValueError, 'WeAct'):
                    bench_fw.h723_ota_flash(args, build, log)
                device.connect.side_effect = AssertionError('no answer')
                with self.assertRaisesRegex(ValueError, 'did not answer'):
                    bench_fw.h723_ota_flash(args, build, log)

    def test_h723_via_port_rejects_empty_values(self):
        for port in ('', '   '):
            with self.subTest(port=port):
                with mock.patch.object(bench_fw, 'run_h723') as run:
                    rc, out = self.run_h723('--via-port', port)
                self.assertEqual(rc, 1)
                self.assertIn('nonempty CDC port', out)
                run.assert_not_called()

    def test_h723_via_port_requires_h723_board_and_mcu(self):
        for data in ('{"board_id":4}', '{"mcu_kind":3,"board_id":9}', '{"mcu_kind":2,"board_id":4}'):
            with self.subTest(data=data), mock.patch.object(bench_fw, 'capture') as capture:
                capture.return_value = '{"ok":true,"data":' + data + '}'
                with self.assertRaisesRegex(ValueError, 'WeAct MiniSTM32H723'):
                    bench_fw.h723_enter_dfu('cli', 'COM9', 'programmer', None)
                capture.assert_called_once()

    def test_h723_via_port_rejects_an_explicit_port(self):
        rc, out = self.run_h723('--via-port', 'COM9', '--port', 'USB1')
        self.assertEqual(rc, 1)
        self.assertIn('--via-port', out)
        self.assertEqual(self.calls, [])

    def test_h723_lock_is_separate_from_s3_and_allows_concurrent_s3_lock(self):
        with mock.patch.dict('os.environ', {}, clear=False) as env:
            env.pop('DRIVELINK_H723_BENCH_LOCK', None)
            self.assertNotEqual(bench_fw.h723_lock_path(), self.s3_lock)
            self.assertEqual(bench_fw.h723_lock_path().name, 'bench-h723.lock')

        with self.lock.BenchLock(self.s3_lock, command='hil.py run', pid_alive=lambda _pid: True):
            with mock.patch.object(self.lock, '_pid_alive', return_value=True), \
                    mock.patch.object(self.lock.os, 'getpid', return_value=-5):
                rc, _ = self.run_h723()
                self.assertEqual(rc, 0)
        self.assertEqual([s.title for s in self.calls], ['configure', 'build', 'flash'])

    def test_h723_full_flash_uses_memory_map_and_start_by_default(self):
        rc, _ = self.run_h723('--erase', '--port', 'USB2')
        self.assertEqual(rc, 0)
        argv = self.calls[-1].argv
        self.assertEqual(argv[:5], [str(self.prog), '-c', 'port=USB2', '-e', 'all'])
        self.assertIn('0x08000000', argv)
        self.assertIn('0x08020000', argv)
        self.assertEqual(argv[-2:], ['-s', '0x08000000'])

    def test_h723_loader_only_no_start_prompts_nrst_and_skips_app(self):
        rc, out = self.run_h723('--loader-only', '--no-start')
        self.assertEqual(rc, 0)
        argv = self.calls[-1].argv
        self.assertIn('0x08000000', argv)
        self.assertNotIn('0x08020000', argv)
        self.assertNotIn('-s', argv)
        self.assertIn('NRST', out)

    def test_h723_app_only_and_read_option_bytes(self):
        rc, _ = self.run_h723('--app-only', '--no-build')
        self.assertEqual(rc, 1)  # binary missing before build

        self.calls.clear()
        rc, _ = self.run_h723('--read-option-bytes')
        self.assertEqual(rc, 0)
        self.assertEqual([s.title for s in self.calls], ['read-ob'])
        self.assertEqual(self.calls[0].argv, [str(self.prog), '-c', 'port=USB1', '-ob', 'displ'])

    def test_configured_h723_matches_rom_dfu_identity_under_the_lock(self):
        from test_bench_port import H723_ONLY
        inventory = self.root / 'bench.local.toml'
        inventory.write_text(H723_ONLY.replace('0123456789ABCDEF01234567', self.UID.hex()),
                             encoding='utf-8')
        serial = bench_fw.stm32_dfu_serial(self.UID)
        listing = f'Device Index: USB1\nSerial number: other\nDevice Index: USB3\nSerial number: {serial}'

        def enumerate_usb(argv, _log):
            self.assertEqual(argv, [str(self.prog), '-l', 'usb'])
            self.assertTrue(self.h723_lock.is_file())
            return listing

        with mock.patch.object(bench_fw, 'capture', side_effect=enumerate_usb):
            code, output = self.run_h723()
        self.assertEqual(code, 0, output)
        self.assertEqual(self.calls[-1].argv[1:4], ['-c', 'port=USB3', f'sn={serial}'])

    def test_configured_h723_passes_inventory_uid_to_cdc_verification(self):
        from test_bench_port import H723_ONLY
        inventory = self.root / 'bench.local.toml'
        inventory.write_text(H723_ONLY, encoding='utf-8')
        from test_bench_port import fake_ports
        with fake_ports(('COM9', '0123456789ABCDEF01234567')), \
                mock.patch.object(bench_fw, 'capture', return_value=''), \
                mock.patch.object(bench_fw, 'h723_cli', return_value='cli'), \
                mock.patch.object(bench_fw, 'h723_enter_dfu', side_effect=ValueError('UID mismatch')) as enter:
            code, output = self.run_h723()
        self.assertEqual(code, 1, output)
        self.assertIn('UID mismatch', output)
        self.assertEqual(enter.call_args.kwargs['expected_uid'].lower(), '0123456789abcdef01234567')
        self.assertNotIn('flash', [step.title for step in self.calls])

    def test_h723_dry_run_never_runs_commands_or_writes_logs(self):
        with mock.patch.object(toolchains, 'arm_toolchain_env') as env, \
                mock.patch.object(runner, 'run_step') as run, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(bench_fw.main(['h723', '--dry-run']), 0)
        env.assert_not_called()
        run.assert_not_called()
        self.assertFalse(bench_fw.OUT.exists())

    def test_h723_erase_is_scoped_and_rejects_unsafe_combinations(self):
        rc, _ = self.run_h723('--loader-only', '--erase')
        self.assertEqual(rc, 0)
        argv = self.calls[-1].argv
        self.assertEqual(argv[:5], [str(self.prog), '-c', 'port=USB1', '-e', '0'])
        self.assertNotIn('all', argv)

        self.calls.clear()
        rc, _ = self.run_h723('--app-only', '--erase')
        self.assertEqual(rc, 0)
        argv = self.calls[-1].argv
        self.assertEqual(argv[:6], [str(self.prog), '-c', 'port=USB1', '-e', '[1', '7]'])
        self.assertNotIn('all', argv)

        self.calls.clear()
        rc, _ = self.run_h723('--loader-only', '--erase-all', '--start')
        self.assertEqual(rc, 0)
        argv = self.calls[-1].argv
        self.assertEqual(argv[:5], [str(self.prog), '-c', 'port=USB1', '-e', 'all'])
        self.assertIn('0x08000000', argv)
        self.assertNotIn('0x08020000', argv)

        self.calls.clear()
        rc, out = self.run_h723('--app-only', '--erase-all')
        self.assertEqual(rc, 1)
        self.assertEqual(self.calls, [])
        self.assertIn('--erase-all', out)

        rc, _ = self.run_h723('--read-option-bytes', '--erase')
        self.assertEqual(rc, 1)
        rc, _ = self.run_h723('--read-option-bytes', '--erase-all')
        self.assertEqual(rc, 1)
        self.assertEqual(self.calls, [])

    def test_h723_binary_zero_and_oversized_messages(self):
        bdir = self.h723 / 'build'
        bdir.mkdir(parents=True, exist_ok=True)
        (bdir / 'drivelink_h723_loader.bin').write_bytes(b'')
        (bdir / 'drivelink_h723_app.bin').write_bytes(b'\x00' * 512)
        self.stamp_app(bdir)
        rc, _ = self.run_h723('--no-build')
        self.assertEqual(rc, 1)
        log_text = (self.root / 'logs' / 'h723.log').read_text(encoding='utf-8')
        self.assertIn('empty (0 bytes)', log_text)

        (bdir / 'drivelink_h723_loader.bin').write_bytes(b'\x00' * 131073)
        rc, _ = self.run_h723('--no-build')
        self.assertEqual(rc, 1)
        log_text = (self.root / 'logs' / 'h723.log').read_text(encoding='utf-8')
        self.assertIn('exceeds', log_text)

    def test_h723_startup_injection_uses_separate_app_build(self):
        rc, message = self.run_h723('--startup-test', 'fault', '--dry-run')
        self.assertEqual(rc, 1)
        self.assertIn('--app-only', message)
        for mode in ('fault', 'hang', 'selftest', 'starve', 'late-start', 'tim5-stall'):
            with self.subTest(mode=mode):
                rc, message = self.run_h723('--app-only', '--startup-test', mode, '--dry-run')
                self.assertEqual(rc, 0)
                self.assertIn(f'startup-{mode}', message)
                self.assertIn(f'-DDRIVELINK_H723_BENCH_STARTUP={mode}', message)
        rc, message = self.run_h723('--app-only', '--dry-run')
        self.assertEqual(rc, 0)
        self.assertIn('-DDRIVELINK_H723_BENCH_STARTUP=off', message)

    def test_h723_loader_boot_abi_reads_the_descriptor_and_zero_otherwise(self):
        good = bench_fw.H723_LOADER_MAGIC + bytes((1, 3, 0, 0))
        self.assertEqual(bench_fw.h723_loader_boot_abi(good), 3)
        # A loader from before the descriptor has code there; erased flash, a short read and any
        # damaged field read as no descriptor.
        self.assertEqual(bench_fw.h723_loader_boot_abi(bytes.fromhex('80b500af024b1b6801020000')), 0)
        self.assertEqual(bench_fw.h723_loader_boot_abi(b'\xff' * 12), 0)
        self.assertEqual(bench_fw.h723_loader_boot_abi(good[:11]), 0)
        for index in (0, 7):
            with self.subTest(index=index):
                damaged = bytearray(good)
                damaged[index] ^= 1
                self.assertEqual(bench_fw.h723_loader_boot_abi(bytes(damaged)), 0)
        self.assertEqual(bench_fw.h723_loader_boot_abi(bench_fw.H723_LOADER_MAGIC + bytes((0, 3, 0, 0))), 0)
        # A later format keeps the first ten bytes and may use the last two.
        self.assertEqual(bench_fw.h723_loader_boot_abi(bench_fw.H723_LOADER_MAGIC + bytes((2, 3, 0x5A, 0xA5))), 3)

    def test_h723_app_only_reads_the_loader_first_and_refuses_an_older_one(self):
        rc, out = self.run_h723('--app-only', '--port', 'USB2')
        self.assertEqual(rc, 0, out)
        titles = [s.title for s in self.calls]
        self.assertEqual(titles[-2:], ['read-loader', 'flash'])
        self.assertEqual(self.calls[-2].argv[:3], [str(self.prog), '-c', 'port=USB2'])
        self.assertFalse((bench_fw.OUT / 'h723-loader-descriptor.bin').exists())

        for loader, have in ((bytes.fromhex('80b500af024b1b6801020000'), 'no loader descriptor'),
                             (bench_fw.H723_LOADER_MAGIC + bytes((1, 0, 0, 0)), 'no loader descriptor')):
            with self.subTest(have=have):
                self.calls.clear()
                self.loader = loader
                rc, out = self.run_h723('--app-only', '--port', 'USB2')
                self.assertEqual(rc, 1)
                self.assertIn(have, out)
                self.assertIn('needs boot ABI 1', out)
                self.assertIn('h723 --erase --port USB2', out)
                self.assertNotIn('flash', [s.title for s in self.calls])

        # A newer build needs a newer loader than the board has.
        mmap = json.loads((self.h723 / 'memory_map.json').read_text(encoding='utf-8'))
        mmap['loader_descriptor']['boot_abi'] = 2
        (self.h723 / 'memory_map.json').write_text(json.dumps(mmap), encoding='utf-8')
        self.loader = bench_fw.H723_LOADER_MAGIC + bytes((1, 1, 0, 0))
        self.calls.clear()
        rc, out = self.run_h723('--app-only')
        self.assertEqual(rc, 1)
        self.assertIn('declares boot ABI 1; this app needs boot ABI 2', out)
        self.assertIn('h723 --erase\n', out)
        self.assertNotIn('flash', [s.title for s in self.calls])

        # A full flash writes the loader too, so it reads nothing first.
        self.calls.clear()
        rc, out = self.run_h723('--erase')
        self.assertEqual(rc, 0, out)
        self.assertNotIn('read-loader', [s.title for s in self.calls])

    def test_h723_app_only_dry_run_shows_the_loader_read(self):
        rc, out = self.run_h723('--app-only', '--dry-run')
        self.assertEqual(rc, 0)
        self.assertIn('-u 0x08000400 12', out)
        self.assertIn('boot ABI 1 or later', out)
        rc, out = self.run_h723('--erase', '--dry-run')
        self.assertEqual(rc, 0)
        self.assertNotIn('-u 0x08000400', out)

    def test_hil_h723_flash_refuses_an_older_loader_before_writing(self):
        image = self.h723_app()
        uid = self.UID.hex()
        board = mock.Mock(device_id=uid)
        board.protocol.resolve.return_value = 'COM10'
        device = mock.Mock(cli_path='cli.exe', env={})
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4)
        device.return_value = {'arm_state': 0}
        self.loader = b'\xff' * 12
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock,
                                        bench_fw.h723_memory_map(self.h723),
                                        hashlib.sha256(image.path.read_bytes()).hexdigest())
            with mock.patch.object(bench_fw, 'h723_enter_dfu', return_value=('USB2', 'matched')), \
                    mock.patch.object(runner, 'run_step', side_effect=self.keep_writes) as run:
                # Not FlashNotStarted: the board was left in ROM DFU.
                with self.assertRaises(bench_fw.H723LoaderTooOld) as raised:
                    flash.write(0, image)
                self.assertNotIsInstance(raised.exception, bench_fw.FlashNotStarted)
                self.assertEqual([c.args[1].title for c in run.call_args_list], ['read-loader'])
                self.assertIn('sn=matched', run.call_args.args[1].argv)
        # The split parts are gone even though nothing was written.
        self.assertEqual(sorted(p.name for p in self.root.glob('normal.*.bin')), [])

    def test_hil_h723_flash_reads_no_loader_for_a_memory_map_from_before_boot_abis(self):
        # A HIL recovery record pins the memory map of its run; one from before boot ABIs has no
        # loader_descriptor, and its app checks no loader.
        image = self.h723_app()
        uid = self.UID.hex()
        board = mock.Mock(device_id=uid)
        board.protocol.resolve.return_value = 'COM10'
        device = mock.Mock(cli_path='cli.exe', env={})
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4)
        device.return_value = {'arm_state': 0}
        mmap = bench_fw.h723_memory_map(self.h723)
        del mmap['loader_descriptor']
        with self.lock.BenchLock(self.h723_lock) as lock:
            flash = bench_fw.H723Flash(board, device, self.root / 'flash.log', lock, mmap,
                                        hashlib.sha256(image.path.read_bytes()).hexdigest())
            with mock.patch.object(bench_fw, 'h723_enter_dfu', return_value=('USB2', 'matched')), \
                    mock.patch.object(runner, 'run_step', side_effect=self.keep_writes) as run:
                flash.write(0, image)
                self.assertEqual([c.args[1].title for c in run.call_args_list], ['flash-app'])
        self.assertIn('predates boot ABIs', (self.root / 'flash.log').read_text(encoding='utf-8'))

    def test_h723_hold_help_names_the_app_hold_on_an_old_loader(self):
        self.assertIn('15 blinks', bench_fw.H723_HOLD_HELP)
        self.assertIn('--erase', bench_fw.H723_HOLD_HELP)

    def test_h723_no_build_checks_cache_and_image_stamp_for_all_modes(self):
        for mode in ('off', 'fault', 'hang', 'selftest', 'starve', 'late-start', 'tim5-stall'):
            with self.subTest(mode=mode):
                bdir = bench_fw.h723_build_dir(self.h723, mode)
                bdir.mkdir(parents=True, exist_ok=True)
                app = bdir / 'drivelink_h723_app.bin'
                app.write_bytes(b'\x00' * 512)
                args = ('--app-only', '--no-build', '--startup-test', mode)
                self.assertEqual(self.run_h723(*args)[0], 1)  # No cache.
                (bdir / 'CMakeCache.txt').write_text('other:STRING=value\n', encoding='utf-8')
                self.assertEqual(self.run_h723(*args)[0], 1)
                self.stamp_app(bdir, 'off' if mode != 'off' else 'fault')
                self.assertEqual(self.run_h723(*args)[0], 1)
                self.stamp_app(bdir, mode)
                self.assertEqual(self.run_h723(*args)[0], 0)
                app.write_bytes(b'\x01' * 512)
                self.assertEqual(self.run_h723(*args)[0], 1)  # A copied binary.

    def test_plan_fw_h723_explicitly_disables_startup_injection(self):
        with mock.patch.object(toolchains, 'arm_toolchain_env', return_value={'PATH': ''}):
            steps = plans.plan_fw_h723('4')
        self.assertEqual(steps[0].title, 'configure')
        self.assertIn('-DDRIVELINK_H723_BENCH_STARTUP=off', steps[0].argv)
        self.assertEqual(len(steps), 18)
        for i, mode in enumerate(('fault', 'hang', 'selftest', 'starve', 'late-start', 'tim5-stall', 'crash',
                                  'variant'), start=1):
            with self.subTest(mode=mode):
                path = f'{config.FW_H723}/build/startup-{mode}'
                self.assertIn(f'-DDRIVELINK_H723_BENCH_STARTUP={mode}', steps[2*i].argv)
                self.assertIn(path, steps[2*i].argv)
                self.assertIn(path, steps[2*i+1].argv)

    def test_find_stm32_programmer_has_no_developer_local_fallback(self):
        with mock.patch.dict('os.environ', {}, clear=True), \
                mock.patch.object(bench_fw.shutil, 'which', return_value=None), \
                mock.patch.object(bench_fw.Path, 'exists', return_value=True) as exists_mock:
            # With empty ProgramFiles and no PATH/env, non-POSIX still checks nothing local.
            with mock.patch.object(config, 'WINDOWS', True):
                with self.assertRaises(config.Unavailable):
                    bench_fw.find_stm32_programmer()
        exists_mock.assert_not_called()


class F411BenchTest(unittest.TestCase):
    H723_UID = bytes.fromhex('13003B000251353036343835')  # the bench WeAct H723 (DFU SN 357334493035)
    F411_UID = bytes.fromhex('3A0025000F51333131383538')

    def setUp(self):
        self.root = temp_root(self)
        self.f411 = self.root / 'f411'
        self.f411.mkdir()
        (self.f411 / 'memory_map.json').write_text(
            '{"flash":{"boot":{"origin":"0x08000000","size_bytes":32768},'
            '"record":{"origin":"0x08008000","size_bytes":16384},'
            '"app":{"origin":"0x0800C000","size_bytes":475136}}}\n', encoding='utf-8')
        self.prog = self.root / 'STM32_Programmer_CLI.exe'
        self.prog.write_text('stub', encoding='utf-8')
        locks = self.root / 'hil'
        self.f411_lock = locks / 'bench-f411.lock'
        self.inventory = self.root / 'bench.local.toml'
        self.enterContext(mock.patch.object(bench_fw.bench_port, 'inventory_path', lambda: self.inventory))
        self.enterContext(mock.patch.multiple(bench_fw, F411_FIRMWARE=self.f411, OUT=self.root / 'logs'))
        variables = {'DRIVELINK_STM32_PROGRAMMER_CLI': str(self.prog)}
        for board in ('', 'H723_', 'F411_'):  # every board's lock in the temporary folder
            variables[f'DRIVELINK_{board}BENCH_LOCK'] = str(locks / f'bench{"-" + board[:-1].lower() if board else ""}.lock')
        self.enterContext(mock.patch.dict('os.environ', variables))
        self.calls = []
        self.stlink = False  # run_f411 passes --dfu

    def write_inventory(self, f411_entry=True, dfu_serial=None):
        from test_bench_port import H723_ONLY
        text = H723_ONLY.replace('0123456789ABCDEF01234567', self.H723_UID.hex().upper())
        if f411_entry:
            uid = self.F411_UID.hex().upper()
            text += (f'\n[boards.f411]\nkind = "f411"\ndevice_id = "{uid}"\nprotocol = {{ usb_serial = "{uid}" }}\n'
                     + (f'dfu_serial = "{dfu_serial}"\n' if dfu_serial else ''))
        self.inventory.write_text(text, encoding='utf-8')

    def listing(self, *devices):
        return ''.join(f'Device Index: {index}\nSerial number: {serial}\n' for index, serial in devices)

    def both_in_dfu(self):
        return self.listing(('USB1', bench_fw.stm32_dfu_serial(self.H723_UID)),
                            ('USB2', bench_fw.stm32_dfu_serial(self.F411_UID)))

    def fake_run_step(self, name, step, log, verbose):
        self.calls.append(step)
        if step.title == 'build':
            image = getattr(self, 'image', 'spi')
            bdir = bench_fw.f411_build_dir(self.f411, self.mode, image)
            bdir.mkdir(parents=True, exist_ok=True)
            (bdir / 'CMakeCache.txt').write_text(f'DRIVELINK_F411_BENCH_STARTUP:STRING={self.mode}\n'
                                                 f'DRIVELINK_F411_LINK:STRING={image}\n', encoding='utf-8')
            app = bdir / 'drivelink_f411_app.bin'
            app.write_bytes(b'\x01' * 1024)
            (bdir / bench_fw.F411_BOOT_BINS[image]).write_bytes(b'\x02' * 512)
            app.with_suffix('.bin.mode').write_text(
                f'{bench_fw.f411_image_name(self.mode, image)}\n{hashlib.sha256(app.read_bytes()).hexdigest()}\n',
                encoding='utf-8')

    def run_f411(self, *args, listing=None, mode='off', device_id='0x0431', image='spi'):
        self.mode = mode
        self.image = image
        self.connects = []

        def enumerate_usb(argv, _log):
            self.assertTrue(self.f411_lock.is_file())
            if argv[1:2] == ['-c']:  # the connect that checks the chip before any write
                self.assertEqual(len(argv), 4, argv)
                self.connects.append(argv)
                return f'SN          : {argv[3][3:]}\nDevice ID   : {device_id}\nDevice name : chip\n'
            self.assertEqual(argv, [str(self.prog), '-l', 'usb'])
            return listing if listing is not None else self.both_in_dfu()

        buf = io.StringIO()
        with mock.patch.object(toolchains, 'arm_toolchain_env', return_value={'PATH': ''}), \
                mock.patch.object(runner, 'run_step', side_effect=self.fake_run_step), \
                mock.patch.object(bench_fw, 'capture', side_effect=enumerate_usb), \
                contextlib.redirect_stdout(buf):
            rc = bench_fw.main(['f411', *(() if self.stlink else ('--dfu',)), *args])
        return rc, buf.getvalue()

    def test_shared_dfu_helpers_take_either_board(self):
        h723, f411 = (bench_fw.stm32_dfu_serial(uid) for uid in (self.H723_UID, self.F411_UID))
        self.assertEqual(h723, '357334493035')
        word0, word1, word2 = 0x0025003A, 0x3133510F, 0x38353831
        self.assertEqual(f411, f'{(word0 + word2) & 0xFFFFFFFF:08X}{word1 >> 16:04X}')
        listing = self.both_in_dfu()
        self.assertEqual(bench_fw.parse_dfu_devices(listing), [('USB1', h723), ('USB2', f411)])
        self.assertEqual([bench_fw.select_dfu_device(bench_fw.parse_dfu_devices(listing), serial)
                          for serial in (h723, f411)], ['USB1', 'USB2'])
        log = io.StringIO()
        with mock.patch.object(bench_fw, 'capture', return_value=listing) as listed:
            self.assertEqual(bench_fw.wait_dfu_device('cli', f411, log, timeout=0), 'USB2')
            self.assertEqual(bench_fw.h723_wait_dfu('cli', self.H723_UID.hex(), log, timeout=0), 'USB1')
            self.assertIsNone(bench_fw.wait_dfu_device('cli', '000000000000', log, timeout=0))
        self.assertEqual(listed.call_args_list[0].args[0], ['cli', '-l', 'usb'])
        self.assertEqual((bench_fw.stm32_build_dir(self.f411, 'off'), bench_fw.stm32_build_dir(self.f411, 'hang')),
                         (self.f411 / 'build', self.f411 / 'build' / 'startup-hang'))

    def test_inventory_f411_flashes_only_its_dfu_device_under_its_lock(self):
        self.write_inventory()
        code, output = self.run_f411()
        self.assertEqual(code, 0, output)
        serial = bench_fw.stm32_dfu_serial(self.F411_UID)
        build = self.f411 / 'build'
        self.assertEqual([step.title for step in self.calls], ['configure', 'build', 'flash'])
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=off', self.calls[0].argv)
        self.assertEqual(self.calls[-1].argv, [str(self.prog), '-c', 'port=USB2', f'sn={serial}',
                                               '-w', str(build / 'drivelink_f411_boot_spi.bin'), '0x08000000', '-v',
                                               '-w', str(build / 'drivelink_f411_app.bin'), '0x0800C000', '-v',
                                               '-w', str(build / 'drivelink_f411_record.bin'), '0x08008000', '-v',
                                               '-s', '0x08000000'])
        # The record names the app as the bootloader checks it.
        self.assertEqual((build / 'drivelink_f411_record.bin').read_bytes(),
                         bench_fw.f411_record((build / 'drivelink_f411_app.bin').read_bytes()))
        self.assertIn('with its bootloader and record', output)
        self.assertEqual(self.connects, [[str(self.prog), '-c', 'port=USB2', f'sn={serial}']])
        self.assertFalse(self.f411_lock.exists())  # released after the write

    def test_refuses_a_chip_that_is_not_an_f411_even_without_an_inventory(self):
        # No inventory, so nothing names the H723's serial; the chip's device ID still refuses it.
        h723 = bench_fw.stm32_dfu_serial(self.H723_UID)
        self.inventory.unlink(missing_ok=True)
        for device_id, message in (('0x0483', 'device ID 0x483, not an STM32F411'),
                                   ('unknown', "could not read the chip's device ID")):
            with self.subTest(device_id=device_id):
                self.calls.clear()
                code, output = self.run_f411('--serial', h723, listing=self.listing(('USB1', h723)),
                                             device_id=device_id)
                self.assertEqual(code, 1, output)
                self.assertIn(message, output)
                self.assertEqual(self.connects, [[str(self.prog), '-c', 'port=USB1', f'sn={h723}']])
                self.assertNotIn('flash', [step.title for step in self.calls])
        self.assertEqual(bench_fw.parse_device_id('Device ID   : 0x0431\n'), 0x431)
        self.assertIsNone(bench_fw.parse_device_id('Device name : STM32F411xC/E\n'))

    def test_selection_prefers_the_recorded_dfu_serial_and_an_explicit_serial(self):
        self.write_inventory(dfu_serial='0A0B0C0D0E0F')
        listing = self.listing(('USB1', bench_fw.stm32_dfu_serial(self.H723_UID)), ('USB3', '0A0B0C0D0E0F'))
        code, output = self.run_f411(listing=listing)
        self.assertEqual(code, 0, output)
        self.assertEqual(self.calls[-1].argv[2:4], ['port=USB3', 'sn=0A0B0C0D0E0F'])
        self.calls.clear()
        code, output = self.run_f411('--serial', 'aaaabbbbcccc', '--port', 'USB5', '--startup-test', 'hang',
                                     listing=self.listing(('USB5', 'AAAABBBBCCCC'), ('USB6', '0A0B0C0D0E0F')),
                                     mode='hang')
        self.assertEqual(code, 0, output)
        self.assertEqual(self.calls[-1].argv[2:5], ['port=USB5', 'sn=AAAABBBBCCCC', '-w'])
        self.assertIn('startup-hang', self.calls[-1].argv[5])
        self.assertTrue(self.calls[-1].argv[5].endswith('drivelink_f411_boot_spi.bin'))

    def test_refuses_when_it_cannot_tell_the_f411_or_would_pick_the_h723(self):
        h723 = bench_fw.stm32_dfu_serial(self.H723_UID)
        cases = [
            # No F411 entry and no --serial: both boards are just DFU devices.
            (dict(f411_entry=False), (), 'cannot tell the F411'),
            # An explicit serial that is the H723's.
            (dict(f411_entry=False), ('--serial', h723), "is the H723 'h723'"),
            # The F411 is not in DFU, though the H723 is.
            (dict(), (), 'no ROM DFU device with serial'),
            (dict(), ('--port', 'USB1'), '--port USB1 is not the DFU device'),
            (dict(), ('--serial', '12345'), '12 hex characters'),
        ]
        listings = {2: self.listing(('USB1', h723))}
        for index, (inventory, args, message) in enumerate(cases):
            with self.subTest(args=args, message=message):
                self.calls.clear()
                self.write_inventory(**inventory)
                code, output = self.run_f411(*args, listing=listings.get(index))
                self.assertEqual(code, 1, output)
                self.assertIn(message, output)
                self.assertNotIn('flash', [step.title for step in self.calls])

    def test_erase_bootloader_erases_its_sectors_and_writes_nothing(self):
        self.write_inventory()
        serial = bench_fw.stm32_dfu_serial(self.F411_UID)
        code, output = self.run_f411('--erase-bootloader')
        self.assertEqual(code, 0, output)
        self.assertEqual([step.argv for step in self.calls],
                         [[str(self.prog), '-c', 'port=USB2', f'sn={serial}', '-e', '[0', '1]']])
        self.assertEqual(len(self.connects), 1)  # the chip is still checked first
        self.assertIn('record and app are untouched', output)
        self.calls.clear()
        code, output = self.run_f411('--erase-bootloader', device_id='0x0483')
        self.assertEqual((code, self.calls), (1, []), output)
        code, output = self.run_f411('--erase-bootloader', '--dry-run')
        self.assertEqual((code, self.calls), (0, []), output)
        self.assertIn('-e [0 1]', output)
        self.assertNotIn('cmake', output)

    def test_f411_dry_run_shows_the_commands_and_runs_nothing(self):
        self.write_inventory()
        serial = bench_fw.stm32_dfu_serial(self.F411_UID)
        with mock.patch.object(toolchains, 'arm_toolchain_env') as env, \
                mock.patch.object(runner, 'run_step') as run, \
                mock.patch.object(bench_fw, 'capture') as capture:
            code, output = self.run_f411('--dry-run', '--startup-test', 'hang')
            env.assert_not_called()
            run.assert_not_called()
            capture.assert_not_called()
        self.assertEqual(code, 0, output)
        build = self.f411 / 'build' / 'startup-hang'
        self.assertIn(f'-B {build} -G Ninja', output)
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=hang', output)
        self.assertIn(f'lock: {self.f411_lock}', output)
        self.assertIn(f'serial {serial} (inventory board f411)', output)
        self.assertIn(f'-c "port=<its DFU port>" sn={serial} -w', output)
        self.assertIn('drivelink_f411_record.bin 0x08008000 -v -s 0x08000000', output)
        self.assertIn('drivelink_f411_record.bin names the app (size, SHA-256)', output)
        self.assertIn('refuses unless the device ID is 0x431 (STM32F411)', output)
        self.assertFalse(bench_fw.OUT.exists())
        self.write_inventory(f411_entry=False)
        code, output = self.run_f411('--dry-run', '--no-build')
        self.assertEqual(code, 0, output)
        self.assertNotIn('cmake', output)
        self.assertIn('refuses: no --serial and no F411 inventory entry', output)

    def test_image_option_builds_and_flashes_each_link_in_its_own_folder(self):
        self.write_inventory()
        for image, folder in (('i2c', 'i2c'), ('i2c_100khz', 'i2c-100khz')):
            with self.subTest(image=image):
                self.calls.clear()
                code, output = self.run_f411('--image', image, image=image)
                self.assertEqual(code, 0, output)
                build = self.f411 / 'build' / folder
                configure = self.calls[0].argv
                self.assertEqual(configure[configure.index('-B') + 1], build.as_posix())
                self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=off', configure)
                self.assertIn(f'-DDRIVELINK_F411_LINK={image}', configure)
                self.assertEqual(self.calls[-1].argv[4:6], ['-w', str(build / 'drivelink_f411_boot_i2c.bin')])
                self.assertEqual(self.calls[-1].argv[8:10], ['-w', str(build / 'drivelink_f411_app.bin')])
                self.assertIn(f'PASS f411: {image} image', output)
        # The default is the SPI image in `build`, configured for SPI.
        self.calls.clear()
        code, output = self.run_f411()
        self.assertEqual(code, 0, output)
        self.assertIn('-DDRIVELINK_F411_LINK=spi', self.calls[0].argv)
        self.assertEqual(self.calls[-1].argv[9], str(self.f411 / 'build' / 'drivelink_f411_app.bin'))

    def test_the_hang_image_takes_the_i2c_bootloader_from_its_own_folder(self):
        self.write_inventory()
        code, output = self.run_f411('--image', 'i2c', '--startup-test', 'hang', mode='hang', image='i2c')
        self.assertEqual(code, 0, output)
        build = self.f411 / 'build' / 'startup-hang-i2c'
        configure = self.calls[0].argv
        self.assertEqual(configure[configure.index('-B') + 1], build.as_posix())
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=hang', configure)
        self.assertIn('-DDRIVELINK_F411_LINK=i2c', configure)
        self.assertEqual(self.calls[-1].argv[5], str(build / 'drivelink_f411_boot_i2c.bin'))
        self.assertIn('PASS f411: hang-i2c image', output)

    def test_image_option_refuses_a_100khz_hang_image_and_a_folder_built_for_another_link(self):
        self.write_inventory()
        code, output = self.run_f411('--image', 'i2c_100khz', '--startup-test', 'hang', mode='hang', image='i2c_100khz')
        self.assertEqual(code, 1, output)
        self.assertIn('starts no link: use --image i2c', output)
        self.assertEqual(self.calls, [])
        # A cache configured for another link, or one from before the link option, is refused.
        build = self.f411 / 'build' / 'i2c'
        self.mode, self.image = 'off', 'i2c'
        self.fake_run_step('x', config.Step('build', ['b']), None, False)
        cache = build / 'CMakeCache.txt'
        cache.write_text('DRIVELINK_F411_BENCH_STARTUP:STRING=off\nDRIVELINK_F411_LINK:STRING=i2c_100khz\n',
                         encoding='utf-8')
        self.calls.clear()
        code, output = self.run_f411('--no-build', '--image', 'i2c', image='i2c')
        self.assertEqual(code, 1, output)
        self.assertIn("has DRIVELINK_F411_LINK='i2c_100khz', expected 'i2c'", output)
        cache.write_text('DRIVELINK_F411_BENCH_STARTUP:STRING=off\n', encoding='utf-8')
        code, output = self.run_f411('--no-build', '--image', 'i2c', image='i2c')
        self.assertEqual(code, 1, output)
        self.assertIn('has no link; rebuild the image', output)
        # The stamp names the link: an SPI binary copied in is refused.
        cache.write_text('DRIVELINK_F411_BENCH_STARTUP:STRING=off\nDRIVELINK_F411_LINK:STRING=i2c\n',
                         encoding='utf-8')
        app = build / 'drivelink_f411_app.bin'
        app.with_suffix('.bin.mode').write_text(f'off\n{hashlib.sha256(app.read_bytes()).hexdigest()}\n',
                                                encoding='utf-8')
        code, output = self.run_f411('--no-build', '--image', 'i2c', image='i2c')
        self.assertEqual(code, 1, output)
        self.assertIn('does not match its startup mode stamp', output)

    def test_f411_dry_run_names_the_link(self):
        self.write_inventory()
        with mock.patch.object(runner, 'run_step') as run:
            code, output = self.run_f411('--dry-run', '--image', 'i2c_100khz')
            run.assert_not_called()
        self.assertEqual(code, 0, output)
        build = self.f411 / 'build' / 'i2c-100khz'
        self.assertIn(f'-B {build} -G Ninja', output)
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=off -DDRIVELINK_F411_LINK=i2c_100khz', output)
        self.assertIn(str(build / 'drivelink_f411_app.bin'), output)

    def use_stlink(self, *targets):
        """Route `f411` to a fake programmer whose probes reach `targets`."""
        swd = bench_fw.swd_module()
        from bench.tests.fake_swd import FakeProgrammer
        self.stlink = True
        programmer = FakeProgrammer(*targets)
        self.enterContext(mock.patch.object(swd, 'open_probe', functools.partial(swd.open_probe, run=programmer,
                                                                                 sleep=mock.Mock())))
        # The real memory map: it names the bootloader's sectors.
        (self.f411 / 'memory_map.json').write_bytes(
            (config.ROOT / config.AUX_F411 / 'memory_map.json').read_bytes())
        return programmer

    def targets(self):
        bench_fw.swd_module()
        from bench.tests.fake_swd import FakeTarget
        return FakeTarget('h723', self.H723_UID.hex()), FakeTarget('f411', self.F411_UID.hex())

    def test_stlink_is_the_default_and_writes_what_dfu_writes(self):
        h723, f411 = self.targets()
        self.use_stlink(h723, f411)
        self.write_inventory()
        build = self.f411 / 'build'
        for args, written in (((), {0x08000000: 'boot_spi', 0x0800C000: 'app', 0x08008000: 'record'}),
                              (('--no-record',), {0x08000000: 'boot_spi', 0x0800C000: 'app', 0x08008000: 'no_record'}),
                              (('--app-only',), {0x0800C000: 'app'})):
            with self.subTest(args=args):
                f411.flash.clear()
                f411.resets = 0
                self.calls.clear()
                code, output = self.run_f411(*args)
                self.assertEqual(code, 0, output)
                self.assertEqual(f411.flash, {address: (build / f'drivelink_f411_{name}.bin').read_bytes()
                                              for address, name in written.items()})
                self.assertEqual((f411.resets, f411.erased), (1, []))
                self.assertEqual([step.title for step in self.calls], ['configure', 'build'])  # no DFU step
                self.assertIn('started on ST-Link probe 1', output)
        self.assertEqual((h723.flash, h723.resets, self.connects), ({}, 0, []))
        self.assertFalse(self.f411_lock.exists())

    def test_stlink_erases_the_bootloader_alone(self):
        h723, f411 = self.targets()
        self.use_stlink(f411)
        self.write_inventory()
        code, output = self.run_f411('--erase-bootloader')
        self.assertEqual(code, 0, output)
        self.assertEqual((f411.erased, f411.flash, self.calls), (['[0 1]'], {}, []))
        self.assertIn('aux bootloader erased on ST-Link probe 0', output)

    def test_stlink_refuses_without_the_board_its_lock_or_a_yes_for_a_supply(self):
        h723, f411 = self.targets()
        programmer = self.use_stlink(h723)
        self.write_inventory()
        code, output = self.run_f411()
        self.assertEqual((code, 'no ST-Link reaches board' in output), (1, True), output)
        programmer.targets = [f411]
        lock = bench_fw.bench_lock_module()
        with lock.BenchLock(lock.board_lock_path('h723')) as held:
            held.path.write_text(held.path.read_text(encoding='utf-8').replace(held._host, 'elsewhere'),
                                 encoding='utf-8')
            code, output = self.run_f411()
            self.assertEqual((code, 'held by' in output), (1, True), output)
            held.path.unlink()
        text = self.inventory.read_text(encoding='utf-8')
        self.inventory.write_text(text.replace('driver_supply = false', 'driver_supply = true'), encoding='utf-8')
        code, output = self.run_f411()
        self.assertEqual((code, '--allow-powered' in output), (1, True), output)
        self.assertEqual(f411.flash, {})
        self.assertEqual(self.run_f411('--allow-powered')[0], 0)
        self.assertEqual(f411.resets, 1)
        self.write_inventory(f411_entry=False)
        code, output = self.run_f411()
        self.assertEqual((code, 'no f411 entry' in output), (1, True), output)

    def test_the_dfu_options_need_dfu(self):
        self.write_inventory()
        self.stlink = True
        for args, message in ((('--serial', '0A0B0C0D0E0F'), 'pass --dfu'), (('--port', 'USB1'), 'pass --dfu'),
                              (('--dfu', '--allow-powered'), 'is for ST-Link')):
            with self.subTest(args=args):
                code, output = self.run_f411(*args)
                self.assertEqual((code, message in output, self.calls), (1, True, []), output)

    def test_stlink_dry_run_shows_the_writes_and_runs_nothing(self):
        programmer = self.use_stlink(*self.targets())
        self.write_inventory()
        code, output = self.run_f411('--dry-run', '--image', 'i2c')
        self.assertEqual((code, programmer.calls, self.calls), (0, [], []), output)
        self.assertIn('find the probe whose chip is an STM32F411', output)
        self.assertIn(f"write and verify {self.f411 / 'build' / 'i2c' / 'drivelink_f411_app.bin'} at 0x0800C000", output)
        self.assertNotIn('-l usb', output)

    def test_the_record_matches_the_bootloaders_encoding(self):
        # The same bytes as aux_controller/test/native/tests/test_bootloader.cpp's golden record.
        record = bench_fw.f411_record(bytes(range(256)) * 4)
        self.assertEqual(record.hex(), '444c49520100000000040000785b0751fc2c53dc14a4ce3d800e69ef9ce1009eb327ccf458'
                                       'afe09c242c26c959732dce')
        self.assertEqual(len(record), bench_fw.F411_RECORD_BYTES)

    def test_no_record_and_app_only_leave_the_bootloader_holding(self):
        self.write_inventory()
        build = self.f411 / 'build'
        code, output = self.run_f411('--no-record')
        self.assertEqual(code, 0, output)
        argv = self.calls[-1].argv
        writes = [(argv[i + 1], argv[i + 2]) for i, arg in enumerate(argv) if arg == '-w']
        self.assertEqual(writes, [(str(build / 'drivelink_f411_boot_spi.bin'), '0x08000000'),
                                  (str(build / 'drivelink_f411_no_record.bin'), '0x08008000'),
                                  (str(build / 'drivelink_f411_app.bin'), '0x0800C000')])
        self.assertEqual((build / 'drivelink_f411_no_record.bin').read_bytes(), b'\xff' * 48)
        self.assertEqual(argv[-2:], ['-s', '0x08000000'])
        self.assertIn('with its bootloader and no record', output)

        self.calls.clear()
        code, output = self.run_f411('--app-only')
        self.assertEqual(code, 0, output)
        argv = self.calls[-1].argv
        self.assertEqual(argv[4:], ['-w', str(build / 'drivelink_f411_app.bin'), '0x0800C000', '-v',
                                    '-s', '0x08000000'])
        self.assertIn('image written alone', output)

        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            bench_fw.main(['f411', '--no-record', '--app-only'])

    def test_a_missing_or_oversized_bootloader_is_refused(self):
        self.write_inventory()
        self.mode, self.image = 'off', 'spi'
        self.fake_run_step('x', config.Step('build', ['b']), None, False)
        boot = self.f411 / 'build' / 'drivelink_f411_boot_spi.bin'
        boot.write_bytes(b'\x00' * 40000)
        code, output = self.run_f411('--no-build')
        self.assertEqual(code, 1, output)
        self.assertIn('F411 bootloader binary', output)
        self.assertIn('exceeds slot limit 32768', output)
        boot.unlink()
        # The app alone needs no bootloader in the folder; the others refuse it missing.
        self.assertEqual(self.run_f411('--no-build', '--app-only')[0], 0)
        code, output = self.run_f411('--no-build')
        self.assertEqual((code, 'missing F411 bootloader binary' in output), (1, True), output)

    def test_no_build_checks_the_cache_and_the_image_stamp(self):
        self.write_inventory()
        code, output = self.run_f411('--no-build')
        self.assertEqual(code, 1, output)
        self.assertIn('missing F411 build cache', output)
        self.mode = 'off'
        self.fake_run_step('x', config.Step('build', ['b']), None, False)
        app = self.f411 / 'build' / 'drivelink_f411_app.bin'
        app.write_bytes(b'\x02' * 1024)
        self.calls.clear()
        code, output = self.run_f411('--no-build')
        self.assertEqual(code, 1, output)
        self.assertIn('does not match its startup mode stamp', output)
        code, output = self.run_f411('--no-build', '--startup-test', 'hang')
        self.assertEqual((code, 'missing F411 build cache' in output), (1, True), output)
        self.assertEqual(self.calls, [])


class FixtureFlashTest(unittest.TestCase):
    def setUp(self):
        self.root = temp_root(self)
        self.fix_dir = self.root / 'fixture'
        self.fix_dir.mkdir()
        for name, value in [('FIXTURE_DIR', self.fix_dir), ('OUT', self.root / 'logs')]:
            patch = mock.patch.object(bench_fw, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.fix_lock = self.root / 'hil' / 'fixture.lock'
        self.bench_lock = self.root / 'hil' / 'bench.lock'
        environ = mock.patch.dict('os.environ', {
            'DRIVELINK_FIXTURE_LOCK': str(self.fix_lock),
            'DRIVELINK_BENCH_LOCK': str(self.bench_lock),
        })
        environ.start()
        self.addCleanup(environ.stop)
        self.lock = bench_fw.bench_lock_module()

    def run_fixture(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = bench_fw.main(['fixture', *args])
        return rc, out.getvalue()

    @staticmethod
    def fixture_uf2():
        return bin_to_uf2(struct.pack('<5I', 0xFFFFDED3, 0x10210142, 0x000001FF, 0, 0xAB123579))

    def test_requires_one_flash_identity(self):
        self.assertEqual(self.run_fixture('--dry-run')[0], 1)
        self.assertEqual(self.run_fixture('--dry-run', '--serial', '4BDA4C051B115DBB',
                                          '--expected-board-id', '0' * 16)[0], 1)

    def test_dry_run_and_build_only_emit_expected_commands(self):
        picotool = self.root / 'picotool'
        picotool.touch()
        rc, msg = self.run_fixture('--serial', '4BDA4C051B115DBB', '--dry-run', '--picotool', str(picotool))
        self.assertEqual(rc, 0)
        self.assertIn('fixture.lock', msg)
        self.assertIn(str(picotool), msg)
        self.assertIn('--ser 4BDA4C051B115DBB', msg)

        calls = []

        def fake_run_step(_name, step, _log, verbose=False):
            calls.append(step)
            if step.title == 'build':
                bdir = self.fix_dir / 'build'
                bdir.mkdir(parents=True, exist_ok=True)
                (bdir / 'drivelink_fixture.uf2').write_bytes(self.fixture_uf2())

        with mock.patch.object(toolchains, 'pico_sdk_env', return_value={'PATH': '', 'PICO_SDK_PATH': '/sdk'}), \
                mock.patch.object(runner, 'run_step', side_effect=fake_run_step):
            rc, msg = self.run_fixture('--build-only')
        self.assertEqual(rc, 0)
        self.assertEqual([s.title for s in calls], ['configure', 'build'])
        self.assertIn('PASS fixture: built', msg)

    def test_via_port_flashes_under_fixture_lock_independent_of_bench_lock(self):
        bdir = self.fix_dir / 'build'
        bdir.mkdir(parents=True)
        uf2 = bdir / 'drivelink_fixture.uf2'
        uf2.write_bytes(self.fixture_uf2())

        fake_client = mock.MagicMock()
        fake_client.__enter__.return_value = fake_client
        fake_client.hello.return_value = mock.MagicMock(board_id='4bda4c051b115dbb', fw_version='0.3.2')

        fake_fix_mod = mock.MagicMock()
        fake_fix_mod.FixtureClient.return_value = fake_client

        seen_locks = []
        calls = []

        def fake_run_step(_name, step, _log, verbose=False):
            calls.append(step)
            seen_locks.append(self.lock.read_lock(self.fix_lock))

        probe_ok = mock.Mock(returncode=0, stdout='Program Information\n')
        # Main bench lock held concurrently must not block fixture flashing.
        with self.lock.BenchLock(self.bench_lock, command='hil.py run'), \
                mock.patch.object(bench_fw, 'find_picotool', return_value='picotool.exe'), \
                mock.patch.object(bench_fw, 'fixture_module', return_value=fake_fix_mod), \
                mock.patch.object(bench_fw.subprocess, 'run', return_value=probe_ok), \
                mock.patch.object(runner, 'run_step', side_effect=fake_run_step):
            rc, msg = self.run_fixture('--no-build', '--via-port', 'COM9',
                                       '--serial', '4BDA4C051B115DBB',
                                       '--expected-board-id', '4bda4c051b115dbb')
        self.assertEqual(rc, 0)
        self.assertIn('PASS fixture: flashed', msg)
        fake_client.hello.assert_called_once_with(expected_board_id='4bda4c051b115dbb')
        fake_client.reboot_to_bootsel.assert_called_once_with()
        self.assertEqual(calls[0].argv, ['picotool.exe', 'load', '-u', '-v', '-x', '--ser', '4BDA4C051B115DBB', str(uf2)])
        self.assertEqual(seen_locks[0].command, 'bench_fw.py fixture')
        self.assertFalse(self.fix_lock.exists())


class CmakeBuildStepsTest(unittest.TestCase):
    """The shared configure and build steps of the fixture and STM32 targets (code duplication X4, code_duplication/D-44)."""

    def steps(self, make):
        with mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'pico_sdk_env', return_value={'PICO_SDK_PATH': '/sdk'}), \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value={'PATH': '/arm'}):
            return make()

    def test_fixture_configures_with_ninja_and_builds(self):
        base = Path('/repo/fixture')
        configure, build = self.steps(lambda: bench_fw.fixture_build_steps(base))
        self.assertEqual((configure.title, build.title), ('configure', 'build'))
        self.assertEqual(configure.argv, ['cmake', '-S', base.as_posix(), '-B', (base / 'build').as_posix(), '-G', 'Ninja'])
        self.assertEqual(build.argv, ['cmake', '--build', (base / 'build').as_posix()])
        for step in (configure, build):
            self.assertEqual(step.cwd, base)
            self.assertEqual(step.env, {'PICO_SDK_PATH': '/sdk'})
            self.assertTrue(step.warning_free)
            self.assertEqual(step.kind, 'build')

    def test_stm32_adds_the_toolchain_and_its_startup_option(self):
        base = Path('/repo/target')
        configure, build = self.steps(lambda: bench_fw.stm32_build_steps(base, 'DRIVELINK_X_STARTUP', 'hang'))
        build_dir = (base / 'build' / 'startup-hang').as_posix()
        toolchain = (config.ROOT / 'firmware/platforms/stm32/cmake/arm-none-eabi.cmake').as_posix()
        self.assertEqual(configure.argv, ['cmake', '-S', base.as_posix(), '-B', build_dir, '-G', 'Ninja',
                                          f'-DCMAKE_TOOLCHAIN_FILE={toolchain}', '-DDRIVELINK_X_STARTUP=hang'])
        self.assertEqual(build.argv, ['cmake', '--build', build_dir])
        self.assertEqual(configure.env, {'PATH': '/arm'})

    def test_windows_names_the_qt_ninja(self):
        base = Path('/repo/fixture')
        with mock.patch.object(config, 'WINDOWS', True), \
                mock.patch.object(toolchains, 'pico_sdk_env', return_value={}), \
                mock.patch.object(bench_fw.workspace, 'qt_cmake', return_value=Path('/qt/cmake')), \
                mock.patch.object(bench_fw.workspace, 'qt_ninja', return_value=Path('/qt/ninja')):
            configure, build = bench_fw.fixture_build_steps(base)
        self.assertEqual(configure.argv[0], '/qt/cmake')
        self.assertEqual(configure.argv[-1], '-DCMAKE_MAKE_PROGRAM=/qt/ninja')
        self.assertEqual(build.argv[0], '/qt/cmake')


if __name__ == '__main__':
    unittest.main()
