#!/usr/bin/env python3
"""Build and flash bench, debug or normal firmware on the bare board (never validation).

Run from any directory. Full command output goes to build/bench_fw/<mode>-<image>.log
(build/bench_fw/<mode>.log for hil-app, h723, f411 and fixture). The ESP32-S3 modes build
the image named by --image (generic, r8-xip or r2-xip; default r8-xip).
After bench or debug checks, always run `python tools/bench_fw.py normal` from the repo
root to restore normal firmware. --port defaults to auto: the board's protocol UART
from bench.local.toml (tools/bench_port.py).
"""
import argparse
import csv
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time
from types import SimpleNamespace
import zlib

from bin2uf2 import validate_fixture_uf2
import bench_port
from stamp_h723_descriptor import FIELDS, FORMAT, IMAGE, MAGIC, SCAN, SIZE, STM32F411, STM32H723, VERSION
import s3_images
from validation import config, runner, toolchains, workspace


FIRMWARE = config.ROOT / config.FW_S3
H723_FIRMWARE = config.ROOT / config.FW_H723
F411_FIRMWARE = config.ROOT / config.AUX_F411
FIXTURE_DIR = config.ROOT / config.FIXTURE_DIR
HIL_APP = config.ROOT / 'firmware/test/uart_comm'
OUT = config.ROOT / 'build' / 'bench_fw'
# The image every S3 mode builds unless --image says otherwise: the bench
# board is a DevKitC-1 N16R8 (octal PSRAM).
DEFAULT_IMAGE = 'r8-xip'
# mode -> (generic image's build directory, overlay added after the image's fragments)
S3_MODES = {
    'normal': ('build', None),
    'bench': ('build_bench', 'sdkconfig.bench'),
    'debug': ('build_debug', 'sdkconfig.debug'),
    'ota-image': ('build_ota', None),
}


def build_dir(mode, image=DEFAULT_IMAGE):
    """The idf.py build directory of a mode and image, inside the S3 target.

    The generic image keeps each mode's directory; an XiP image adds its name
    (normal: build_r8-xip, the directory validate.py's fw-s3-r8-xip uses).
    """
    folder = S3_MODES[mode][0]
    if s3_images.IMAGES[image] is None:
        return folder
    return f'build_{image}' if mode == 'normal' else f'{folder}_{image}'


def idf_options(mode, image=DEFAULT_IMAGE):
    """idf.py options that build one mode of one image in its own directory."""
    folder = build_dir(mode, image)
    overlay = S3_MODES[mode][1]
    defaults = s3_images.defaults(image) + (f';{overlay}' if overlay else '')
    options = ['-B', folder, '-D', 'SDKCONFIG=' + ('sdkconfig' if folder == 'build' else f'{folder}/sdkconfig'),
               '-D', f'SDKCONFIG_DEFAULTS={defaults}']
    if mode == 'ota-image':
        options += ['-D', 'PROJECT_VER=f9-candidate']
    return options


def partition_table(image=DEFAULT_IMAGE):
    """The partition table built with an image's normal firmware."""
    return FIRMWARE / build_dir('normal', image) / 'partition_table' / 'partition-table.bin'


def _on(content, option):
    return bool(re.search(r'^\s*#\s*define\s+CONFIG_' + option + r'\s+1\b', content, re.MULTILINE))


def check_config(mode, image=DEFAULT_IMAGE):
    header = FIRMWARE / build_dir(mode, image) / 'config' / 'sdkconfig.h'
    content = header.read_text(encoding='utf-8')
    if _on(content, 'CORE_BENCH_CRASH') != (mode == 'bench'):
        raise config.Failed(f'{header}: CONFIG_CORE_BENCH_CRASH must be '
                            + ('enabled for bench' if mode == 'bench' else f'off for {mode}'))
    for option in ('PARTITION_TABLE_CUSTOM', 'BOOTLOADER_APP_ROLLBACK_ENABLE', 'USJ_ENABLE_USB_SERIAL_JTAG'):
        if not _on(content, option):
            raise config.Failed(f'{header}: CONFIG_{option} must be enabled')
    if not re.search(r'^\s*#\s*define\s+CONFIG_PARTITION_TABLE_CUSTOM_FILENAME\s+"partitions.csv"\s*$', content, re.MULTILINE):
        raise config.Failed(f'{header}: expected partitions.csv')
    # The image's own settings: the 4 MB flash setting, the optimisation level
    # (-Og only for debug), XiP with instruction fetch and rodata in PSRAM
    # exactly for the XiP images, the PSRAM mode.
    found = s3_images.problems(image, content, debug=mode == 'debug')
    if found:
        folder = build_dir(mode, image)
        sdkconfig = FIRMWARE / ('sdkconfig' if folder == 'build' else f'{folder}/sdkconfig')
        raise config.Failed(f'{header}: ' + '; '.join(found) + f' (a build configured before these settings '
                            f'changed keeps its old sdkconfig: delete {sdkconfig} and run again)')
    for option, on in (('HEAP_POISONING_COMPREHENSIVE', mode == 'debug'),
                       ('FREERTOS_WATCHPOINT_END_OF_STACK', mode != 'debug')):
        if _on(content, option) != on:
            raise config.Failed(f'{header}: CONFIG_{option} must be ' + ('on' if on else 'off') + f' for {mode}')


@dataclass(frozen=True)
class AppImage:
    path: Path
    elf_sha: str
    version: str
    project: str


def app_image(path):
    path = Path(path)
    blob = path.read_bytes()
    # ESP32-S3 image + first segment header + esp_app_desc_t. Require
    # the appended IDF SHA-256, covering every segment and the descriptor.
    if (len(blob) < 320 or blob[0] != 0xe9 or blob[12:14] != b'\x09\0'
            or blob[23] != 1 or blob[32:36] != bytes.fromhex('3254cdab')
            or hashlib.sha256(blob[:-32]).digest() != blob[-32:]):
        raise ValueError(f'{path}: expected a complete IDF-built ESP32-S3 app image with SHA-256')
    version = blob[48:80].split(b'\0', 1)[0].decode('utf-8')
    project = blob[80:112].split(b'\0', 1)[0].decode('utf-8')
    elf_sha = blob[176:208].hex()
    if not version or not project or not int(elf_sha, 16):
        raise ValueError(f'{path}: missing IDF app identity')
    return AppImage(path, elf_sha, version, project)


def build_app(mode, logfile, image=DEFAULT_IMAGE):
    """Build normal or bench firmware of an image, or the HIL test app, for the HIL runner."""
    hil_app = mode == 'hil-app'
    options = ['-B', 'build', '-D', 'SDKCONFIG=build/sdkconfig'] if hil_app else idf_options(mode, image)
    cwd = HIL_APP if hil_app else FIRMWARE
    env = toolchains.idf_env()
    idf = str(Path(env['IDF_PATH']) / 'tools' / 'idf.py')
    with logfile.open('w', encoding='utf-8') as log:
        runner.run_step('bench_fw', config.Step(
            'build', ['python', idf, *options, 'reconfigure', 'build'],
            cwd=cwd, env=env, warning_free=True), log, verbose=False)
    if not hil_app:
        check_config(mode, image)
    build = cwd / options[1]
    filename = 'uart_comm_test.bin' if hil_app else 'drivelink_v2.bin'
    built = app_image(build / filename)
    if built.project != ('uart_comm_test' if hil_app else 'drivelink_v2'):
        raise ValueError(f'unexpected project {built.project} for {mode}')
    return built


def active_slot(data):
    """Resolve a known-good OTA select record; refuse pending or ambiguous boot state."""
    if len(data) != 8192:
        raise ValueError('unexpected OTA select data length')
    selected = []
    for offset in (0, 4096):
        seq, state, crc = struct.unpack_from('<I20xII', data, offset)
        if seq == 0xffffffff or crc != zlib.crc32(data[offset:offset + 4], 0xffffffff):
            continue
        if seq == 0 or state not in (0, 1, 2, 3, 4, 0xffffffff):
            raise ValueError('invalid OTA select record')
        if state not in (3, 4):
            selected.append((seq, state))
    if not selected:
        if data == b'\xff' * len(data):
            return 0
        raise ValueError('no bootable OTA select record')
    seq, state = max(selected)
    if state not in (2, 0xffffffff) or any(n == seq and s != state for n, s in selected):
        raise ValueError('OTA select record is pending or ambiguous')
    return (seq - 1) % 2


NOT_STARTED = 3  # _slot-flash exit code: refused before the port was opened


class FlashNotStarted(RuntimeError):
    """The guarded flash stopped before opening the port; the board is untouched."""


class H723Unreachable(FlashNotStarted):
    """Neither the app's USB nor ROM DFU reaches the H723; only ST-Link still can."""


class H723LoaderTooOld(RuntimeError):
    """The H723 loader is older than the boot ABI the app needs. Nothing was written, but the board
    was left in ROM DFU, so it is not untouched (unlike FlashNotStarted)."""


class SlotFlash:
    """Read back the production flash layout and write one confirmed app slot."""

    def __init__(self, port, device_id, table, log, *, lock=None):
        self.port, self.device_id, self.table, self.log = port, device_id, table, log
        self.lock = lock
        with (FIRMWARE / 'partitions.csv').open(encoding='utf-8') as stream:
            rows = csv.reader(line for line in stream if not line.startswith('#'))
            self.partitions = {row[0].strip(): (int(row[3], 0), int(row[4], 0)) for row in rows if row}

    def program(self, esp, slot, image, write_flash):
        # Keep the verified connection open through the write. A connector
        # swap or COM reassignment cannot redirect the write to another board.
        if esp.CHIP_NAME != 'ESP32-S3' or bytes(esp.read_mac()).hex() != self.device_id:
            raise RuntimeError(f'ROM bootloader did not identify board {self.device_id}')
        loader = esp.run_stub()
        # esptool.main() invokes esp.run_stub() unless sync_stub_detected is set;
        # mark the stub resident so it reuses this session instead of re-uploading.
        loader.sync_stub_detected = True
        expected = self.table.read_bytes()
        if not expected or not loader.read_flash(0x8000, 0x1000).startswith(expected):
            raise RuntimeError('production partition table could not be verified')
        if active_slot(loader.read_flash(*self.partitions['otadata'])) != slot:
            raise RuntimeError('bootloader OTA slot differs from the recorded active slot')
        offset, size = self.partitions[f'ota_{slot}']
        if not 0 < image.path.stat().st_size <= size:
            raise ValueError(f'{image.path} does not fit in OTA slot {slot}')
        write_flash(['--baud', '460800', 'write_flash', hex(offset), str(image.path)], esp=loader)

    def write(self, slot, image):
        from bench.lock import OWNER_ENV

        env = {**toolchains.idf_env(), OWNER_ENV: self.lock.info.token}
        # Resolve on the exported PATH: Windows CreateProcess would otherwise
        # pick the python.exe next to this interpreter, which lacks esptool.
        python = shutil.which('python', path=env.get('PATH'))
        if not python:
            raise RuntimeError('ESP-IDF python not found on the exported PATH')
        argv = [python, str(Path(__file__).resolve()), '_slot-flash', self.port,
                self.device_id, str(slot), str(self.table), str(image.path), str(self.lock.path)]
        with self.log.open('a', encoding='utf-8') as stream:
            stream.write(subprocess.list2cmdline(argv) + '\n')
            stream.flush()
            done = subprocess.run(argv, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=180)
        if done.returncode == NOT_STARTED:
            raise FlashNotStarted(f'app-slot flash refused before opening the port; see {self.log}')
        if done.returncode:
            raise RuntimeError(f'guarded app-slot flash failed; see {self.log}')


