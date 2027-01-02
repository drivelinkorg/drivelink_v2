#!/usr/bin/env python3
"""Run nine smoke tests on the real ESP32-S3 images in Espressif's QEMU: the check `qemu-s3`.

    python3 tools/qemu_s3.py --cli PATH                    # all nine
    python3 tools/qemu_s3.py --cli PATH --only capture ota
    python3 tools/qemu_s3.py --cli PATH --release DIR --bench DIR --jobs 1
    python3 tools/qemu_s3.py --check                       # only whether this system can run them

    hardware    host/test/hardware_smoke.py                     generic release image
    capture     host/test/capture_smoke.py --expect-psram       generic release image
    ota         host/test/ota_smoke.py                          release image, then the bench image as its update
    safe-mode   firmware/test/uart_comm/smoke_core_firmware.py  generic bench image
    older       host/test/older_core_smoke.py                   the released v0.3.2, then the release image as its update
    cable-*     host/test/cable_qemu_smoke.py                   the release package through the ROM's serial loader

The release image is the newest package that `fw-s3-package` left in build/firmware, the
bench image the build of `fw-s3-bench`. The program's version and hash are in
tools/qemu_s3.json: the first run downloads it to ~/.cache/drivelink/qemu-xtensa, and no
other QEMU is ever started. v0.3.2 comes the same way from its release, by tools/qemu_s3_older.json.

The cable tests take drivelink-cli-test, which is built beside the CLI: the shipped one opens no TCP port for a cable.

Each test gets its own QEMU with its own copy of the flash. No test is repeated. Of a failed
one, its output, the CLI transcript and QEMU's messages stay in build/qemu-s3/<test>/.
What a pass doesn't show is in docs/qemu.md. Linux on x86-64 only; on Windows,
`validate.py --only qemu-s3` runs it in WSL. Needs pyserial.

Exit 0 when every test passed, 1 when one failed, 2 when something is missing.
"""
import ctypes
import dataclasses
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile

import emulator_run
from emulator_run import POLL_S, SIGNALS, Failed, Missing, last_line, reserved_port  # noqa: F401  (SIGNALS: its tests)
from pinned_download import install
import s3_images

ROOT = Path(__file__).resolve().parent.parent
PINS = Path(__file__).resolve().with_name('qemu_s3.json')
OLDER_PINS = Path(__file__).resolve().with_name('qemu_s3_older.json')
PACKAGES = ROOT / 'build/firmware'
BENCH_BUILD = s3_images.TARGET / 'build_bench'
OUT = ROOT / 'build/qemu-s3'

FLASH_BYTES = 4 << 20       # the flash size of every image (tools/s3_images.py)
# How many tests run at once. Each keeps almost one CPU busy, and on an overloaded machine a command comes later
# than the firmware's 1 s command watchdog allows.
JOBS = 2
BOOT_LIMIT_S = 60           # until the device answers; it takes about 2 s
PROBE_LIMIT_S = 10          # for one question to it
STOP_LIMIT_S = emulator_run.STOP_LIMIT_S
# The Ubuntu packages of the libraries that the program loads and a small system lacks.
LIBRARIES = {'libgcrypt.so.20': 'libgcrypt20', 'libglib-2.0.so.0': 'libglib2.0-0', 'libpixman-1.so.0': 'libpixman-1-0',
             'libSDL2-2.0.so.0': 'libsdl2-2.0-0', 'libslirp.so.0': 'libslirp0', 'libz.so.1': 'zlib1g'}


# --- The images ----------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Image:
    name: str
    folder: Path
    parts: tuple        # ((offset, file), ...) as the build recorded them, by offset
    flash_bytes: int = FLASH_BYTES

    @property
    def app(self):
        """The app, which is the last part: its OTA slots follow everything else."""
        return self.parts[-1][1]

    @property
    def package(self):
        """The zip of a release package, which the build leaves beside its folder."""
        return self.folder.with_name(f'{self.folder.name}.zip')


def read_image(name, folder, flash_bytes=FLASH_BYTES):
    """The image in a release package (flash_args.json) or in a build folder (flasher_args.json)."""
    found = next((folder / file for file in ('flash_args.json', 'flasher_args.json') if (folder / file).is_file()), None)
    if found is None:
        raise Missing(f'the {name} image is not in {folder}: run python tools/validate.py --only '
                      f'{"fw-s3-package" if name == "release" else "fw-s3-bench"} --force')
    try:
        args = json.loads(found.read_text(encoding='utf-8'))
        size = args['flash_settings']['flash_size']
        parts = sorted((int(offset, 0), folder / file) for offset, file in args['flash_files'].items())
    except (AttributeError, KeyError, TypeError, ValueError) as error:
        raise Missing(f'{found}: not a list of flash parts ({type(error).__name__}: {error})') from None
    if size != f'{flash_bytes >> 20}MB' or not parts:
        raise Missing(f'{found}: expected the parts of a {flash_bytes >> 20}MB flash, found {len(parts)} for {size}')
    return Image(name, folder, tuple(parts), flash_bytes)


