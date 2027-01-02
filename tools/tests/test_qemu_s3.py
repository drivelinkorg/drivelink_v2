"""tools/qemu_s3.py without QEMU: the flash image, the pin, the command line, and runs against a stand-in for it."""
import contextlib
import dataclasses
import hashlib
import io
import json
import os
from pathlib import Path
import re
import signal
import socket
import sys
import types
import unittest
import zipfile
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from emulator_case import EmulatorRuns, PinnedProgram, ScratchFolder, help_text
import pinned_download
import qemu_s3

LINUX = sys.platform == 'linux'
PARTS = {'0x0': ('bootloader.bin', b'B' * 0x5000), '0x8000': ('partition-table.bin', b'T' * 0xC00),
         '0xf000': ('ota_data_initial.bin', b'\xff' * 0x2000), '0x20000': ('app.bin', b'A' * 0x12345)}

# Answers on the port or the terminal it was given, like QEMU with a device that has booted, and writes down its PID.
QEMU = '''
import os, re, signal, socket, sys, time, tty
with open({pids!r}, 'a') as pids:
    pids.write(f'{{os.getpid()}}\\n')
if {ignores_term}:
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
if {ends}:
    sys.exit('no such machine')
serial = sys.argv[sys.argv.index('-serial') + 1]
if serial == 'pty':
    main, sub = os.openpty()
    print(f'char device redirected to {{os.ttyname(sub)}} (label serial0)', flush=True)
else:
    port = int(re.fullmatch(r'tcp:127\\.0\\.0\\.1:(\\d+),server,nowait', serial)[1])
    server = socket.socket()
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(('127.0.0.1', port))
    server.listen()
time.sleep(60)
'''
# `drivelink-cli --endpoint <endpoint> --json info`: a device answers when something listens there.
CLI = '''
import os, socket, sys
kind, _, place = sys.argv[2].partition('://')
try:
    if kind == 'tcp':
        host, port = place.split(':')
        socket.create_connection((host, int(port)), 5).close()
    else:
        os.close(os.open(place, os.O_RDWR | os.O_NOCTTY))
except OSError as error:
    sys.exit(f'open: {error}')
'''
# A program that has to be killed.
STUBBORN = '''
import signal, time
signal.signal(signal.SIGTERM, signal.SIG_IGN)
print('ready', flush=True)
time.sleep(60)
'''


class Folder(ScratchFolder):
    def image(self, name='release', parts=None, size='4MB', file='flash_args.json'):
        folder = self.root / name
        folder.mkdir(exist_ok=True)
        parts = PARTS if parts is None else parts
        for path, data in parts.values():
            (folder / path).parent.mkdir(exist_ok=True)
            (folder / path).write_bytes(data)
        (folder / file).write_text(json.dumps({
            'flash_settings': {'flash_size': size}, 'flash_files': {offset: path for offset, (path, _) in parts.items()}}))
        return folder