def slot_flash(argv):
    """IDF Python subprocess entry point for a runner-owned flash.

    Every check runs before the port is opened, and a refusal there exits with
    NOT_STARTED so recovery knows the board was not touched.
    """
    try:
        port, device_id, slot, table, image, write_flash, detect_chip = prepare_slot_flash(argv)
    except Exception as error:
        print(f'REFUSED before opening the port: {type(error).__name__}: {error}', flush=True)
        return NOT_STARTED
    esp = detect_chip(port=port)
    try:
        SlotFlash(port, device_id, table, None).program(esp, slot, image, write_flash)
    finally:
        esp._port.close()
    return 0


def require_stub_reuse(version, loader_class):
    """SlotFlash.program() reuses its stub through esptool 4.x internals.

    esptool 4.x main(esp=...) calls esp.run_stub(), which returns without a
    re-upload only when ESPLoader.sync_stub_detected is set. Another major
    version may change that, so refuse before the port opens.
    """
    if str(version).split('.', 1)[0] != '4' or not hasattr(loader_class, 'sync_stub_detected'):
        raise RuntimeError(f'esptool 4.x with ESPLoader.sync_stub_detected required for stub reuse; found {version}')


def prepare_slot_flash(argv):
    sys.path.insert(0, str(config.ROOT / 'host' / 'test'))
    from bench import read_json
    from bench.lock import delegated_owner, recovery_path

    port, device_id, slot, table, app, lock = argv
    path = Path(lock)
    delegated_owner(path)
    import esptool
    from esptool import main as write_flash
    from esptool.cmds import detect_chip
    from esptool.loader import ESPLoader

    require_stub_reuse(esptool.__version__, ESPLoader)

    recovery = read_json(recovery_path(path))
    table, app = Path(table).resolve(), Path(app).resolve()
    slot = int(slot)
    if (recovery['device_id'] != device_id or slot != recovery['slot']
            or table.parent != Path(recovery['run']) or app.parent != table.parent
            or hashlib.sha256(table.read_bytes()).hexdigest() != recovery['partition_sha']):
        raise ValueError('app-slot flash does not match the runner recovery record')
    return port, device_id, slot, table, app_image(app), write_flash, detect_chip


def bench_lock_module():
    path = str(config.ROOT / 'host' / 'test')
    if path not in sys.path:
        sys.path.insert(0, path)
    from bench import lock
    return lock


# The images a manual restore may flash while a runner recovery is pending:
# the runner's own image and the generic one.
RESTORE_IMAGES = (DEFAULT_IMAGE, 'generic')


def check_bench_access(mode, image=DEFAULT_IMAGE):
    """Refuse a manual flash while another process owns the bench.

    A pending runner recovery blocks every mode but normal, which is the
    manual restore path, and every image but RESTORE_IMAGES; the record stays
    until the board is verified.
    """
    lock = bench_lock_module()
    try:
        lock.require_bench_access()
    except lock.BenchLockError:
        raise
    except RuntimeError as error:
        if mode != 'normal' or image not in RESTORE_IMAGES:
            raise
        print(f'NOTE {error}. Flashing normal firmware ({image}) as part of the recovery; '
              'clear the record only after docs/bench.md "HIL runner and recovery" verifies the board.')


def h723_lock_path():
    """Return a lock file separate from the ESP32-S3 bench lock (multi_controller/D-53)."""
    return bench_lock_module().board_lock_path('h723')


def fixture_module():
    path = str(config.ROOT / 'host' / 'test')
    if path not in sys.path:
        sys.path.insert(0, path)
    from bench import fixture
    return fixture


def find_picotool(explicit=None):
    return str(workspace.require('pico.picotool', override=explicit))


def cmake_build_steps(base, build, env, extra_configure=()):
    """Configure `base` into `build` with Ninja (`extra_configure` added to the configure
    command), then build it: the two warning-free build steps of a firmware target."""
    cmake = workspace.qt_cmake().as_posix() if config.WINDOWS else 'cmake'
    configure = [cmake, '-S', base.as_posix(), '-B', build.as_posix(), '-G', 'Ninja', *extra_configure]
    if config.WINDOWS:
        configure.append(f'-DCMAKE_MAKE_PROGRAM={workspace.qt_ninja().as_posix()}')
    return [
        config.Step('configure', configure, cwd=base, env=env, warning_free=True, kind='build'),
        config.Step('build', [cmake, '--build', build.as_posix()], cwd=base, env=env,
                    warning_free=True, kind='build'),
    ]


def fixture_build_steps(fixture_dir=None):
    base = Path(fixture_dir) if fixture_dir is not None else FIXTURE_DIR
    return cmake_build_steps(base, base / 'build', toolchains.pico_sdk_env())


def fixture_picotool_args(picotool, uf2_path, *, serial):
    return [picotool, 'load', '-u', '-v', '-x', '--ser', serial, str(uf2_path)]


def fixture_enter_bootsel(
    via_port,
    picotool,
    log,
    *,
    serial,
    sleep=time.sleep,
    clock=time.monotonic,
):
    """Send REBOOT_TO_BOOTSEL over fixture CDC and wait for PICOBOOT USB."""
    fix = fixture_module()
    with fix.FixtureClient(via_port) as client:
        info = client.hello(expected_board_id=serial.lower())
        if info.board_id.lower() != serial.lower():
            raise ValueError('fixture CDC and PICOBOOT serial numbers name different boards')
        log.write(f'fixture HELLO ok: board_id={info.board_id} fw={info.fw_version}\n')
        client.reboot_to_bootsel()
        log.write('fixture REBOOT_TO_BOOTSEL sent\n')

    probe_cmd = [picotool, 'info', '--ser', serial]
    deadline = clock() + 15.0
    while True:
        done = subprocess.run(probe_cmd, capture_output=True, text=True, timeout=10)
        if done.returncode == 0:
            log.write(done.stdout)
            return
        if clock() >= deadline:
            raise TimeoutError(
                f'timed out waiting for RP2350 PICOBOOT device (serial {serial})'
            )
        sleep(0.3)


def run_fixture(args):
    uf2_path = FIXTURE_DIR / 'build' / 'drivelink_fixture.uf2'
    if args.dry_run:
        print(f'DRY RUN in {FIXTURE_DIR}')
        if not args.no_build:
            print(f'cmake -S {FIXTURE_DIR} -B {FIXTURE_DIR / "build"} -G Ninja')
            print(f'cmake --build {FIXTURE_DIR / "build"}')
        if not args.build_only:
            try:
                tool_preview = find_picotool(args.picotool)
                lock_path = bench_lock_module().fixture_lock_path()
            except (config.Unavailable, ValueError) as error:
                print(f'FAIL fixture: {error}')
                return 1
            print(f'lock: {lock_path}')
            if args.via_port is not None:
                print(f'fixture CDC {args.via_port}: HELLO -> REBOOT_TO_BOOTSEL')
            print(subprocess.list2cmdline(fixture_picotool_args(tool_preview, uf2_path, serial=args.serial)))
        return 0

    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / 'fixture.log'
    with path.open('w', encoding='utf-8') as log:
        try:
            if not args.no_build:
                for step in fixture_build_steps(FIXTURE_DIR):
                    runner.run_step('bench_fw', step, log, verbose=False)
            validate_fixture_uf2(uf2_path)
            if args.build_only:
                print(f'PASS fixture: built {uf2_path}\nLog: {path}')
                return 0
            picotool = find_picotool(args.picotool)
            lock = bench_lock_module()
            with lock.BenchLock(lock.fixture_lock_path(), command='bench_fw.py fixture'):
                if args.via_port is not None:
                    fixture_enter_bootsel(
                        args.via_port,
                        picotool,
                        log,
                        serial=args.serial,
                    )
                cmd = fixture_picotool_args(picotool, uf2_path, serial=args.serial)
                step = config.Step('flash', cmd, cwd=FIXTURE_DIR, warning_free=False)
                runner.run_step('bench_fw', step, log, verbose=False)
        except (config.Unavailable, config.Failed, OSError, RuntimeError, ValueError,
                TimeoutError, subprocess.SubprocessError) as error:
            log.write(f'FAIL: {error}\n')
            print(f'FAIL fixture: {error}\nLog: {path}')
            return 1
    print(f'PASS fixture: flashed {uf2_path}\nLog: {path}')
    return 0


def swd_module():
    """The ST-Link access of host/test/bench (hw_tests/D-24, hw_tests/D-27)."""
    bench_lock_module()  # puts host/test on the path
    from bench import swd
    return swd


def h723_memory_map(firmware_dir=None):
    base = Path(firmware_dir) if firmware_dir is not None else H723_FIRMWARE
    return json.loads((base / 'memory_map.json').read_text(encoding='utf-8'))


def find_stm32_programmer(explicit=None):
    return str(workspace.require('stm32.programmer', override=explicit))


def stm32_build_dir(base, startup_test):
    """An STM32 target's build folder: `build`, or `build/startup-<mode>` for a bench image."""
    return base / 'build' / f'startup-{startup_test}' if startup_test != 'off' else base / 'build'


h723_build_dir = stm32_build_dir