def flash_image(image):
    """The content of the whole flash: each part at its offset and 0xFF, erased flash, between them."""
    flash, end, before = bytearray(b'\xff' * image.flash_bytes), 0, None
    for offset, path in image.parts:
        try:
            data = path.read_bytes()
        except OSError as error:
            raise Missing(f'the {image.name} image: {error}') from None
        if offset < end:
            raise Missing(f'the {image.name} image: {path.name} at {offset:#x} overlaps {before}, which ends at {end:#x}')
        if offset + len(data) > image.flash_bytes:
            raise Missing(f'the {image.name} image: {path.name} at {offset:#x} ends at {offset + len(data):#x}, '
                          f'outside the flash of {image.flash_bytes:#x} bytes')
        flash[offset:offset + len(data)] = data
        end, before = offset + len(data), path.name
    return bytes(flash)


def older_image(home=None):
    """The pinned release with an older core version, downloaded when it isn't there."""
    pin = json.loads(OLDER_PINS.read_text(encoding='utf-8'))
    folder = (home or Path.home()) / '.cache/drivelink/older-firmware' / pin['version']

    def unpack(archive, out):
        with zipfile.ZipFile(archive) as package:
            package.extractall(out)
    install(folder / 'flash_args.json', folder, unpack, pin['url'], pin['sha256'], 'tools/qemu_s3_older.json')
    return read_image('older', folder, pin['flash_mb'] << 20)


def newest_package(folder=None):
    """The newest package of the generic image, in the folder where fw-s3-package writes them."""
    folder = folder or PACKAGES
    found = [path.parent for path in folder.glob(f'drivelink-firmware-*-{s3_images.name("generic")}/flash_args.json')]
    return max(found, key=lambda path: (path / 'flash_args.json').stat().st_mtime, default=folder)


# --- The tests -----------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Test:
    name: str
    script: str
    image: str          # the one in the flash at the start; 'blank' is an erased flash
    link: str           # 'tcp', 'pty' for a script that opens a serial port, or 'own' for one that starts QEMU by itself
    limit_s: int        # far above what it takes on CI's machine: 104 s for ota, about a minute for a cable test, 8, 24 and 7 s for the others
    arguments: object   # (the CLI, where the device answers, {name: Image}) -> the script's arguments


TESTS = (
    Test('ota', 'host/test/ota_smoke.py', 'release', 'tcp', 480, lambda cli, device, images: [
        '--cli', cli, '--endpoint', device, '--baseline', images['release'].app, '--candidate', images['bench'].app]),
    Test('hardware', 'host/test/hardware_smoke.py', 'release', 'tcp', 120, lambda cli, device, images: [
        '--cli', cli, '--port', device]),
    # Over TCP it doesn't judge the timing of the control loop, which QEMU can't show.
    Test('capture', 'host/test/capture_smoke.py', 'release', 'tcp', 120, lambda cli, device, images: [
        '--cli', cli, '--endpoint', device, '--expect-psram']),
    Test('safe-mode', 'firmware/test/uart_comm/smoke_core_firmware.py', 'bench', 'pty', 120, lambda cli, device, images: [
        '--port', device, '--safe-mode']),
    Test('older', 'host/test/older_core_smoke.py', 'older', 'tcp', 360, lambda cli, device, images: [
        '--cli', cli, '--endpoint', device, '--candidate', images['release'].app]),
    *(Test(f'cable-{case}', 'host/test/cable_qemu_smoke.py', image, 'own', 360, lambda cli, device, images, case=case: [
        case, '--cli', cli.with_name('drivelink-cli-test'), '--package', images['release'].package])
      for case, image in (('parts', 'release'), ('blank', 'blank'), ('settings', 'bench'), ('erase', 'release'))),
)   # the longest first, so that it doesn't run alone at the end


# --- The programs --------------------------------------------------------------