class ImageTest(Folder):
    def flash(self, **options):
        return qemu_s3.flash_image(qemu_s3.read_image('release', self.image(**options)))

    def test_every_part_is_at_its_offset_and_the_rest_is_erased(self):
        flash = self.flash()
        self.assertEqual(len(flash), 4 << 20)
        rest = bytearray(flash)
        for offset, (_, data) in PARTS.items():
            start = int(offset, 0)
            self.assertEqual(flash[start:start + len(data)], data)
            rest[start:start + len(data)] = b'\xff' * len(data)
        self.assertEqual(rest, b'\xff' * len(flash))

    def test_a_package_and_a_build_folder_give_the_same_flash(self):
        built = {offset: (f'sub/{path}', data) for offset, (path, data) in PARTS.items()}
        self.assertEqual(self.flash(), qemu_s3.flash_image(qemu_s3.read_image(
            'bench', self.image('bench', built, file='flasher_args.json'))))

    def test_the_app_is_the_last_part_whatever_the_order(self):
        image = qemu_s3.read_image('release', self.image(parts=dict(reversed(PARTS.items()))))
        self.assertEqual(image.app.name, 'app.bin')

    def test_parts_that_overlap_or_do_not_fit_are_refused(self):
        with self.assertRaisesRegex(qemu_s3.Missing, r'partition-table\.bin at 0x8000 overlaps bootloader\.bin, which ends at 0x8001'):
            self.flash(parts={**PARTS, '0x0': ('bootloader.bin', b'B' * 0x8001)})
        with self.assertRaisesRegex(qemu_s3.Missing, r'app\.bin at 0x3fffff ends at 0x400001, outside the flash of 0x400000 bytes'):
            self.flash(parts={'0x3fffff': ('app.bin', b'AA')})
        self.assertEqual(self.flash(parts={'0x3fffff': ('app.bin', b'A')})[-2:], b'\xffA')
        self.assertEqual(self.flash(parts={'0x0': ('a', b'AA'), '0x2': ('b', b'B')})[:4], b'AAB\xff')

    def test_another_flash_size_and_a_broken_list_are_refused(self):
        with self.assertRaisesRegex(qemu_s3.Missing, 'expected the parts of a 4MB flash, found 4 for 16MB'):
            self.flash(size='16MB')
        with self.assertRaisesRegex(qemu_s3.Missing, 'found 0 for 4MB'):
            self.flash(parts={})
        folder = self.image()
        (folder / 'flash_args.json').write_text('[]')
        with self.assertRaisesRegex(qemu_s3.Missing, 'not a list of flash parts'):
            qemu_s3.read_image('release', folder)

    def test_a_missing_image_or_part_names_the_check_that_builds_it(self):
        for name, check in (('release', 'fw-s3-package'), ('bench', 'fw-s3-bench')):
            with self.assertRaisesRegex(qemu_s3.Missing, f'--only {check} --force'):
                qemu_s3.read_image(name, self.root / 'none')
        folder = self.image()
        (folder / 'app.bin').unlink()
        with self.assertRaisesRegex(qemu_s3.Missing, r'app\.bin'):
            qemu_s3.flash_image(qemu_s3.read_image('release', folder))

    def test_the_newest_package_of_the_generic_image_is_the_default(self):
        self.assertEqual(qemu_s3.newest_package(self.root), self.root)    # which read_image then refuses
        for age, name in enumerate(('0.3.2+gbbbbbbb-esp32s3', '0.3.2+gaaaaaaa-esp32s3', '0.3.2+gccccccc-esp32s3-r8-xip')):
            folder = self.image(f'drivelink-firmware-{name}')
            os.utime(folder / 'flash_args.json', (1000 + age, 1000 + age))
        self.assertEqual(qemu_s3.newest_package(self.root).name, 'drivelink-firmware-0.3.2+gaaaaaaa-esp32s3')


class OlderImageTest(Folder):
    """The released firmware with an older core version."""

    def download(self, sha256=None):
        package = self.root / 'release.zip'
        with zipfile.ZipFile(package, 'w') as archive:
            archive.writestr('flash_args.json', json.dumps({'flash_settings': {'flash_size': '16MB'}, 'flash_files': {'0x20000': 'app.bin'}}))
            archive.writestr('app.bin', b'old')
        pins = self.root / 'pins.json'
        pins.write_text(json.dumps({'version': '0.1', 'flash_mb': 16, 'url': 'https://example.test/a.zip',
                                    'sha256': sha256 or hashlib.sha256(package.read_bytes()).hexdigest()}))
        with mock.patch.object(qemu_s3, 'OLDER_PINS', pins), contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.object(pinned_download, 'download',
                                  side_effect=lambda _url, target: target.write_bytes(package.read_bytes())) as download:
            return qemu_s3.older_image(self.root), download.call_count

    def test_it_is_downloaded_once_and_has_its_own_flash_size(self):
        image, downloads = self.download()
        self.assertEqual(downloads, 1)
        self.assertEqual(image.app, self.root / '.cache/drivelink/older-firmware/0.1/app.bin')
        flash = qemu_s3.flash_image(image)
        self.assertEqual((len(flash), flash[0x20000:0x20004]), (16 << 20, b'old\xff'))
        self.assertEqual(self.download()[1], 0)

    def test_another_hash_is_refused(self):
        with self.assertRaisesRegex(pinned_download.DownloadError, 'not the one in tools/qemu_s3_older.json'):
            self.download('0' * 64)

    def test_the_pin_names_one_of_our_releases(self):
        pin = json.loads(qemu_s3.OLDER_PINS.read_text(encoding='utf-8'))
        self.assertEqual(pin['url'], f'https://github.com/drivelinkorg/drivelink_v2/releases/download/v{pin["version"]}/'
                                     f'drivelink-firmware-{pin["version"]}.zip')
        self.assertRegex(pin['sha256'], r'\A[0-9a-f]{64}\Z')