def stm32_build_steps(base, startup_option, startup_test='off', build=None, defines=()):
    """Configure and build an STM32 target with the Arm toolchain, `startup_option` set to `startup_test`
    and `defines` (`NAME=value`), in `build` (default: the startup mode's folder)."""
    build = stm32_build_dir(base, startup_test) if build is None else build
    toolchain = (config.ROOT / 'firmware/platforms/stm32/cmake/arm-none-eabi.cmake').as_posix()
    return cmake_build_steps(base, build, toolchains.arm_toolchain_env(),
                             [f'-DCMAKE_TOOLCHAIN_FILE={toolchain}', f'-D{startup_option}={startup_test}',
                              *(f'-D{define}' for define in defines)])


def h723_build_steps(firmware_dir=None, startup_test='off'):
    base = Path(firmware_dir) if firmware_dir is not None else H723_FIRMWARE
    return stm32_build_steps(base, 'DRIVELINK_H723_BENCH_STARTUP', startup_test)


def validate_h723_args(args):
    erase_all = getattr(args, 'erase_all', False)
    if args.startup_test != 'off' and (args.read_option_bytes or not args.app_only):
        raise ValueError('--startup-test requires --app-only with the matching H723 loader already installed')
    if (args.erase or erase_all) and args.read_option_bytes:
        raise ValueError('--erase / --erase-all cannot be combined with --read-option-bytes')
    if erase_all and args.app_only:
        raise ValueError(
            '--erase-all cannot be combined with --app-only (would wipe sector-0 loader); use --erase')


def h723_sector_range(slot_cfg, flash_base, sector_bytes):
    origin = int(slot_cfg['origin'], 0)
    size = int(slot_cfg['size_bytes'])
    if sector_bytes <= 0 or (origin - flash_base) % sector_bytes != 0 or size % sector_bytes != 0:
        raise ValueError(f'flash slot {slot_cfg} is not aligned to {sector_bytes}-byte sectors')
    start = (origin - flash_base) // sector_bytes
    end = start + (size // sector_bytes) - 1
    return start, end


def h723_programmer_args(cli, args, mmap, build_dir, serial=None, *, app_path=None, app_parts=None):
    validate_h723_args(args)
    cmd = [cli, '-c', f'port={args.port}'] + ([f'sn={serial}'] if serial else [])
    if args.read_option_bytes:
        return [*cmd, '-ob', 'displ']
    flash_cfg = mmap['flash']
    erase_all = getattr(args, 'erase_all', False)
    if erase_all or (args.erase and not args.loader_only and not args.app_only):
        cmd.extend(['-e', 'all'])
    elif args.erase:
        flash_base = int(flash_cfg['loader']['origin'], 0)
        sector_bytes = int(mmap.get('flash_sector_bytes', 131072))
        slot_cfg = flash_cfg['loader'] if args.loader_only else flash_cfg['app']
        start_sec, end_sec = h723_sector_range(slot_cfg, flash_base, sector_bytes)
        if start_sec == end_sec:
            cmd.extend(['-e', str(start_sec)])
        else:
            cmd.extend(['-e', f'[{start_sec}', f'{end_sec}]'])
    loader_bin = build_dir / 'drivelink_h723_loader.bin'
    app_bin = app_path or build_dir / 'drivelink_h723_app.bin'
    program_loader = not args.app_only
    program_app = not args.loader_only
    if program_loader:
        cmd.extend(['-w', str(loader_bin), flash_cfg['loader']['origin'], '-v'])
    if program_app:
        # app_parts=() erases without writing (the M9c erased-app case).
        for path, address in app_parts if app_parts is not None else ((app_bin, flash_cfg['app']['origin']),):
            cmd.extend(['-w', str(path), address, '-v'])
    if args.start:
        cmd.extend(['-s', flash_cfg['loader']['origin']])
    return cmd


H723_STARTUP_TESTS = config.H723_STARTUP_TESTS
H723_DFU_TIMEOUT_S = 15.0


def stm32_dfu_serial(uid):
    """The serial an STM32 ROM DFU loader reports for a 96-bit UID (its three
    little-endian words): word0 + word2 in 8 hex digits, then the top half of
    word1 in 4. The same derivation as ST's USB device examples; AN2606 does not
    give it. It gives the DFU SN the M7b run logged for the bench WeAct H723
    (357334493035 for UID 13003B000251353036343835); the F411's is confirmed on
    the bench (B1). A wrong serial only makes the command refuse."""
    if len(uid) != 12:
        raise ValueError(f'expected a 12-byte STM32 UID, got {len(uid)} bytes')
    word0, word1, word2 = struct.unpack('<3I', uid)
    return f'{(word0 + word2) & 0xFFFFFFFF:08X}{word1 >> 16:04X}'


def list_dfu_devices(programmer, log):
    """(index, serial) of each ROM DFU device `programmer -l usb` lists now."""
    return parse_dfu_devices(capture([programmer, '-l', 'usb'], log))


def wait_dfu_device(programmer, serial, log, *, timeout=10.0, sleep=time.sleep, clock=time.monotonic):
    """Wait for the ROM DFU device with `serial`; return its port (USBn), or None at the timeout."""
    deadline = clock() + timeout
    while True:
        devices = list_dfu_devices(programmer, log)
        if any(found.upper() == serial.upper() for _, found in devices):
            return select_dfu_device(devices, serial)
        if clock() >= deadline:
            return None
        sleep(0.5)


def parse_dfu_devices(text):
    """(index, serial) of each DFU device that `STM32_Programmer_CLI -l usb` lists."""
    devices, index = [], None
    for line in text.splitlines():
        key, _, value = line.partition(':')
        key, value = key.strip().lower(), value.strip()
        if key == 'device index':
            index = value
        elif key == 'serial number' and index is not None:
            devices.append((index, value))
            index = None
    return devices


def select_dfu_device(devices, serial):
    """The one DFU device whose serial is `serial`; refuse none or several."""
    matches = [index for index, found in devices if found.upper() == serial.upper()]
    if len(matches) != 1:
        listed = ', '.join(f'{index} ({found})' for index, found in devices) or 'none'
        raise ValueError(f'expected exactly one ROM DFU device with serial {serial}, '
                         f'found {len(matches)} (listed: {listed})')
    return matches[0]


def h723_cli(explicit=None):
    cli = workspace.host_cli_path(explicit)
    if not cli.is_file():
        raise config.Unavailable(f'host CLI missing: {cli}; build the host or pass --cli')
    return str(cli)


def capture(argv, log, timeout=30, *, env=None):
    """Run `argv`, copy its output to `log` and return stdout; fail on a nonzero exit."""
    log.write(f'$ {subprocess.list2cmdline(argv)}\n')
    result = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, env=env)
    log.write(result.stdout + result.stderr)
    if result.returncode:
        raise config.Failed(f'{Path(argv[0]).name} exited {result.returncode}: {result.stderr.strip()[-300:]}')
    return result.stdout


def h723_enter_dfu(cli, via_port, programmer, log, sleep=time.sleep, clock=time.monotonic,
                  *, expected_uid=None, cli_env=None):
    """Reboot the board on `via_port` into ROM DFU and return its DFU port
    (USBn). The board's UID from GET_INFO names its DFU serial, and a DFU
    device with that serial must not exist before the reboot."""
    endpoint = [cli, '--endpoint', f'serial://{via_port}']
    env = {'env': cli_env} if cli_env is not None else {}
    info = json.loads(capture([*endpoint, '--json', 'info'], log, **env))
    data = info.get('data', {}) if isinstance(info, dict) else {}
    if not isinstance(data, dict) or data.get('mcu_kind') != 3 or data.get('board_id') != 4:
        raise ValueError(f'{via_port} must report a DriveLink WeAct MiniSTM32H723 before entering DFU')
    device_id = data.get('device_id')
    if not isinstance(device_id, str):
        raise ValueError(f'{via_port} did not report a device ID')
    if expected_uid is not None and device_id.casefold() != expected_uid.casefold():
        raise ValueError(f'{via_port} has UID {device_id}; expected {expected_uid}')
    serial = stm32_dfu_serial(bytes.fromhex(device_id))
    before = list_dfu_devices(programmer, log)
    if any(found.upper() == serial.upper() for _, found in before):
        raise ValueError(f'a ROM DFU device with serial {serial} is already present; '
                         'unplug it or flash it with --port')
    capture([*endpoint, 'reboot-to-loader'], log, **env)
    deadline = clock() + H723_DFU_TIMEOUT_S
    while True:
        devices = list_dfu_devices(programmer, log)
        if any(found.upper() == serial.upper() for _, found in devices) or clock() >= deadline:
            return select_dfu_device(devices, serial), serial
        sleep(0.5)


# The loader descriptor (firmware/platforms/stm32/boot/include/stm32_boot/loader_descriptor.hpp):
# magic, format (1 or later), the loader's boot ABI and two bytes a later format may use, at
# memory_map.json's loader_descriptor offset.
H723_LOADER_MAGIC = b'DLLOADR\n'
H723_LOADER_DESCRIPTOR_BYTES = 12


def h723_loader_boot_abi(data):
    """The boot ABI the loader descriptor bytes declare; 0 for a loader from before the descriptor."""
    if len(data) != H723_LOADER_DESCRIPTOR_BYTES or data[:8] != H723_LOADER_MAGIC or data[8] == 0:
        return 0
    return data[9]


def h723_loader_read_args(programmer, port, serial, mmap, out_path):
    """The CubeProgrammer command that reads the board's loader descriptor over ROM DFU into `out_path`."""
    address = int(mmap['flash']['loader']['origin'], 0) + int(mmap['loader_descriptor']['offset'])
    return [programmer, '-c', f'port={port}', *([f'sn={serial}'] if serial else []),
            '-u', f'0x{address:08X}', str(H723_LOADER_DESCRIPTOR_BYTES), str(out_path)]