def check_system():
    """Raise Missing with what this system lacks, without the pinned QEMU."""
    if (platform.system(), platform.machine()) != ('Linux', 'x86_64'):
        raise Missing(f'the pinned QEMU is for Linux on x86-64, not {platform.system()} on {platform.machine()}; on Windows '
                      'run python tools/validate.py --only qemu-s3, which uses WSL')
    try:
        import serial  # noqa: F401  (only whether it is there: the safe-mode test opens a port)
    except ImportError:
        raise Missing(f'{sys.executable} has no pyserial: sudo apt-get install python3-serial') from None
    lacking = []
    for library in LIBRARIES:
        try:
            ctypes.CDLL(library)
        except OSError:
            lacking.append(library)
    if lacking:
        raise Missing(f'QEMU needs {", ".join(lacking)}: sudo apt-get install '
                      + ' '.join(sorted(LIBRARIES[library] for library in lacking)))


def program(home=None):
    """The pinned QEMU, downloaded when it isn't there."""
    pin = json.loads(PINS.read_text(encoding='utf-8'))
    folder = (home or Path.home()) / '.cache/drivelink/qemu-xtensa' / pin['version']

    def unpack(archive, out):
        with tarfile.open(archive) as tar:
            tar.extractall(out, filter='data')
    return install(folder / 'qemu/bin/qemu-system-xtensa', folder, unpack, pin['url'], pin['sha256'], 'tools/qemu_s3.json')


def check_program(qemu):
    """Raise Missing with the libraries and their packages when the program doesn't start."""
    try:
        done = subprocess.run([qemu, '--version'], capture_output=True, text=True, errors='replace', timeout=30)
        problem = done.returncode and ((done.stderr or done.stdout).strip() or f'it ended with {done.returncode}')
    except (OSError, subprocess.TimeoutExpired) as error:
        problem = str(error)
    if not problem:
        return
    try:
        listed = subprocess.run(['ldd', qemu], capture_output=True, text=True, errors='replace').stdout
    except OSError:
        listed = ''
    libraries = re.findall(r'^\s*(\S+) => not found', listed, re.MULTILINE)
    if not libraries:
        raise Missing(f'{qemu} does not start: {problem}')
    packages = sorted({LIBRARIES[library] for library in libraries if library in LIBRARIES})
    raise Missing(f'{qemu} does not start without {", ".join(libraries)}'
                  + (f': sudo apt-get install {" ".join(packages)}' if packages else ''))


def command_line(qemu, flash, serial):
    """The command line of the trial (plans/simulation/audit-external-tools.md, T-1): an S3 with 8 MB of octal PSRAM."""
    return [str(qemu), '-display', 'none', '-monitor', 'none', '-machine', 'esp32s3', '-m', '8M',
            '-global', 'driver=ssi_psram,property=is_octal,value=true',
            '-drive', f'file={flash},if=mtd,format=raw', '-serial', serial]


def loader_options(fuses):
    """What makes a start with command_line() one with BOOT held: the ROM waits for a flashing tool.

    `fuses` is a file for the emulated eFuses. Bits 132 and 159 switch the download over USB off, which QEMU doesn't have:
    the ROM waits for it too, and crashes in most starts (distribution/DU1). Only a file of QEMU: never on a board."""
    content = bytearray(1024)
    content[16], content[19] = 0x10, 0x80
    fuses.write_bytes(content)
    return ['-global', 'driver=esp32s3.gpio,property=strap_mode,value=0x00',
            '-drive', f'file={fuses},if=none,format=raw,id=efuse', '-global', 'driver=nvram.esp32s3.efuse,property=drive,value=efuse']


def started(argv, output, **options):
    return emulator_run.started(argv, output, STOP_LIMIT_S, **options)


# --- One test ------------------------------------------------------------------

class Run(emulator_run.Runs):
    """What the tests of one run share."""

    def __init__(self, qemu, cli, images, out):
        super().__init__(out)
        self.qemu, self.cli = qemu, cli
        self.images = images        # {name: Image}


def pty_of(run, qemu, messages):
    """The serial port that QEMU made, from its message."""
    deadline = time.monotonic() + BOOT_LIMIT_S
    while time.monotonic() < deadline:
        found = re.search(r'char device redirected to (\S+)', messages.read_text(encoding='utf-8', errors='replace'))
        if found:
            return found.group(1)
        if run.wait(qemu, POLL_S) is not None:
            break
    raise Failed(f'QEMU gave no serial port: {last_line(messages)}')


def wait_for_answer(run, qemu, endpoint, folder):
    """Ask for the device's identity until it answers."""
    deadline = time.monotonic() + BOOT_LIMIT_S
    probe = folder / 'probe.txt'
    while True:
        with started([run.cli, '--endpoint', endpoint, '--json', 'info'], probe) as asked:
            if run.wait(asked, PROBE_LIMIT_S) == 0:
                probe.unlink()
                return
        if qemu.poll() is not None:
            raise Failed(f'QEMU ended with {qemu.returncode}: {last_line(folder / "qemu.txt")}')
        if time.monotonic() >= deadline:
            raise Failed(f'the device did not answer within {BOOT_LIMIT_S} s: {last_line(probe)}')
        time.sleep(POLL_S)