class ProgramTest(PinnedProgram, Folder):
    runner, archive, cache = qemu_s3, 'qemu/bin/qemu-system-xtensa', 'qemu-xtensa'

    def check_system(self, system='Linux', machine='x86_64', pyserial=True, lacking=()):
        def load(library):
            if library in lacking:
                raise OSError(f'{library}: cannot open shared object file')
        output = io.StringIO()
        with mock.patch.object(qemu_s3.platform, 'system', return_value=system), \
                mock.patch.object(qemu_s3.platform, 'machine', return_value=machine), \
                mock.patch.dict(sys.modules, {'serial': types.ModuleType('serial') if pyserial else None}), mock.patch.object(qemu_s3.ctypes, 'CDLL', side_effect=load), \
                contextlib.redirect_stderr(output):
            return qemu_s3.main(['--check']), output.getvalue()

    def test_the_check_names_what_this_system_lacks(self):
        self.assertEqual(self.check_system(), (0, ''))
        for system, machine in (('Windows', 'AMD64'), ('Linux', 'aarch64')):
            code, output = self.check_system(system, machine)
            self.assertEqual(code, 2)
            self.assertIn(f'not {system} on {machine}', output)
        code, output = self.check_system(pyserial=False)
        self.assertEqual(code, 2)
        self.assertIn('has no pyserial: sudo apt-get install python3-serial', output)
        code, output = self.check_system(lacking=('libslirp.so.0', 'libSDL2-2.0.so.0'))
        self.assertEqual(code, 2)
        self.assertIn('QEMU needs libSDL2-2.0.so.0, libslirp.so.0: sudo apt-get install libsdl2-2.0-0 libslirp0', output)

    def test_the_pin_names_one_release(self):
        pin = json.loads(qemu_s3.PINS.read_text(encoding='utf-8'))
        self.assertRegex(pin['url'], r'\Ahttps://github\.com/espressif/qemu/releases/download/esp-develop-[\d.]+-\d{8}/'
                         rf'qemu-xtensa-softmmu-{re.escape(pin["version"])}-x86_64-linux-gnu\.tar\.xz\Z')
        self.assertRegex(pin['sha256'], r'\A[0-9a-f]{64}\Z')

    def check(self, *results):
        answers = [result if isinstance(result, OSError) else
                   types.SimpleNamespace(returncode=result[0], stdout=result[1], stderr=result[2]) for result in results]
        with mock.patch.object(qemu_s3.subprocess, 'run', side_effect=answers):
            qemu_s3.check_program(Path('/q/qemu'))

    def test_missing_libraries_are_named_with_their_packages(self):
        self.check((0, 'QEMU emulator version 9.2.2', ''))
        ldd = '\tlibslirp.so.0 => not found\n\tlibnew.so.1 => not found\n\tlibz.so.1 => /lib/libz.so.1 (0x1)\n'
        with self.assertRaisesRegex(qemu_s3.Missing, r'without libslirp\.so\.0, libnew\.so\.1: sudo apt-get install libslirp0$'):
            self.check((127, '', 'error while loading shared libraries'), (0, ldd, ''))
        with self.assertRaisesRegex(qemu_s3.Missing, 'does not start: Illegal instruction'):
            self.check((132, '', 'Illegal instruction\n'), (0, '', ''))
        with self.assertRaisesRegex(qemu_s3.Missing, 'does not start: it ended with -4$'):     # a signal says nothing
            self.check((-4, '', ''), (0, '', ''))
        with self.assertRaisesRegex(qemu_s3.Missing, 'does not start: it ended with -11$'):
            self.check((-11, '', ''), FileNotFoundError('ldd'))

    def test_the_command_line_is_the_one_of_the_trial(self):
        self.assertEqual(' '.join(qemu_s3.command_line(Path('q'), 'flash.bin', 'tcp:127.0.0.1:5555,server,nowait')),
                         'q -display none -monitor none -machine esp32s3 -m 8M '
                         '-global driver=ssi_psram,property=is_octal,value=true '
                         '-drive file=flash.bin,if=mtd,format=raw -serial tcp:127.0.0.1:5555,server,nowait')

    def test_a_start_in_the_loader_has_its_own_efuses_in_a_file(self):
        fuses = self.root / 'fuses.bin'
        self.assertEqual(' '.join(qemu_s3.loader_options(fuses)),
                         f'-global driver=esp32s3.gpio,property=strap_mode,value=0x00 -drive file={fuses},if=none,format=raw,id=efuse '
                         '-global driver=nvram.esp32s3.efuse,property=drive,value=efuse')
        content = fuses.read_bytes()
        self.assertEqual((len(content), {at: value for at, value in enumerate(content) if value}), (1024, {16: 0x10, 19: 0x80}))