def h723_require_loader(programmer, port, serial, mmap, log, scratch_dir):
    """Refuse an app-only write when the board's loader is older than the boot ABI this build's app needs.

    The app would only hold on 15 blinks (LoaderTooOld). The board stays in ROM DFU, so a full flash
    (`bench_fw.py h723 --erase`) can follow at once. A memory map without `loader_descriptor` (pinned
    by a HIL recovery record from before boot ABIs) goes with an app that checks no loader: nothing
    is read and None is returned.
    """
    if 'loader_descriptor' not in mmap:
        log.write('memory map has no loader_descriptor: its app predates boot ABIs; loader not read\n')
        return None
    scratch_dir.mkdir(parents=True, exist_ok=True)
    out = scratch_dir / 'h723-loader-descriptor.bin'
    out.unlink(missing_ok=True)
    cmd = h723_loader_read_args(programmer, port, serial, mmap, out)
    runner.run_step('bench_fw', config.Step('read-loader', cmd, cwd=H723_FIRMWARE, warning_free=False),
                    log, verbose=False)
    try:
        found = h723_loader_boot_abi(out.read_bytes())
    finally:
        out.unlink(missing_ok=True)
    needed = int(mmap['loader_descriptor']['boot_abi'])
    log.write(f'loader boot ABI {found}, app needs {needed}\n')
    if found < needed:
        have = f'declares boot ABI {found}' if found else 'has no loader descriptor (built before boot ABI 1)'
        raise H723LoaderTooOld(
            f'the H723 loader {have}; this app needs boot ABI {needed} and would hold on 15 blinks. '
            'Nothing was written and the board is still in ROM DFU: flash the loader with the app, '
            f'python tools/bench_fw.py h723 --erase{f" --port {port}" if port != "USB1" else ""}')
    return found


def check_stm32_build_cache(build_dir, startup_option, startup_test, board, what='startup mode'):
    """Refuse a build folder whose CMake cache has another `startup_option` than `startup_test`."""
    cache = build_dir / 'CMakeCache.txt'
    if not cache.is_file():
        raise ValueError(f'missing {board} build cache: {cache}; rebuild the image')
    prefix = f'{startup_option}:STRING='
    for line in cache.read_text(encoding='utf-8', errors='replace').splitlines():
        if line.startswith(prefix):
            actual = line[len(prefix):].strip()
            if actual != startup_test:
                raise ValueError(
                    f'{board} build cache {cache} has {startup_option}={actual!r}, '
                    f'expected {startup_test!r}')
            return
    raise ValueError(f'{board} build cache {cache} has no {what}; rebuild the image')


def check_h723_build_cache(build_dir, startup_test):
    check_stm32_build_cache(build_dir, 'DRIVELINK_H723_BENCH_STARTUP', startup_test, 'H723')


def check_stm32_binary(path, max_bytes, board, role='app', startup_test=None):
    """Refuse a missing, empty or oversized binary; with `startup_test`, also an app its build-mode
    stamp (`<bin>.mode`, the image's mode and SHA-256) does not name."""
    if not path.exists():
        raise ValueError(f'missing {board} {role} binary: {path}')
    size = path.stat().st_size
    if size == 0:
        raise ValueError(f'{board} {role} binary {path} is empty (0 bytes)')
    if size > max_bytes:
        raise ValueError(f'{board} {role} binary {path} size {size} exceeds slot limit {max_bytes}')
    if startup_test is None:
        return
    stamp = path.with_suffix('.bin.mode')
    expected = [startup_test, hashlib.sha256(path.read_bytes()).hexdigest()]
    if not stamp.is_file() or stamp.read_text(encoding='utf-8').splitlines() != expected:
        raise ValueError(f'{board} app {path} does not match its startup mode stamp; rebuild the image')


def check_h723_binaries(args, mmap, build_dir):
    check_h723_build_cache(build_dir, args.startup_test)
    flash_cfg = mmap['flash']
    checks = []
    if not args.app_only:
        checks.append(('loader', build_dir / 'drivelink_h723_loader.bin', flash_cfg['loader']['size_bytes']))
    if not args.loader_only:
        checks.append(('app', build_dir / 'drivelink_h723_app.bin', flash_cfg['app']['size_bytes']))
    for role, path, max_bytes in checks:
        check_stm32_binary(path, max_bytes, 'H723', role, args.startup_test if role == 'app' else None)


def stm32_descriptor(path, board):
    """The one stamped app descriptor in an STM32 app binary."""
    prefix = Path(path).read_bytes()[:SCAN]
    offset = prefix.find(MAGIC)
    if offset < 0 or prefix.find(MAGIC, offset + 1) != -1 or len(prefix) < offset + SIZE:
        raise ValueError(f'{path}: expected one {board} app descriptor in the first {SCAN} bytes')
    desc = prefix[offset:offset + SIZE]
    fields, version = desc[FIELDS], desc[VERSION]
    if desc[8] != FORMAT or not version[0] or version[-1] or fields[:8] != fields[8:16] or not any(fields[8:]):
        raise ValueError(f'{path}: expected a stamped {board} app descriptor')
    return desc


def descriptor_image(path, desc, project):
    return AppImage(Path(path), desc[FIELDS][8:].hex(), desc[VERSION].split(b'\0', 1)[0].decode('utf-8'), project)


def h723_app_image(path):
    desc = stm32_descriptor(path, 'WeAct MiniSTM32H723')
    if desc[9:12] != bytes((STM32H723, 4, 0)):
        raise ValueError(f'{path}: the app descriptor is not of a WeAct MiniSTM32H723')
    return descriptor_image(path, desc, 'drivelink_h723_app')


def h723_app_args(startup_test='off'):
    return SimpleNamespace(app_only=True, loader_only=False, erase=True, erase_all=False,
                           read_option_bytes=False, startup_test=startup_test, start=True, port=None)


def build_h723_app(logfile, startup_test='off'):
    """Build the H723 app in `startup_test`'s build folder and return its checked image.

    The recovery cases (M9c) also need `variant` (image B), `fault` and `hang`.
    """
    with logfile.open('w', encoding='utf-8') as log:
        for step in h723_build_steps(startup_test=startup_test):
            runner.run_step('bench_fw', step, log, verbose=False)
    build_dir = h723_build_dir(H723_FIRMWARE, startup_test)
    check_h723_binaries(h723_app_args(startup_test), h723_memory_map(H723_FIRMWARE), build_dir)
    return h723_app_image(build_dir / 'drivelink_h723_app.bin')


H723_HOLD_HELP = ('A blink code other than the 1 s heartbeat means the loader is holding (2 blinks: no valid '
                  'app), or with 15 blinks that the app found the loader too old (LoaderTooOld). Hold K1 for 2 s '
                  'until the LED blinks fast and the board resets into ROM DFU. If that does not reach ROM DFU, '
                  'hold BOOT0 while pressing NRST. Then rerun the recovery command; after 15 blinks, flash the '
                  'loader with the app instead (bench_fw.py h723 --erase).')


def h723_head_last_parts(data, image_path, mmap):
    """Split a verified app so its first flash sector, which holds the vector table, is written last.

    The loader launches any app whose vector table looks valid. Writing that sector last means an
    interrupted write leaves it erased, so the loader holds at "no valid app" instead of running a
    partial image. The split is a whole sector because ROM DFU erases every sector a write touches:
    a smaller head would erase the sector the tail had just filled. An app that fits one sector is
    one write and has no such protection: over ROM DFU, the start of a sector cannot be written after
    the rest of it without erasing that sector again. Every H723 app image is several sectors long.
    The parts are temporary files beside the image; the caller deletes them after the write.
    """
    origin = int(mmap['flash']['app']['origin'], 0)
    sector = int(mmap.get('flash_sector_bytes', 131072))
    if len(data) <= sector:
        return ((image_path, f'0x{origin:08X}'),)
    tail = image_path.with_name(image_path.stem + '.tail.bin')
    head = image_path.with_name(image_path.stem + '.head.bin')
    tail.write_bytes(data[sector:])
    head.write_bytes(data[:sector])
    return ((tail, f'0x{origin + sector:08X}'), (head, f'0x{origin:08X}'))


def h723_checked_app(image, digests, mmap):
    """The bytes of an app image that may be written: those of its entry in `digests` (file name -> SHA-256)."""
    data = image.path.read_bytes()
    if (hashlib.sha256(data).hexdigest() != digests.get(image.path.name)
            or len(data) > mmap['flash']['app']['size_bytes']):
        raise FlashNotStarted(f'H723 app {image.path.name} differs from the validated app image')
    return data


class H723Flash:
    """Program the app sector span only, under the same lock as direct H723 flashing."""

    def __init__(self, board, device, logfile, lock, mmap, digests):
        self.board, self.device, self.logfile, self.lock, self.mmap = board, device, logfile, lock, mmap
        self.digests = digests
        self.allow_existing_dfu = False

    def _require_lock(self, slot):
        if slot not in (0, 1) or not self.lock.info or bench_lock_module().require_board_access(
                'h723', self.lock.path) != self.lock.info:
            raise FlashNotStarted('H723 requires a logical slot (0 or 1) and the live H723 bench lock')

    def _dfu_port(self, programmer, log):
        """Reach ROM DFU: over the app's reboot-to-loader, or an already present DFU device when allowed."""
        from bench.inventory import PortUnavailable
        from bench.safety import check_identity

        try:
            port = self.board.protocol.resolve()
        except PortUnavailable:
            if not self.allow_existing_dfu:
                raise FlashNotStarted('H723 CDC disappeared before requesting DFU') from None
            serial = stm32_dfu_serial(bytes.fromhex(self.board.device_id))
            devices = list_dfu_devices(programmer, log)
            if not any(found.upper() == serial.upper() for _, found in devices):
                raise H723Unreachable(f'H723 {self.board.device_id} has no CDC port and no ROM DFU device '
                                      f'with serial {serial}, so the loader is probably holding. '
                                      + H723_HOLD_HELP) from None
            return select_dfu_device(devices, serial), serial
        try:
            info = self.device.connect(timeout=6)
        except AssertionError as error:
            if not getattr(error, 'no_reply', False):  # it answered, or another program has the port
                raise FlashNotStarted(f'H723 CDC {port} gives an error, or another program has the port open; '
                                      f'nothing was written: {str(error)[:300]}') from error
            raise H723Unreachable(f'H723 CDC {port} enumerates but does not answer '
                                  f'({str(error)[:200]}). ' + H723_HOLD_HELP) from error
        check_identity(info, self.board.device_id, 'h723')
        if self.device('status')['arm_state'] not in (0, 2):
            raise FlashNotStarted('H723 must be disarmed before entering DFU')
        return h723_enter_dfu(str(self.device.cli_path), self.board.protocol.resolve(),
                              programmer, log, expected_uid=self.board.device_id,
                              cli_env=self.device.env)

    def write(self, slot, image):
        # DFU rewrites the one internal app region; the loader adopts the image
        # and keeps the logical slot (multi_controller/D-140), so any recorded slot is accepted.
        self._require_lock(slot)
        # Split the bytes that passed the check, so a later change to the file cannot be written.
        data = h723_checked_app(image, self.digests, self.mmap)
        parts = h723_head_last_parts(data, image.path, self.mmap)
        try:
            programmer = find_stm32_programmer()
            args = h723_app_args()
            with self.logfile.open('a', encoding='utf-8') as log:
                args.port, serial = self._dfu_port(programmer, log)
                h723_require_loader(programmer, args.port, serial, self.mmap, log, self.logfile.parent)
                cmd = h723_programmer_args(programmer, args, self.mmap, H723_FIRMWARE, serial, app_parts=parts)
                runner.run_step('bench_fw', config.Step('flash-app', cmd, cwd=H723_FIRMWARE,
                                                       warning_free=False), log, verbose=False)
        finally:
            # The split parts only feed this one programmer call.
            for path, _ in parts:
                if path != image.path:
                    path.unlink(missing_ok=True)

    def erase_app(self, slot):
        """Erase the app sectors over ROM DFU and leave the board in ROM DFU (M9c `erased_app_hold`).

        Nothing starts the loader: the caller resets the board (the fixture's NRST) and the loader
        then holds on "no valid app" until DFU writes an app again.
        """
        self._require_lock(slot)
        programmer = find_stm32_programmer()
        args = h723_app_args()
        args.start = False
        with self.logfile.open('a', encoding='utf-8') as log:
            args.port, serial = self._dfu_port(programmer, log)
            cmd = h723_programmer_args(programmer, args, self.mmap, H723_FIRMWARE, serial, app_parts=())
            runner.run_step('bench_fw', config.Step('erase-app', cmd, cwd=H723_FIRMWARE,
                                                   warning_free=False), log, verbose=False)