def smoke_env(folder):
    """The smoke test's environment: a transcript of every CLI call, and nothing of a bench run."""
    env = {name: value for name, value in os.environ.items() if not name.startswith('DRIVELINK_HIL_')}
    return {**env, 'DRIVELINK_HIL_CLI_LOG': str(folder / 'cli.jsonl'), 'PYTHONUNBUFFERED': '1'}


def run_test(run, test, flash):
    """Run one test in a QEMU of its own. Failed says why it didn't pass."""
    folder = run.out / test.name
    messages = folder / 'qemu.txt'
    with tempfile.TemporaryDirectory(prefix=f'drivelink-qemu-{test.name}-') as scratch, reserved_port() as port:
        copy = Path(scratch) / 'flash.bin'
        copy.write_bytes(flash)
        serial = 'pty' if test.link == 'pty' else f'tcp:127.0.0.1:{port},server,nowait'
        if test.link == 'own':
            own = ['--flash', copy, '--port', port, '--qemu', json.dumps(command_line(run.qemu, copy, serial)),
                   '--loader', json.dumps(loader_options(Path(scratch) / 'fuses.bin'))]
            return play(run, test, folder, None, own)
        with started(command_line(run.qemu, copy, serial), messages) as qemu:
            device = pty_of(run, qemu, messages) if test.link == 'pty' else f'tcp://127.0.0.1:{port}'
            wait_for_answer(run, qemu, f'serial://{device}' if test.link == 'pty' else device, folder)
            return play(run, test, folder, device, qemu=qemu)


def play(run, test, folder, device, more=(), qemu=None):
    """Run the script of one test. Failed says why it didn't pass."""
    output = folder / 'output.txt'
    argv = [sys.executable, ROOT / test.script, *test.arguments(run.cli, device, run.images), *more]
    with started(argv, output, cwd=ROOT, env=smoke_env(folder)) as smoke:
        code = run.wait(smoke, test.limit_s)
    if code == 0:
        return
    reason = f'over its limit of {test.limit_s} s' if code is None else last_line(output)
    if qemu and qemu.poll() is not None:
        reason += f'; QEMU ended with {qemu.returncode}'
    raise Failed(reason)


# --- The run -------------------------------------------------------------------

def run_all(run, tests, jobs):
    """Run every test, also after a failure. Returns the names of those that failed."""
    flash = {name: b'\xff' * FLASH_BYTES if name == 'blank' else flash_image(run.images[name]) for name in {test.image for test in tests}}
    return run.run_all(tests, jobs, lambda test: run_test(run, test, flash[test.image]),
                       lambda test: f'{test.name:<10} {Path(test.script).name:<24}', ('output.txt', 'probe.txt'))


def main(argv=None):
    names = [test.name for test in TESTS]
    parser = emulator_run.arguments(__doc__, names, JOBS, OUT)
    parser.add_argument('--release', type=Path, help='a package or build of the generic image (default: the newest in build/firmware)')
    parser.add_argument('--bench', type=Path, default=BENCH_BUILD, help='the build of the generic bench image')
    args = parser.parse_args(argv)
    if args.jobs < 1:
        parser.error('--jobs must be at least 1')
    if not args.cli and not args.check:
        parser.error('--cli is required')
    tests = [test for test in TESTS if not args.only or test.name in args.only]

    def play():
        check_system()
        if args.check:
            return 0
        cli = args.cli.resolve()
        if not cli.is_file():
            raise Missing(f'{cli} not found: build drivelink-cli first')
        images = {'release': read_image('release', (args.release or newest_package()).resolve()),
                  'bench': read_image('bench', args.bench.resolve())}
        if any(test.image == 'older' for test in tests):
            images['older'] = older_image()
        for needed in {argument for test in tests if test.link == 'own' for argument in test.arguments(cli, None, images)[2::2]}:
            if not needed.is_file():
                raise Missing(f'{needed} not found: the cable tests need the zip of the release package, and drivelink-cli-test')
        qemu = program()
        check_program(qemu)
        emulator_run.end_on_signals()
        print(f'Testing {images["release"].folder.name} and {images["bench"].folder.name}, {args.jobs} at a time', flush=True)
        failed = run_all(Run(qemu, cli, images, args.out.resolve()), tests, args.jobs)
        emulator_run.summary(tests, failed)
        return 1 if failed else 0
    return emulator_run.exit_code('qemu_s3', play)


if __name__ == '__main__':
    sys.exit(main())