class TestsTest(unittest.TestCase):
    """The table of the smoke tests."""

    def test_the_arguments_of_each_script(self):
        images = {name: qemu_s3.Image(name, Path(name), ((0x20000, f'{name}-app.bin'),)) for name in ('release', 'bench', 'older')}
        found = {test.name: (test.script, test.image, test.link, test.arguments(Path('cli'), 'device', images)) for test in qemu_s3.TESTS}
        found = {name: (*rest, [str(word) if word == Path('cli') else word for word in words]) for name, (*rest, words) in found.items()}
        self.assertEqual(found, {
            'hardware': ('host/test/hardware_smoke.py', 'release', 'tcp', ['--cli', 'cli', '--port', 'device']),
            'capture': ('host/test/capture_smoke.py', 'release', 'tcp', ['--cli', 'cli', '--endpoint', 'device', '--expect-psram']),
            'ota': ('host/test/ota_smoke.py', 'release', 'tcp', ['--cli', 'cli', '--endpoint', 'device', '--baseline',
                                                               'release-app.bin', '--candidate', 'bench-app.bin']),
            'safe-mode': ('firmware/test/uart_comm/smoke_core_firmware.py', 'bench', 'pty', ['--port', 'device', '--safe-mode']),
            'older': ('host/test/older_core_smoke.py', 'older', 'tcp', ['--cli', 'cli', '--endpoint', 'device', '--candidate', 'release-app.bin']),
            **{f'cable-{case}': ('host/test/cable_qemu_smoke.py', image, 'own',
                                 [case, '--cli', Path('drivelink-cli-test'), '--package', Path('release.zip')])
               for case, image in (('blank', 'blank'), ('parts', 'release'), ('settings', 'bench'), ('erase', 'release'))},
        })

    def test_no_bench_setting_reaches_a_smoke_test(self):
        with mock.patch.dict(os.environ, {'DRIVELINK_HIL_LAYOUT_RECOVERY': 'x', 'DRIVELINK_HIL_OWNER': 'y', 'KEPT': 'z'}):
            env = qemu_s3.smoke_env(Path('out'))
        self.assertEqual({name: value for name, value in env.items() if name.startswith('DRIVELINK_HIL_')},
                         {'DRIVELINK_HIL_CLI_LOG': str(Path('out/cli.jsonl'))})
        self.assertEqual(env['KEPT'], 'z')