def h723_swd_rescue(probe, image_path, mmap, loader_path=None, *, loader_pending=False, before_loader=None):
    """Write the app over ST-Link, and the loader when the board's own is missing or too old for it (hw_tests/D-61).

    The app's first sector goes last, as over DFU, so a rescue that is cut short leaves an app the loader
    refuses. The loader then starts from an empty boot record: it would otherwise go on holding after three
    failed starts, which a debugger's reset doesn't clear. Its journal in the NOR stays; it adopts the app as it
    does after DFU. Returns whether the loader was written.

    `before_loader` is called before a write that includes the loader. When that write was cut short, pass
    `loader_pending` the next time: a loader written in part can already have a good descriptor.
    """
    from bench.swd import SwdError
    from bench.swd_dump import DISCARD_BOOT_RECORD

    parts = list(h723_head_last_parts(image_path.read_bytes(), image_path, mmap))
    try:
        found = needed = 0
        if 'loader_descriptor' in mmap:  # a memory map without one goes with an app that checks no loader
            address = int(mmap['flash']['loader']['origin'], 0) + int(mmap['loader_descriptor']['offset'])
            try:
                words = probe.read_blocks([(address, H723_LOADER_DESCRIPTOR_BYTES // 4)])
                found = h723_loader_boot_abi(b''.join(words[key].to_bytes(4, 'little') for key in sorted(words)))
            except SwdError:
                found = 0  # a flash word with an ECC error can't be read
            needed = int(mmap['loader_descriptor']['boot_abi'])
        write_loader = found < needed or loader_pending
        if write_loader:
            have = 'was written only in part' if loader_pending else f'has boot ABI {found}' if found else 'is missing or has no descriptor'
            if loader_path is None or not loader_path.is_file():
                raise H723LoaderTooOld(f'the H723 loader {have}, the app needs {needed}, and the run folder keeps no '
                                       'loader; nothing was written. Hold BOOT0 while pressing NRST and run '
                                       'python tools/bench_fw.py h723 --erase')
            check_stm32_binary(loader_path, int(mmap['flash']['loader']['size_bytes']), 'H723', 'loader')
            parts.insert(-1, (loader_path, mmap['flash']['loader']['origin']))
            if before_loader:
                before_loader()
        probe.program(parts, retained=DISCARD_BOOT_RECORD)
        return write_loader
    finally:
        for path, _ in parts:
            if path not in (image_path, loader_path):
                path.unlink(missing_ok=True)


def h723_wait_dfu(programmer, device_id, log, *, timeout=10.0, sleep=time.sleep, clock=time.monotonic):
    """Wait for the ROM DFU device of the H723 with `device_id`; return its port, or None at the timeout."""
    return wait_dfu_device(programmer, stm32_dfu_serial(bytes.fromhex(device_id)), log,
                           timeout=timeout, sleep=sleep, clock=clock)


def h723_uses_ota(args):
    """OTA replaces DFU only for a normal app written to a running board without an erase.

    OTA always reboots into the new app, so --no-start keeps DFU.
    """
    return (args.via_port is not None and args.app_only and args.startup_test == 'off'
            and not args.erase and not getattr(args, 'erase_all', False) and not getattr(args, 'dfu', False)
            and getattr(args, 'start', True))


def h723_ota_flash(args, build_dir, log):
    """Update the board on --via-port over OTA.

    Returns (slot, updated): the slot it runs confirmed and whether this call
    changed it, or None when DFU must do it.
    """
    import h723_ota
    bench_lock_module()  # puts host/test on the path
    from bench.cli import Device

    image = h723_app_image(build_dir / 'drivelink_h723_app.bin')
    device = Device(h723_cli(args.cli), f'serial://{args.via_port}', env=workspace.host_runtime_env())

    def check(info):
        if (info.get('mcu_kind'), info.get('board_id')) != (3, 4):
            raise ValueError(f'{args.via_port} must report a DriveLink WeAct MiniSTM32H723')

    try:
        check(device.connect(timeout=6))
        return h723_ota.ota_update(device, image.path, image.elf_sha, log=log, check=check), True
    except h723_ota.OtaAlreadyRunning as error:
        log.write(f'already running {image.elf_sha} in slot {error.slot}\n')
        return error.slot, False
    except h723_ota.OtaUnavailable as error:
        log.write(f'OTA unavailable: {error}; using DFU\n')
        print(f'NOTE h723: {error}; flashing over DFU instead')
        return None
    except h723_ota.OtaRefused as error:
        raise ValueError(f'OTA refused: {error}') from error
    except AssertionError as error:  # the CLI's own errors before the upload (no answer, a refused command)
        raise ValueError(f'{args.via_port} did not answer the OTA preflight: {str(error)[:300]}') from error


def h723_inventory_target():
    """Select the one H723 defined by the configured inventory, if present."""
    path = bench_port.inventory_path()
    if not path.is_file():
        return None
    names = bench_port.board_names(path)
    if not names:
        raise ValueError(f'{path}: cannot read any [boards.*] inventory entries')
    boards = [bench_port.load(path, name).main for name in names]
    matches = [board for board in boards if board.kind == 'h723']
    if len(matches) > 1:
        raise ValueError(f'{path}: several H723 boards; select the intended board with --via-port')
    if not matches and workspace.resolve('bench.inventory').source != 'detected':
        raise ValueError(f'{path}: no H723 board; add one or select it explicitly')
    return matches[0] if matches else None


def h723_target_dfu(target, args, programmer, log):
    """Use an already enumerated ROM device or verify CDC before requesting DFU."""
    serial = stm32_dfu_serial(bytes.fromhex(target.device_id))
    devices = list_dfu_devices(programmer, log)
    if any(found.casefold() == serial.casefold() for _, found in devices):
        return select_dfu_device(devices, serial), serial
    via_port = target.protocol.resolve()
    return h723_enter_dfu(h723_cli(args.cli), via_port, programmer, log, expected_uid=target.device_id,
                          cli_env=workspace.host_runtime_env())


def run_h723(args):
    try:
        validate_h723_args(args)
        mmap = h723_memory_map(H723_FIRMWARE)
        build_dir = h723_build_dir(H723_FIRMWARE, args.startup_test)
        target = None
        if args.port is None and args.via_port is None and not args.read_option_bytes:
            target = h723_inventory_target()
        if args.port is None:
            if target is not None:
                args.port = f'<ROM DFU of inventory board {target.name}>'
            else:
                args.port = f'<ROM DFU of {args.via_port}>' if args.via_port is not None else 'USB1'
        if args.dry_run:
            cli_preview = find_stm32_programmer(args.programmer)
            cmd = h723_programmer_args(cli_preview, args, mmap, build_dir)
            print(f'DRY RUN in {H723_FIRMWARE}')
            if not args.no_build and not args.read_option_bytes:
                print(f'cmake -S {H723_FIRMWARE} -B {build_dir} -G Ninja '
                      f'-DCMAKE_TOOLCHAIN_FILE={config.ROOT / "firmware/platforms/stm32/cmake/arm-none-eabi.cmake"} '
                      f'-DDRIVELINK_H723_BENCH_STARTUP={args.startup_test}')
                print(f'cmake --build {build_dir}')
            print(f'lock: {h723_lock_path()}')
            if target is not None:
                print(f'{target.name}: match its ROM DFU serial or verify its CDC UID before requesting DFU')
            if h723_uses_ota(args):
                print(f'drivelink-cli --endpoint serial://{args.via_port} ota-upload '
                      f'{build_dir / "drivelink_h723_app.bin"}; if the app cannot take OTA:')
            if args.via_port is not None:
                print(f'drivelink-cli --endpoint serial://{args.via_port} info, then reboot-to-loader; '
                      'the DFU device whose serial matches the UID is selected with sn=')
            if args.app_only and not args.read_option_bytes:
                read = h723_loader_read_args(cli_preview, args.port, None, mmap, OUT / 'h723-loader-descriptor.bin')
                print(subprocess.list2cmdline(read) + '; refuses unless the loader declares boot ABI '
                      f'{mmap["loader_descriptor"]["boot_abi"]} or later')
            print(subprocess.list2cmdline(cmd))
            return 0
    except (config.Unavailable, ValueError) as error:
        print(f'FAIL h723: {error}')
        return 1

    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / 'h723.log'
    with path.open('w', encoding='utf-8') as log:
        try:
            ota = h723_uses_ota(args)
            # OTA needs no programmer; it is found only when DFU runs.
            cli = None if ota else find_stm32_programmer(args.programmer)
            if not args.no_build and not args.read_option_bytes:
                for step in h723_build_steps(H723_FIRMWARE, args.startup_test):
                    runner.run_step('bench_fw', step, log, verbose=False)
            if not args.read_option_bytes:
                check_h723_binaries(args, mmap, build_dir)
            lock = bench_lock_module()
            # One lock from the reboot through enumeration, programming and
            # verification: nothing else may take the board between them.
            with lock.BenchLock(h723_lock_path(), command='bench_fw.py h723'):
                if not args.read_option_bytes:
                    lock.require_recovered(h723_lock_path(), 'h723')
                if ota:
                    done = h723_ota_flash(args, build_dir, log)
                    if done is not None:
                        slot, updated = done
                        what = 'updated over OTA, running' if updated else 'already running this image'
                        print(f'PASS h723: {what} confirmed in slot {slot}\nLog: {path}')
                        return 0
                    cli = find_stm32_programmer(args.programmer)
                serial = None
                if target is not None:
                    args.port, serial = h723_target_dfu(target, args, cli, log)
                elif args.via_port is not None:
                    args.port, serial = h723_enter_dfu(h723_cli(args.cli), args.via_port, cli, log,
                                                       cli_env=workspace.host_runtime_env())
                if args.app_only and not args.read_option_bytes:
                    h723_require_loader(cli, args.port, serial, mmap, log, OUT)
                cmd = h723_programmer_args(cli, args, mmap, build_dir, serial)
                step = config.Step('read-ob' if args.read_option_bytes else 'flash',
                                   cmd, cwd=H723_FIRMWARE, warning_free=False)
                runner.run_step('bench_fw', step, log, verbose=False)
        except (config.Unavailable, config.Failed, OSError, RuntimeError, ValueError,
                subprocess.SubprocessError) as error:
            log.write(f'FAIL: {error}\n')
            print(f'FAIL h723: {error}\nLog: {path}')
            return 1
    if args.read_option_bytes:
        print(f'PASS h723: option bytes read via {args.port}\nLog: {path}')
    else:
        tail = 'started from loader' if args.start else 'flash complete -- press NRST on the board to boot'
        print(f'PASS h723: {tail}\nLog: {path}')
    return 0


# --- F411 Black Pill (aux_controller/targets/stm32f411, phases 9a and 10a) ----------------------
# A flash writes the aux bootloader of the image's bus at 0x08000000, the app at 0x0800C000 and the
# installed-image record naming it at 0x08008000 (aux_controller/D-25), then starts the bootloader, which
# checks the record and starts the app. ST-Link is the default route (hw_tests/D-24): the probe whose chip
# has the inventory entry's unique ID. With --dfu the ROM loader writes: the user puts the board in DFU (hold
# BOOT0, press NRST), and the command selects the DFU device by its serial, never the H723's.
F411_STARTUP_TESTS = config.F411_STARTUP_TESTS
F411_STARTUP_OPTION = 'DRIVELINK_F411_BENCH_STARTUP'
F411_LINK_IMAGES = config.F411_LINK_IMAGES
F411_LINK_OPTION = 'DRIVELINK_F411_LINK'
F411_APP_BIN = 'drivelink_f411_app.bin'
# The bootloader each image's folder builds beside its app (aux_controller/D-29): one per bus.
F411_BOOT_BINS = {'spi': 'drivelink_f411_boot_spi.bin', 'i2c': 'drivelink_f411_boot_i2c.bin',
                  'i2c_100khz': 'drivelink_f411_boot_i2c.bin'}
F411_RECORD_BIN = 'drivelink_f411_record.bin'
F411_NO_RECORD_BIN = 'drivelink_f411_no_record.bin'
# The installed-image record (aux_controller/bootloader/include/drivelink/aux_bootloader/record.hpp):
# magic "DLIR" | format 1 | 0 0 0 | size u32 | sha256[32] | crc32 (zlib) of the 44 bytes before, LE.
F411_RECORD_MAGIC = b'DLIR'
F411_RECORD_FORMAT = 1
F411_RECORD_BYTES = 48
# What a flash writes: everything, everything but the record (the bootloader holds: no record),
# or the app alone (bootloader and record kept: a record for another image holds as a bad image).
F411_FLASH_SETS = ('all', 'no-record', 'app-only')
F411_DEV_ID = 0x431  # DBGMCU_IDCODE DEV_ID of the STM32F411xC/E (RM0383; AN2606's device ID)
F411_DFU_HELP = ('Put the Black Pill in ROM DFU: hold BOOT0, press and release NRST, then release BOOT0. '
                 'Its console\'s first line prints its DFU serial; pass it with --serial or record it as '
                 'dfu_serial in its bench.local.toml entry.')


def f411_memory_map(firmware_dir=None):
    base = Path(firmware_dir) if firmware_dir is not None else F411_FIRMWARE
    return json.loads((base / 'memory_map.json').read_text(encoding='utf-8'))


def f411_build_dir(base, startup_test='off', image='spi'):
    """The F411 image's folder (aux_controller/D-20): the SPI image's `build` (or its bench mode's
    `build/startup-<mode>`), or the I2C image's own (`build/i2c`, `build/i2c-100khz`; `build/startup-hang-i2c`)."""
    if image == 'spi':
        return stm32_build_dir(base, startup_test)
    if startup_test != 'off':
        return base / config.F411_I2C_HANG_BUILD_DIR
    return base / config.F411_I2C_BUILD_DIRS[image]


def f411_image_name(startup_test='off', image='spi'):
    """What the F411 image's stamp names: the bench mode for the SPI images, the link for the I2C ones,
    and both for a bench image with an I2C bootloader."""
    if image == 'spi':
        return startup_test
    return image if startup_test == 'off' else f'{startup_test}-{image}'


def f411_build_steps(firmware_dir=None, startup_test='off', image='spi'):
    base = Path(firmware_dir) if firmware_dir is not None else F411_FIRMWARE
    return stm32_build_steps(base, F411_STARTUP_OPTION, startup_test, f411_build_dir(base, startup_test, image),
                             (f'{F411_LINK_OPTION}={image}',))


def f411_lock_path():
    """The F411's own bench lock (bench-f411.lock beside the bench lock), apart from the S3's and the H723's."""
    return bench_lock_module().board_lock_path('f411')


def f411_check_app(mmap, build_dir, startup_test, image='spi', flash='all'):
    """Refuse a build folder configured for another bench mode or another link, a binary its stamp
    does not name, or a bootloader missing or past its region."""
    check_stm32_build_cache(build_dir, F411_STARTUP_OPTION, startup_test, 'F411')
    check_stm32_build_cache(build_dir, F411_LINK_OPTION, image, 'F411', 'link')
    check_stm32_binary(build_dir / F411_APP_BIN, int(mmap['flash']['app']['size_bytes']), 'F411',
                       startup_test=f411_image_name(startup_test, image))
    if flash != 'app-only':
        check_stm32_binary(build_dir / F411_BOOT_BINS[image], int(mmap['flash']['boot']['size_bytes']), 'F411',
                           'bootloader')


# The GNU build ID note: name size 4, 20 bytes of SHA-1, type 3, "GNU\0", then the ID.
GNU_BUILD_ID = struct.pack('<3I', 4, 20, 3) + b'GNU\0'


def f411_app_image(path, image):
    """The app binary of the link `image`, and the first 4 bytes of its GNU build ID, which the console reports."""
    desc = stm32_descriptor(path, 'STM32F411')
    if desc[9] != STM32F411 or desc[IMAGE].rstrip(b'\0') != f'f411_{image}'.encode():
        raise ValueError(f'{path}: the app descriptor is not of the F411 {image} image')
    blob = Path(path).read_bytes()
    note = blob.find(GNU_BUILD_ID)
    if note < 0 or blob.find(GNU_BUILD_ID, note + 1) != -1:
        raise ValueError(f'{path}: expected one GNU build ID')
    start = note + len(GNU_BUILD_ID)
    return descriptor_image(path, desc, 'drivelink_f411_app'), blob[start:start + 4].hex()


def f411_record(app):
    """The installed-image record that names `app` (its size and SHA-256), as the bootloader appends it
    after an install checks out."""
    head = F411_RECORD_MAGIC + bytes([F411_RECORD_FORMAT, 0, 0, 0]) + struct.pack('<I', len(app))
    body = head + hashlib.sha256(app).digest()
    return body + struct.pack('<I', zlib.crc32(body))


def f411_flash_files(mmap, build_dir, image='spi', flash='all', write=True):
    """The (file, origin) writes of a flash, in order: the bootloader, then for `no-record` an erased
    record slot (so the record sector holds none), the app, then for `all` its record, written last.
    A flash cut short may leave an older record: it doesn't match, so the bootloader holds BadImage.
    With `write`, makes the record files in `build_dir`."""
    regions = mmap['flash']
    app = build_dir / F411_APP_BIN
    files = []
    if flash != 'app-only':
        files.append((build_dir / F411_BOOT_BINS[image], regions['boot']['origin']))
    if flash == 'no-record':
        blank = build_dir / F411_NO_RECORD_BIN
        if write:
            blank.write_bytes(b'\xff' * F411_RECORD_BYTES)
        files.append((blank, regions['record']['origin']))
    files.append((app, regions['app']['origin']))
    if flash == 'all':
        record = build_dir / F411_RECORD_BIN
        if write:
            record.write_bytes(f411_record(app.read_bytes()))
        files.append((record, regions['record']['origin']))
    return files


def f411_programmer_args(programmer, port, serial, mmap, files):
    """Write each file at its origin over ROM DFU (STM32_Programmer_CLI erases the sectors a write
    touches), verify each, then start the bootloader at 0x08000000, which checks the record and
    starts the app."""
    args = [programmer, '-c', f'port={port}', f'sn={serial}']
    for path, origin in files:
        args += ['-w', str(path), origin, '-v']
    return args + ['-s', mmap['flash']['boot']['origin']]


def f411_dfu_write(args, programmer, serial, source, mmap, files, log):
    """Write `files` over ROM DFU (or, without any, erase the bootloader). Returns where the board was found."""
    with bench_lock_module().BenchLock(f411_lock_path(), command='bench_fw.py f411'):
        port = f411_select_dfu(list_dfu_devices(programmer, log), serial, args.port)
        log.write(f'F411 DFU device {port}, serial {serial} ({source})\n')
        f411_check_chip(programmer, port, serial, log)
        cmd = (f411_programmer_args(programmer, port, serial, mmap, files) if files else
               f411_erase_boot_args(programmer, port, serial))
        runner.run_step('bench_fw', config.Step('flash', cmd, cwd=F411_FIRMWARE, warning_free=False),
                        log, verbose=False)
    return f'{port} ({serial})'


def f411_swd_write(args, programmer, mmap, files, log):
    """The same over ST-Link. The reset at the end starts the bootloader."""
    with swd_module().open_probe('f411', inventory=bench_port.inventory_path(), programmer=programmer,
                                 allow_powered=args.allow_powered, command='bench_fw.py f411', log=log) as probe:
        if files:
            probe.program(files)
        else:
            boot = mmap['flash']['boot']
            probe.erase_sectors(boot['first_sector'], boot['first_sector'] + boot['sectors'] - 1)
        return f'ST-Link {probe.info}'


def f411_erase_boot_args(programmer, port, serial):
    """Erase the aux bootloader (sectors 0-1) and nothing else, for aux_hil_bench.py's `recover`: the record and
    the app stay, and nothing starts until a recovery or a flash."""
    return [programmer, '-c', f'port={port}', f'sn={serial}', '-e', '[0', '1]']


def f411_connect_args(programmer, port, serial):
    """Connect to the DFU device without writing, so its chip can be checked first."""
    return [programmer, '-c', f'port={port}', f'sn={serial}']


def parse_device_id(text):
    """The chip's device ID that STM32_Programmer_CLI prints on connect (`Device ID : 0x0431`), or None."""
    found = None
    for line in text.splitlines():
        key, _, value = line.partition(':')
        if key.strip().lower() == 'device id':
            try:
                found = int(value.strip(), 16)
            except ValueError:
                return None
    return found


def f411_check_chip(programmer, port, serial, log):
    """Refuse to write unless the DFU device is an STM32F411, whatever its serial says: without an
    inventory nothing else tells an H723 (or another STM32) from the F411."""
    found = parse_device_id(capture(f411_connect_args(programmer, port, serial), log))
    if found is None:
        raise ValueError(f'could not read the chip\'s device ID from the DFU device {port} ({serial}); '
                         'refusing to write it')
    if found != F411_DEV_ID:
        raise ValueError(f'the DFU device {port} ({serial}) has device ID 0x{found:03X}, not an STM32F411 '
                         f'(0x{F411_DEV_ID:03X}); refusing to write the F411 image')


def stm32_inventory_boards(kind=None):
    """The main boards of the configured inventory (of `kind` when given); [] without an inventory."""
    path = bench_port.inventory_path()
    if not path.is_file():
        return []
    names = bench_port.board_names(path)
    if not names:
        raise ValueError(f'{path}: cannot read any [boards.*] inventory entries')
    boards = [bench_port.load(path, name).main for name in names]
    return [board for board in boards if kind is None or board.kind == kind]


def f411_expected_serial(serial, boards):
    """The F411's DFU serial and where it came from: --serial, else the inventory's one F411 entry
    (its dfu_serial, else the serial its UID gives). Refuse a serial an H723 entry's UID gives."""
    f411 = [board for board in boards if board.kind == 'f411']
    h723 = {stm32_dfu_serial(bytes.fromhex(board.device_id)): board.name for board in boards if board.kind == 'h723'}
    if serial is not None:
        found, source = serial.upper(), '--serial'
    elif len(f411) > 1:
        raise ValueError('several F411 boards in the inventory; select one with --serial')
    elif f411:
        board = f411[0]
        found = board.dfu_serial or stm32_dfu_serial(bytes.fromhex(board.device_id))
        source = f'inventory board {board.name}'
    else:
        return None, None
    if found in h723:
        raise ValueError(f'DFU serial {found} ({source}) is the H723 {h723[found]!r}\'s; refusing to flash it '
                         'with the F411 image')
    return found, source


def f411_select_dfu(devices, serial, port=None):
    """The F411's DFU port: the one listed device with `serial`. Without a serial, refuse and list them."""
    if serial is None:
        listed = ', '.join(f'{index} ({found})' for index, found in devices) or 'none'
        raise ValueError(f'cannot tell the F411 from other ROM DFU devices (listed: {listed}). ' + F411_DFU_HELP)
    if not any(found.upper() == serial.upper() for _, found in devices):
        raise ValueError(f'no ROM DFU device with serial {serial} is listed. ' + F411_DFU_HELP)
    index = select_dfu_device(devices, serial)
    if port is not None and port.casefold() != index.casefold():
        raise ValueError(f'--port {port} is not the DFU device with serial {serial} ({index})')
    return index


def run_f411(args):
    image = getattr(args, 'image', 'spi')
    flash = 'no-record' if getattr(args, 'no_record', False) else 'app-only' if getattr(args, 'app_only', False) \
        else 'all'
    erase_boot = getattr(args, 'erase_bootloader', False)
    build = not args.no_build and not erase_boot
    build_dir = f411_build_dir(F411_FIRMWARE, args.startup_test, image)
    try:
        if args.startup_test != 'off' and image == 'i2c_100khz':
            raise ValueError(f'--startup-test {args.startup_test} starts no link: use --image i2c for its bootloader')
        if args.serial is not None and not re.fullmatch(r'[0-9a-fA-F]{12}', args.serial):
            raise ValueError('--serial expects the 12 hex characters `STM32_Programmer_CLI -l usb` lists')
        mmap = f411_memory_map()
        if args.dfu and args.allow_powered:
            raise ValueError('--allow-powered is for ST-Link; ROM DFU connects to no running core')
        if not args.dfu and (args.serial is not None or args.port is not None):
            raise ValueError('--serial and --port name a ROM DFU device: pass --dfu with them. '
                             'ST-Link finds the board by the unique ID in the inventory')
        serial, source = f411_expected_serial(args.serial, stm32_inventory_boards()) if args.dfu else (None, None)
        if args.dry_run:
            programmer = find_stm32_programmer(args.programmer)
            print(f'DRY RUN in {F411_FIRMWARE}')
            if build:
                print(f'cmake -S {F411_FIRMWARE} -B {build_dir} -G Ninja '
                      f'-DCMAKE_TOOLCHAIN_FILE={config.ROOT / "firmware/platforms/stm32/cmake/arm-none-eabi.cmake"} '
                      f'-D{F411_STARTUP_OPTION}={args.startup_test} -D{F411_LINK_OPTION}={image}')
                print(f'cmake --build {build_dir}')
            print(f'lock: {f411_lock_path()}')
            if not args.dfu:
                print('ST-Link: under the locks of all STM32 boards, find the probe whose chip is an STM32F411 with the '
                      "unique ID of the inventory's f411 entry; refuses without one")
                if erase_boot:
                    print('erase the bootloader sectors 0-1 and reset')
                    return 0
                for file, origin in f411_flash_files(mmap, build_dir, image, flash, write=False):
                    print(f'write and verify {file} at {origin}')
                print('reset')
                return 0
            print(subprocess.list2cmdline([programmer, '-l', 'usb']) + '; '
                  + (f'flash the one DFU device with serial {serial} ({source})' if serial
                     else 'refuses: no --serial and no F411 inventory entry'))
            port = args.port or '<its DFU port>'
            print(subprocess.list2cmdline(f411_connect_args(programmer, port, serial or '<serial>'))
                  + f'; refuses unless the device ID is 0x{F411_DEV_ID:03X} (STM32F411)')
            if erase_boot:
                print(subprocess.list2cmdline(f411_erase_boot_args(programmer, port, serial or '<serial>')))
                return 0
            files = f411_flash_files(mmap, build_dir, image, flash, write=False)
            print(subprocess.list2cmdline(f411_programmer_args(programmer, port, serial or '<serial>', mmap, files))
                  + ('' if flash != 'all' else f'; {F411_RECORD_BIN} names the app (size, SHA-256)'))
            return 0
    except (config.Unavailable, ValueError, OSError) as error:
        print(f'FAIL f411: {error}')
        return 1

    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / 'f411.log'
    with path.open('w', encoding='utf-8') as log:
        try:
            programmer = find_stm32_programmer(args.programmer)
            if build:
                for step in f411_build_steps(startup_test=args.startup_test, image=image):
                    runner.run_step('bench_fw', step, log, verbose=False)
            if not erase_boot:
                f411_check_app(mmap, build_dir, args.startup_test, image, flash)
            files = [] if erase_boot else f411_flash_files(mmap, build_dir, image, flash)
            where = (f411_dfu_write(args, programmer, serial, source, mmap, files, log) if args.dfu else
                     f411_swd_write(args, programmer, mmap, files, log))
        except (config.Unavailable, config.Failed, OSError, RuntimeError, ValueError,
                subprocess.SubprocessError) as error:
            log.write(f'FAIL: {error}\n')
            print(f'FAIL f411: {error}\nLog: {path}')
            return 1
    if erase_boot:
        print(f'PASS f411: aux bootloader erased on {where}; its record and app are untouched\nLog: {path}')
        return 0
    written = {'all': 'with its bootloader and record', 'no-record': 'with its bootloader and no record',
               'app-only': 'alone'}[flash]
    print(f'PASS f411: {f411_image_name(args.startup_test, image)} image written {written}, verified and its '
          f'bootloader started on {where}\nLog: {path}')
    return 0


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv[:1] == ['_slot-flash']:
        return slot_flash(argv[1:])
    if argv[:1] == ['_check-config']:   # validate.py's fw-s3-bench
        try:
            check_config(*argv[1:])
        except (config.Failed, OSError) as error:
            print(f'FAIL {error}')
            return 1
        print(f'PASS the {argv[2]} {argv[1]} image settings are on')
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='mode', required=True)
    for mode, help_text in [('bench', 'build isolated bench firmware and flash'),
                            ('normal', "reconfigure, build, verify bench is off and the image's settings, and flash"),
                            ('debug', 'build isolated JTAG debug firmware and flash; restore normal afterward'),
                            ('ota-image', 'build and verify an isolated distinct OTA candidate; never flash'),
                            ('hil-app', 'build the isolated UART test app for the HIL runner')]:
        command = sub.add_parser(mode, help=help_text)
        command.add_argument('--port', default=bench_port.AUTO,
                             help="flash port (default: auto, the board's protocol port from bench.local.toml)")
        command.add_argument('--dry-run', action='store_true',
                             help='show commands and config guard without exporting IDF or flashing')
        if mode in S3_MODES:
            command.add_argument('--image', choices=s3_images.IMAGES, default=DEFAULT_IMAGE,
                                 help=f'ESP32-S3 image to build (default: {DEFAULT_IMAGE}); '
                                      'each image builds in its own directory')

    h723_cmd = sub.add_parser('h723', help='build and flash STM32H723 loader/app over ROM USB DFU or OTA')
    h723_cmd.add_argument('--port', help='STM32_Programmer_CLI port (default: USB1)')
    h723_cmd.add_argument('--via-port', metavar='COMx',
                          help="flash the running board on this CDC port: with --app-only over OTA when its "
                               "app takes it, otherwise reboot it into ROM DFU and flash the DFU device whose "
                               "serial matches the board's UID")
    h723_cmd.add_argument('--dfu', action='store_true',
                          help='with --via-port --app-only, always use reboot-to-loader and DFU, never OTA '
                               '(--no-start also keeps DFU, because OTA always reboots)')
    h723_cmd.add_argument('--cli', help='drivelink-cli for --via-port (default: the host superbuild)')
    h723_cmd.add_argument('--programmer', help='path to STM32_Programmer_CLI executable')
    mode_group = h723_cmd.add_mutually_exclusive_group()
    mode_group.add_argument('--loader-only', action='store_true', help='flash only sector-0 loader')
    mode_group.add_argument('--app-only', action='store_true', help='flash only sectors 1-7 app')
    mode_group.add_argument('--read-option-bytes', action='store_true',
                            help='read-only option bytes display (-ob displ; never writes)')
    erase_group = h723_cmd.add_mutually_exclusive_group()
    erase_group.add_argument('--erase', action='store_true',
                             help='erase only the target slot sectors before flashing')
    erase_group.add_argument('--erase-all', action='store_true',
                             help='full chip erase (-e all) before flashing (for --loader-only / full flash)')
    start_group = h723_cmd.add_mutually_exclusive_group()
    start_group.add_argument('--start', dest='start', action='store_true',
                             help='jump to loader (-s) after flashing (default)')
    start_group.add_argument('--no-start', dest='start', action='store_false',
                             help='skip -s after flashing and prompt for physical NRST')
    h723_cmd.set_defaults(start=True)
    h723_cmd.add_argument('--startup-test', choices=H723_STARTUP_TESTS, default='off',
                          help='choose a separate test app for the unloaded bench')
    h723_cmd.add_argument('--no-build', action='store_true', help='skip CMake configure/build')
    h723_cmd.add_argument('--dry-run', action='store_true', help='show commands without building or flashing')

    f411_cmd = sub.add_parser('f411', help='build the F411 Black Pill app and flash its bus\'s bootloader, the app '
                                           'and its record over ST-Link, or with --dfu over ROM USB DFU')
    f411_cmd.add_argument('--dfu', action='store_true',
                          help='write over ROM USB DFU: put the board in DFU first (hold BOOT0, press NRST)')
    f411_cmd.add_argument('--serial', help='with --dfu: the serial `STM32_Programmer_CLI -l usb` lists for the F411 '
                                           '(default: its bench.local.toml entry)')
    f411_cmd.add_argument('--port', help='with --dfu: STM32_Programmer_CLI port (USBn); must be the device with the '
                                         'serial')
    f411_cmd.add_argument('--allow-powered', action='store_true',
                          help='connect over ST-Link although the inventory declares a motor or driver supply; an '
                               'agent passes it only after the user\'s yes')
    f411_cmd.add_argument('--programmer', help='path to STM32_Programmer_CLI executable')
    f411_cmd.add_argument('--image', choices=F411_LINK_IMAGES, default='spi',
                          help='the aux link the image runs (default: spi): i2c at 400 kHz or i2c_100khz, '
                               'each built in its own folder (build/i2c, build/i2c-100khz)')
    f411_cmd.add_argument('--startup-test', choices=F411_STARTUP_TESTS, default='off',
                          help='hang: the IWDG test image, built in its own folder; with --image i2c it '
                               'gets the I2C bootloader')
    f411_written = f411_cmd.add_mutually_exclusive_group()
    f411_written.add_argument('--no-record', action='store_true',
                              help='write the bootloader and the app but no record: the bootloader holds (B3)')
    f411_written.add_argument('--app-only', action='store_true',
                              help='write the app alone, keeping the bootloader and the record (B3: a record '
                                   'for another image holds as a bad image)')
    f411_written.add_argument('--erase-bootloader', action='store_true',
                              help='only erase the aux bootloader (sectors 0-1), for aux_hil_bench.py --case recover')
    f411_cmd.add_argument('--no-build', action='store_true', help='skip CMake configure/build')
    f411_cmd.add_argument('--dry-run', action='store_true', help='show commands without building or flashing')

    fix_cmd = sub.add_parser('fixture', help='build and flash the RP2350 Pico 2 HIL fixture via picotool')
    fix_cmd.add_argument('--via-port', metavar='COMx',
                         help='send HELLO + REBOOT_TO_BOOTSEL over fixture CDC before flashing')
    fix_cmd.add_argument('--serial', help='16-hex PICOBOOT serial, required for flashing')
    fix_cmd.add_argument('--expected-board-id', help='optional 16-hex board identity, must agree with --serial')
    fix_cmd.add_argument('--picotool', help='path to picotool executable')
    fix_cmd.add_argument('--build-only', action='store_true', help='build fixture UF2 without flashing')
    fix_cmd.add_argument('--no-build', action='store_true', help='skip CMake configure/build')
    fix_cmd.add_argument('--dry-run', action='store_true', help='show commands without building or flashing')
    args = parser.parse_args(argv)
    if args.mode == 'fixture':
        if not args.build_only:
            if not args.serial or not re.fullmatch(r'[0-9a-fA-F]{16}', args.serial):
                print('FAIL fixture: flashing requires --serial with 16 hex characters')
                return 1
            if args.expected_board_id is not None and args.expected_board_id.lower() != args.serial.lower():
                print('FAIL fixture: --expected-board-id must match --serial')
                return 1
            args.serial = args.serial.upper()
        if args.via_port is not None:
            args.via_port = args.via_port.strip()
            if not args.via_port:
                print('FAIL fixture: --via-port requires a nonempty CDC port')
                return 1
        if args.build_only and args.via_port is not None:
            print('FAIL fixture: --build-only cannot be combined with --via-port')
            return 1
        return run_fixture(args)
    if args.mode == 'f411':
        return run_f411(args)
    if args.mode == 'h723':
        if args.via_port is not None:
            args.via_port = args.via_port.strip()
            if not args.via_port:
                print('FAIL h723: --via-port requires a nonempty CDC port')
                return 1
        if args.via_port is not None and args.port is not None:
            print('FAIL h723: --via-port finds the DFU device itself; do not also pass --port')
            return 1
        if args.via_port is not None and args.read_option_bytes:
            print('FAIL h723: --via-port is for flashing; read option bytes with --port')
            return 1
        if args.dfu and (args.via_port is None or not args.app_only):
            print('FAIL h723: --dfu chooses DFU over OTA for --via-port --app-only; '
                  'plain --port and full flashes are always DFU')
            return 1
        return run_h723(args)
    if args.mode == 'hil-app':
        if args.dry_run:
            print(f'DRY RUN in {HIL_APP}: idf.py -B build -D SDKCONFIG=build/sdkconfig reconfigure build')
            return 0
        OUT.mkdir(parents=True, exist_ok=True)
        try:
            image = build_app('hil-app', OUT / 'hil-app.log')
        except (config.Unavailable, config.Failed, OSError, ValueError) as exc:
            print(f'FAIL hil-app: {exc}')
            return 1
        print(f'PASS hil-app: {image.path} ({image.elf_sha})')
        return 0
    image = args.image
    options = idf_options(args.mode, image)
    folder = FIRMWARE / build_dir(args.mode, image)
    actions = ['build'] if args.mode == 'bench' else ['reconfigure', 'build']
    build = [*options, *actions]
    if args.mode != 'ota-image':  # the only mode here that never flashes
        try:
            args.port = bench_port.resolve(args.port, esp32s3=True)
        except config.Unavailable as error:
            print(f'FAIL {args.mode}: {error}')
            return 2
    flash = [*options, '-p', args.port, 'flash']
    name = f'{args.mode} --image {image}'
    if args.dry_run:
        print(f'DRY RUN in {FIRMWARE}')
        print('idf.py ' + ' '.join(f'"{a}"' if ';' in a else a for a in build))
        print(f'Check generated sdkconfig.h: image {image}, bench {args.mode == "bench"}, '
              f'XiP {s3_images.IMAGES[image] is not None}, debug {args.mode == "debug"}')
        if args.mode != 'ota-image':
            print('idf.py ' + ' '.join(f'"{a}"' if ';' in a else a for a in flash))
        return 0

    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / f'{args.mode}-{image}.log'
    with path.open('w', encoding='utf-8') as log:
        try:
            if args.mode != 'ota-image':
                check_bench_access(args.mode, image)  # before the build, so a refusal costs nothing
            env = toolchains.idf_env()
            idf = str(Path(env['IDF_PATH']) / 'tools' / 'idf.py')
            commands = [('build', build)] if args.mode == 'ota-image' else [('build', build), ('flash', flash)]
            for title, command in commands:
                step = config.Step(title, ['python', idf, *command], cwd=FIRMWARE,
                                   env=env, warning_free=(title == 'build'))
                if title == 'flash':
                    check_config(args.mode, image)  # fail closed, before opening the port
                    log.write(f'CONFIG_CORE_BENCH_CRASH and the {image} image settings verified for {args.mode}\n')
                    lock = bench_lock_module()
                    with lock.BenchLock(lock.bench_lock_path(), command=f'bench_fw.py {name}'):
                        runner.run_step('bench_fw', step, log, verbose=False)
                else:
                    runner.run_step('bench_fw', step, log, verbose=False)
            if args.mode == 'ota-image':
                check_config(args.mode, image)
        except (config.Unavailable, config.Failed, OSError, RuntimeError, ValueError,
                subprocess.SubprocessError) as error:
            log.write(f'FAIL: {error}\n')
            print(f'FAIL {name}: {error}\nLog: {path}')
            return 1
    result = f'image: {folder / "drivelink_v2.bin"}' if args.mode == 'ota-image' else f'flashed {args.port}'
    print(f'PASS {name}: built, config checked, {result}\nLog: {path}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