@unittest.skipUnless(LINUX, 'the runner starts programs on Linux only')
class RunTest(EmulatorRuns, Folder):
    """Whole runs of main() with stand-ins for QEMU, the CLI and the smoke tests."""

    def setUp(self):
        super().setUp()
        self.pids, self.out = self.root / 'pids', self.root / 'out'
        self.images = [f'--{name}={self.image(name)}' for name in ('release', 'bench')]
        self.cli = self.script('cli', CLI)
        self.qemu()

    def qemu(self, ends=False, ignores_term=False):
        self.program = self.script('qemu', QEMU.format(pids=str(self.pids), ends=ends, ignores_term=ignores_term))

    def smokes(self, **scripts):
        """One test for each stand-in script; its name with an underscore for a hyphen."""
        return tuple(qemu_s3.Test(name.replace('_', '-'), str(self.script(f'{name}.py', text)), 'release',
                                  'pty' if name.startswith('pty') else 'tcp', 30,
                                  lambda cli, device, images: [cli, device, images['bench'].app])
                     for name, text in scripts.items())

    def patches(self, tests):
        stack = contextlib.ExitStack()
        for name, value in (('TESTS', tests), ('program', lambda: self.program), ('check_program', lambda _qemu: None),
                            ('check_system', lambda: None)):
            stack.enter_context(mock.patch.object(qemu_s3, name, value))
        for number in qemu_s3.SIGNALS:
            stack.callback(signal.signal, number, signal.getsignal(number))
        return stack

    def run_main(self, tests, *options):
        output = io.StringIO()
        with self.patches(tests), contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = qemu_s3.main(['--cli', str(self.cli), '--out', str(self.out), *self.images, *options])
        return code, output.getvalue()

    def test_each_test_has_a_device_of_its_own_and_a_pass_keeps_nothing(self):
        note = f'''
            import os, sys
            assert os.environ['DRIVELINK_HIL_CLI_LOG'].endswith('cli.jsonl')
            open({str(self.root)!r} + '/' + os.path.basename(sys.argv[0]) + '.seen', 'w').write(sys.argv[2])
        '''
        code, output = self.run_main(self.smokes(one=note, two=note, pty_three=note), '--jobs', '3')
        self.assertEqual(code, 0, output)
        self.assertEqual(sorted(re.findall(r'^pass  (\S+) +\S+\.py +[\d.]+ s$', output, re.MULTILINE)), ['one', 'pty-three', 'two'])
        self.assertIn('3 of 3 tests passed', output)
        seen = {path.name: path.read_text() for path in self.root.glob('*.seen')}
        self.assertEqual(len(set(seen.values())), 3)
        self.assertRegex(seen['one.py.seen'], r'\Atcp://127\.0\.0\.1:\d+\Z')
        self.assertRegex(seen['pty_three.py.seen'], r'\A/dev/')
        self.assertEqual(list(self.out.iterdir()), [])
        self.assert_nothing_is_left(3)

    def test_a_test_can_start_qemu_itself_on_an_erased_flash(self):
        script = '''
            import json, subprocess, sys
            options = dict(zip(sys.argv[4::2], sys.argv[5::2]))
            assert sys.argv[1:3] == ['case', '--package'], sys.argv
            assert open(options['--flash'], 'rb').read() == bytes([255]) * (4 << 20)
            words = json.loads(options['--qemu'])
            assert words[-1] == f'tcp:127.0.0.1:{options["--port"]},server,nowait' and '0x00' in json.loads(options['--loader'])[1]
            subprocess.Popen(words)     # and leaves it behind
        '''
        package = self.root / 'release.zip'
        tests = (qemu_s3.Test('own', str(self.script('own.py', script)), 'blank', 'own', 30,
                              lambda cli, device, images: ['case', '--package', images['release'].package]),)
        code, output = self.run_main(tests)
        self.assertEqual(code, 2)
        self.assertIn('release.zip not found: the cable tests need the zip', output)
        package.write_bytes(b'zip')
        code, output = self.run_main(tests)
        self.assertEqual(code, 0, output)

    def test_a_failure_is_not_repeated_keeps_its_files_and_the_others_still_run(self):
        count = self.root / 'count'
        bad = f'''
            import os, sys
            open({str(count)!r}, 'a').write('x')
            open(os.environ['DRIVELINK_HIL_CLI_LOG'], 'w').write('a call')
            print('step 1')
            sys.exit('AssertionError: the board said no')
        '''
        code, output = self.run_main(self.smokes(bad=bad, good='print(1)'), '--jobs', '1')
        self.assertEqual(code, 1)
        self.assertRegex(output, r'(?m)^FAIL  bad +bad\.py +[\d.]+ s  AssertionError: the board said no$')
        self.assertRegex(output, r'(?m)^pass  good ')
        self.assertIn('1 of 2 tests passed; failed: bad', output)
        self.assertEqual(count.read_text(), 'x')
        self.assertEqual(sorted(path.name for path in (self.out / 'bad').iterdir()), ['cli.jsonl', 'output.txt', 'qemu.txt'])
        self.assertEqual((self.out / 'bad/output.txt').read_text(), 'step 1\nAssertionError: the board said no\n')
        self.assertFalse((self.out / 'good').exists())
        self.assert_nothing_is_left(2)

    def test_a_test_over_its_limit_fails_and_its_own_programs_end_too(self):
        hangs = f'''
            import subprocess, sys, time
            child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])
            open({str(self.pids)!r}, 'a').write(f'{{child.pid}}\\n')
            print('waiting', flush=True)
            time.sleep(60)
        '''
        tests = tuple(dataclasses.replace(test, limit_s=1) for test in self.smokes(hangs=hangs))
        code, output = self.run_main(tests)
        self.assertEqual(code, 1)
        self.assertRegex(output, r'(?m)^FAIL  hangs .* s  over its limit of 1 s$')
        self.assertIn('waiting', (self.out / 'hangs/output.txt').read_text())
        self.assert_nothing_is_left(2)

    def test_no_program_outlives_the_test_that_started_it(self):
        child = self.script('child', STUBBORN)
        for ends in ('', 'sys.exit("AssertionError")', 'time.sleep(60)'):   # it passes, it fails, it is over its limit
            with self.subTest(ends):
                self.pids.unlink(missing_ok=True)
                leaves = f'''
                    import subprocess, sys, time
                    child = subprocess.Popen([{str(child)!r}], stdout=subprocess.PIPE)
                    child.stdout.readline()
                    open({str(self.pids)!r}, 'a').write(f'{{child.pid}}\\n')
                    {ends}
                '''
                tests = tuple(dataclasses.replace(test, limit_s=2) for test in self.smokes(leaves=leaves))
                with mock.patch.object(qemu_s3, 'STOP_LIMIT_S', .3):
                    code, output = self.run_main(tests)
                self.assertEqual(code, 1 if ends else 0, output)
                self.assert_nothing_is_left(2)

    def test_a_qemu_that_ends_or_never_answers_fails_the_test(self):
        self.qemu(ends=True)
        for name in ('tcp', 'pty'):
            code, output = self.run_main(self.smokes(**{name: 'print(1)'}))
            self.assertEqual(code, 1)
            self.assertRegex(output, rf'(?m)^FAIL  {name} .*: no such machine$')
        self.qemu()
        self.cli = self.script('cli', 'import sys; sys.exit("no answer")')
        with mock.patch.object(qemu_s3, 'BOOT_LIMIT_S', 1):
            code, output = self.run_main(self.smokes(tcp='print(1)'))
        self.assertEqual(code, 1)
        self.assertRegex(output, r'(?m)^FAIL  tcp .* s  the device did not answer within 1 s: no answer$')
        self.assert_nothing_is_left(3)

    def test_a_qemu_that_ignores_the_request_to_end_is_killed(self):
        self.qemu(ignores_term=True)
        with mock.patch.object(qemu_s3, 'STOP_LIMIT_S', .3):
            code, output = self.run_main(self.smokes(one='print(1)'))
        self.assertEqual(code, 0, output)
        self.assert_nothing_is_left(1)

    def test_an_interrupted_run_leaves_no_program(self):
        started = self.root / 'started'
        hangs = f'import time; open({str(started)!r}, "w").close(); time.sleep(60)'
        self.qemu(ignores_term=True)
        for number, times in ((signal.SIGINT, 1), (signal.SIGTERM, 1), (signal.SIGINT, 4)):
            with self.subTest(number, times=times):
                with mock.patch.object(qemu_s3, 'STOP_LIMIT_S', 1):
                    self.assert_a_signal_ends_it(
                        lambda: self.run_main(self.smokes(hangs=hangs, later='print(1)'), '--jobs', '1'), started, number, times)

    def test_only_chooses_the_tests(self):
        tests = self.smokes(one='print(1)', two='print(1)', three='print(1)')
        code, output = self.run_main(tests, '--only', 'three', 'one')
        self.assertEqual((code, sorted(re.findall(r'^pass  (\S+)', output, re.MULTILINE))), (0, ['one', 'three']))
        with self.assertRaises(SystemExit):
            self.run_main(tests, '--only', 'four')
        with self.assertRaises(SystemExit):
            self.run_main(tests, '--jobs', '0')
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            qemu_s3.main([])        # no --cli

    def test_what_is_missing_ends_the_run_before_any_test(self):
        self.cli = self.root / 'none'
        code, output = self.run_main(self.smokes(one='print(1)'))
        self.assertEqual(code, 2)
        self.assertIn('build drivelink-cli first', output)
        self.assertFalse(self.pids.exists())

    def test_the_reserved_port_is_free_for_qemu_alone(self):
        with qemu_s3.reserved_port() as port, qemu_s3.reserved_port() as other, socket.socket() as server:
            self.assertNotEqual(port, other)
            with socket.socket() as plain, self.assertRaises(OSError):
                plain.bind(('127.0.0.1', port))
            server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            server.bind(('127.0.0.1', port))
            server.listen()
            socket.create_connection(('127.0.0.1', port), 5).close()


class HelpTest(unittest.TestCase):
    def test_the_program_starts_on_every_system(self):
        text = help_text(qemu_s3)
        for test in qemu_s3.TESTS:
            self.assertIn(test.script, text)


if __name__ == '__main__':
    unittest.main()
