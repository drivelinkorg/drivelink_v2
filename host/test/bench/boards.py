"""One adapter for each main board: what the HIL cases, `conftest.py` and `tools/hil.py` need to know about it.

A case names capabilities, not boards. It runs on every main that has them, unless the coverage ledger
(`bench.ledger`) has a gap for that board (hw_tests/D-21, hw_tests/D-64). A new main adds an adapter here and an entry
in the inventory; `host/test/bench/README.md` describes the members.

The build and flash members import the modules in `tools/` when they are called. Only the runner calls them:
its directory must not be on the search path of the harness for good (`bench.lock`).
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
from pathlib import Path
import shutil
import time

from . import h723_pins, swd
from .cli import CdcDevice, Device
from .endpoints import as_endpoint
from .evidence import read_json, write_json
from .fixture import (
    H723_CAP_DIR,
    H723_CAP_PWM,
    H723_CAP_PWMB,
    H723_CAP_SERVO,
    TARGET_H723,
    TARGET_MAIN_S3,
    Capability as FixtureCapability,
)
from .inventory import RESERVED_GPIOS, PortUnavailable
from .lock import board_lock_path
from .measured_fixture import SAFETY_PWM_HZ, FixtureProfile, open_uart_client, open_usb_client
from .swd_dump import loader_copying, read_boot_record, summarize, take_dump

DEFAULT_KIND = 'esp32s3'  # the main of an inventory or a record that names no kind

# What a case may need from the main board, beside the equipment tags of the inventory.
CAPABILITIES = {
    'two-cores': 'control loops can be placed on either of two cores',
    'uart-rate': 'the host link has a baud rate that can change in a trial',
    'uart-app': 'the UART transport test app exists for the board',
    'mcpwm-pool': 'motor PWM comes from MCPWM units on any GPIO',
    'ledc-pool': 'servo PWM comes from LEDC channels on any GPIO',
    'shared-timers': 'PWM outputs, servos and encoders share timers with fixed pins',
    'loader': 'a DriveLink loader installs, rolls back and holds, seen through the fixture',
    'fixture-stall-reset': 'a qualified fixture can reset an intentional loop stall',
    'usb-link': 'the host link is the USB device of the MCU',
    'image-variants': 'the normal firmware is also built as the generic image',
}


@dataclass(frozen=True)
class Identity:
    """GET_INFO's identity fields, as every image of the board reports them."""
    mcu: int
    cores: int
    board: int
    transport: int
    image: str  # what the image name starts with
    name: str


@dataclass(frozen=True)
class Build:
    """How the runner builds an image: the `bench_fw` mode, and the S3 image it is built on."""
    mode: str
    firmware: str | None = None


def file_sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


@dataclass(frozen=True)
class CrashRecords:
    """What GET_CRASH_RECORD holds on a board, where the boards differ."""
    panic_cause: int = 0  # fault status bits after a BenchCrash; 0: the board records no cause
    watchdog_names_task: bool = False  # a watchdog reset leaves a task's name and no PC


class Board:
    """The defaults: a main with a fixed serial port and nothing special."""

    kind: str
    target: str  # the name a run gives it (hw_tests/D-19)
    title: str
    identity: Identity
    project: str  # what a production image of the board is called in its own description
    capabilities: frozenset[str] = frozenset()
    # Runner image -> build, in the order a run uses them. `normal` is what a run restores, `bench` has
    # fault injection (hw_tests/D-65).
    images: dict[str, Build] = {}
    pools: dict[str, tuple[int, ...]] = {}  # GPIOs a pool case may draw from, before the inventory's `unconnected`
    refused_gpio: int  # a pin the board reserves, so SET refuses it with GpioNotAllowed
    raw_baud = 921600
    crash_records = CrashRecords()
    # Limits of the shared cases. A board that sets another one says why beside it.
    min_capture_bytes = 32 * 1024  # what GET_INFO's `capture_capacity` must reach
    # The tasks of every image beside the loops: each keeps the free stack of `bench.stacks`.
    fixed_tasks = frozenset({'main', 'link_rx', 'link_tx', 'diag', 'timer', 'core_cfg'})
    stall_ms = 2000  # BenchStall of the motor stall case
    # With a second core STATUS arrives during the stall, so it shows that the monitor disarmed and not the loop.
    status_during_stall = True
    # From a BenchStall to the boot after one watchdog reset, at most. None: not measured yet, so not checked.
    one_reset_s: float | None = None
    # Producer/consumer pairs (2 linked values each) in smoke_sources_firmware.py.
    source_pairs = 8
    lock_env: str
    stack_baseline: str  # in host/test/hil/
    stack_images: tuple[str, ...]
    conformance_target: str  # the row of `_conformance.EXPECTED_UNREGISTERED`
    fixture_profile: FixtureProfile
    vdev_board: str  # vdev's `--board` with the profile of this main
    # The UART link that vdev runs this profile on, if the main's own link is USB: vdev takes the end of a TCP
    # connection for a pulled cable and disarms (simulation/D-60), and each CLI call is a connection.
    vdev_uart_pins: tuple[int, ...] = ()
    fixture_capabilities = FixtureCapability(0)  # beside those that every measured run needs
    # The logical slot is only a generation bit: an install that the loader finished alone may have moved it.
    logical_slot = False
    keeps_port = True  # the serial port stays when the board reboots
    checks_identity = True  # GET_INFO's MCU and board are compared, not only the device ID
    checks_every_case = False  # direct pytest checks the board before every case, not only before one that drives pins
    reboot_before_tests = False  # also when the image already runs (hw_tests/D-60)
    recovery_cases: str | None = None  # node ID prefix of the cases that need the recovery images
    drives_only_bare = False  # a case that drives pins may need no equipment; collection refuses it otherwise
    missing_port_note: str | None = None
    has_swd = False  # an ST-Link can reach it: it has `dump` and `rescue`
    # What a run adds to the time of its cases, for `hil.py list` and a run's plan. Measured, in
    # plans/hw_tests/performance-audit.md: the checks around a case, and building and writing an image.
    case_overhead_s: float
    image_overhead_s: float

    def lacks(self, needs):
        """The capabilities among `needs` that the board doesn't have."""
        return [name for name in needs if name in CAPABILITIES and name not in self.capabilities]

    def is_recovery(self, nodeid):
        return self.recovery_cases is not None and nodeid.startswith(self.recovery_cases)

    def module_pins(self, type_name, params, required, free):
        """Pins for the GPIO `params` of a module type from the `free` ones, by parameter, or None when they
        don't cover the first `required`. Parameters past those stay out when the pins run out."""
        return dict(zip(params, free, strict=False)) if len(free) >= required else None

    def module_units(self, type_name, pins):
        """The unit parameters of a module type on `pins` (by parameter)."""
        raise NotImplementedError

    def fixture_client(self, inventory, port):
        """Open the target's raw client during a measured fixture case."""
        raise NotImplementedError

    def fixture_servo_units(self, pin):
        """The servo's timer or timer/channel parameters for a fixture pin."""
        raise NotImplementedError

    def raw_args(self, port, device_id):
        """The arguments of a raw smoke in `firmware/test/uart_comm/` for this board: how to reach it, and
        the identity it must report. A port that goes away at a reboot is found by the device ID."""
        found = self.identity
        return [*(('--port', port) if self.keeps_port else ('--uid', device_id)),
                '--baud', str(self.raw_baud), '--identity',
                f'{found.mcu},{found.cores},{found.board},{found.transport},{found.image}']

    def crash_args(self):
        """The arguments of `smoke_safety_firmware.py --bench`: what this board's crash records hold."""
        records = self.crash_records
        return [*(('--panic-cause', f'{records.panic_cause:#x}') if records.panic_cause else ()),
                *(('--watchdog-names-task',) if records.watchdog_names_task else ())]

    def device(self, cli, board, port=None, **kwargs):
        """The CLI on the inventory's `board`. `port` is where it was found."""
        kwargs.pop('inventory', None)
        return Device(cli, as_endpoint(port or board.protocol.resolve()), **kwargs)

    # The runner's side: `directory` is the run folder.

    def build(self, directory, wanted, begin, *, recovery=False):
        """Build `normal` and the `wanted` images into the run folder and return them by name.

        `begin(image, text)` is called before each build and may end the run there. `recovery` adds what
        the recovery cases need.
        """
        raise NotImplementedError

    def build_ota_candidate(self, directory, baseline, begin):
        """Build the image that the OTA case installs beside the image `baseline` into the run folder and return it."""
        raise NotImplementedError

    def artifacts(self, directory):
        """The digests of the files a recovery needs, for the recovery record."""
        raise NotImplementedError

    def check_artifacts(self, directory, record):
        """Refuse a recovery with files that differ from the record."""
        raise NotImplementedError

    def read_image(self, path):
        raise NotImplementedError

    def flash(self, board, device, port, directory, artifacts, logfile, lock, images=('normal',)):
        """The writer: `write(slot, image)` returns the slot the board runs then, or None for the same one.

        `artifacts` holds the digests as built: those of `artifacts()` in a run, the record in a recovery.
        `images` names the images just built that it may write; a recovery writes only the normal one.
        """
        raise NotImplementedError

    def reach_for_restore(self, flash, inventory, lock, logfile, *, mutated, reset, may_pulse, note=print):
        """Prepare a board that may not answer for a restore. Returns whether the fixture reset it.

        `reset`: whether the fixture may be used at all. `may_pulse()` is asked just before a pulse on a wired line.
        A fixture that fails ends no restore: `note` gets the reason.
        """
        return False

    def dump(self, inventory_path, path, command, note):
        """Save what a board that stopped answering still tells to `path`, or `note` why that failed and return None."""
        raise NotImplementedError

    def rescue(self, record, guard, device, directory, logfile):
        """Bring back a board that its other routes don't reach, as the last step of a recovery. Returns what it wrote."""
        raise NotImplementedError


# GPIOs of the S3 devkit that the pool cases may use. They avoid the strapping pins (0, 3, 45, 46), the
# example IMU's I2C (8, 9), possible RGB LEDs (38, 48), USB (19, 20), PSRAM (26-37) and the protocol UART
# (43, 44).
S3_POOL_PINS = (1, 2, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 39, 40, 41, 42, 47, 6, 7)


class Esp32S3(Board):
    kind = 'esp32s3'
    target = 's3'
    title = 'ESP32-S3'
    identity = Identity(mcu=1, cores=2, board=1, transport=1, image='esp32s3', name='an ESP32-S3 devkit')
    project = 'drivelink_v2'
    capabilities = frozenset({'two-cores', 'uart-rate', 'uart-app', 'mcpwm-pool', 'ledc-pool', 'image-variants',
                              'fixture-stall-reset'})
    fixture_profile = FixtureProfile(
        pwm_chan=0, dir_chan=1, servo_chan=2, quad_pins=(9, 10), quad_target=TARGET_MAIN_S3,
        # A 10 µs rejection window rejects 500 kHz and passes 20 kHz.
        encoder_reject_hz=500_000, encoder_pass_hz=20_000,
        pwm_duty_quantization_hz=10_000_000.0,
    )
    # Every image but `generic` is built on r8-xip, the image the bench board runs.
    images = {'normal': Build('normal', 'r8-xip'), 'bench': Build('bench', 'r8-xip'), 'hil-app': Build('hil-app'),
              'generic': Build('normal', 'generic')}
    pools = {'mcpwm': S3_POOL_PINS, 'ledc': S3_POOL_PINS,
             'gpio': tuple(pin for pin in range(49) if pin not in RESERVED_GPIOS)}
    refused_gpio = 19  # USB D-
    lock_env = 'DRIVELINK_BENCH_LOCK'
    stack_baseline = 'stack_baseline.json'
    stack_images = ('normal', 'bench')
    conformance_target = 'bench'
    vdev_board = 'esp32s3_devkit'
    checks_identity = False  # its device ID, the MAC address, is enough
    # The ring is in PSRAM. Without PSRAM the firmware falls back to 32 KB of internal RAM.
    min_capture_bytes = 32 * 1024 + 1
    one_reset_s = 8.0  # measured 5.60-5.64 s in T8 B3; two resets need 10 s+
    case_overhead_s = 2.4
    image_overhead_s = 60  # an ESP-IDF build of 35 to 50 s, a flash of 14 s

    def module_units(self, type_name, pins):
        # The GPIO matrix routes every unit to every pin. SPI2 is the first one for general use.
        return {'unit': 2 if type_name == 'bus.spi' else 0, 'ledc_timer': 0}

    def fixture_client(self, _inventory, port):
        return open_uart_client(port)

    def fixture_servo_units(self, _pin):
        return ('14=0', '15=0')

    def build(self, directory, wanted, begin, *, recovery=False):
        import bench_fw

        built_images = {}
        for name, build in self.images.items():
            if name != 'normal' and name not in wanted:
                continue
            begin(name, f'Building {name}' + (f' ({build.mode} on {build.firmware})' if build.firmware else ''))
            options = {'image': build.firmware} if build.firmware else {}
            built = bench_fw.build_app(build.mode, directory / f'build-{name}.log', **options)
            copy = directory / f'{name}.bin'
            shutil.copyfile(built.path, copy)
            built_images[name] = self.read_image(copy)
        # Built with the normal image; every S3 image shares the 4 MB table.
        shutil.copyfile(bench_fw.partition_table(self.images['normal'].firmware), directory / 'partition-table.bin')
        return built_images

    def build_ota_candidate(self, directory, baseline, begin):
        import bench_fw

        firmware = self.images[baseline].firmware
        path = directory / ('ota-candidate.bin' if baseline == 'normal' else f'ota-candidate-{baseline}.bin')
        begin(path.stem, f'Building the OTA candidate (ota-image on {firmware})')
        built = bench_fw.build_app('ota-image', path.with_name(f'build-{path.stem}.log'), image=firmware)
        shutil.copyfile(built.path, path)
        return self.read_image(path)

    def artifacts(self, directory):
        return dict(partition_sha=file_sha(directory / 'partition-table.bin'))

    def check_artifacts(self, directory, record):
        if self.artifacts(directory)['partition_sha'] != record['partition_sha']:
            raise ValueError('S3 recovery partition table differs from the saved table')

    def read_image(self, path):
        import bench_fw

        return bench_fw.app_image(path)

    def flash(self, board, device, port, directory, artifacts, logfile, lock, images=('normal',)):
        import bench_fw

        return bench_fw.SlotFlash(port, board.device_id, directory / 'partition-table.bin', logfile, lock=lock)


class WeActH723(Board):
    kind = 'h723'
    target = 'h723'
    title = 'H723'
    identity = Identity(mcu=3, cores=1, board=4, transport=2, image='stm32h723', name='a WeAct MiniSTM32H723')
    project = 'drivelink_h723_app'
    capabilities = frozenset({'shared-timers', 'loader', 'usb-link'})
    images = {'normal': Build('off'), 'bench': Build('crash')}
    # Without PA15: it is JTDI at reset, so the firmware refuses it as an output.
    pools = {'gpio': tuple(h723_pins.code(f'P{port}{n}') for port in 'ABCDE' for n in range(16)
                           if f'P{port}{n}' not in {'PA15'} | h723_pins.BOARD_PINS - h723_pins.TFT_SPI_PINS)}
    refused_gpio = h723_pins.code('PA12')  # USB D+
    lock_env = 'DRIVELINK_H723_BENCH_LOCK'
    stack_baseline = 'stack_baseline_h723.json'
    stack_images = ('normal', 'bench')
    conformance_target = 'h723'
    vdev_board = 'weact_mini_stm32h723'
    vdev_uart_pins = (h723_pins.code('PD8'), h723_pins.code('PD9'))
    fixture_capabilities = FixtureCapability.H723_RESET | FixtureCapability.H723_SIGNALS
    fixture_profile = FixtureProfile(
        pwm_chan=H723_CAP_PWM, dir_chan=H723_CAP_DIR, servo_chan=H723_CAP_SERVO,
        extra_pwm_chan=H723_CAP_PWMB, quad_pins=(14, 15), quad_target=TARGET_H723,
        # The encoder checks TIM1 rollover (multi_controller/D-157), and a 10 µs filter request
        # caps at about 3.73 µs of guaranteed rejection.
        encoder_reject_hz=800_000, encoder_pass_hz=250_000, encoder_filter_caps=True,
        safety_cadence_hz=SAFETY_PWM_HZ, compare_target_clock=True, stop_signals=True, full_self_qualification=True,
    )
    logical_slot = True
    keeps_port = False
    has_swd = True
    # BenchCrash executes an undefined instruction: CFSR has UNDEFINSTR.
    crash_records = CrashRecords(panic_cause=0x10000, watchdog_names_task=True)
    min_capture_bytes = 64 * 1024  # `capture_ring_bytes` in memory_map.json
    fixed_tasks = Board.fixed_tasks | {'usb_service', 'watchdog'}  # TinyUSB, and the task that feeds the IWDG
    # The stalled loop blocks the only core: over 1 s the watchdog resets the board, and no STATUS leaves it
    # meanwhile (hw_tests/D-84).
    stall_ms = 500
    status_during_stall = False
    one_reset_s = 8.0  # measured 5.56 s in T8 B2; supervision 1 s, IWDG 4 s and boot; two resets need 9 s+
    # 240 KiB AXI SRAM heap (no PSRAM): 8 pairs (16 modules + 16 links) exceeds estimateRam's 216 KiB limit; 6 pairs (12 linked values) fits.
    source_pairs = 6
    checks_every_case = True
    reboot_before_tests = True
    recovery_cases = 'test_h723_recovery.py::'
    drives_only_bare = True  # it drives declared-unconnected pins only (multi_controller/D-159)
    missing_port_note = 'selected H723 CDC port unavailable'
    case_overhead_s = 4.7
    image_overhead_s = 45  # a build of 12 s, an OTA install of about 32 s
    # Image B, the startup-fault images and the other startup-test images of the recovery cases (`fault` is not
    # fault injection, hw_tests/D-65).
    recovery_images = ('variant', 'fault', 'hang', 'selftest', 'starve', 'late-start', 'tim5-stall')

    def module_pins(self, type_name, params, required, free):
        return h723_pins.module_pins(type_name, params, free)

    def module_units(self, type_name, pins):
        if type_name not in h723_pins.MODULE_UNITS:  # the unit of an aux, which its own board numbers
            return {}
        return {'unit': h723_pins.module_unit(type_name, pins), 'ledc_timer': 0xFF}  # no LEDC: unset

    def fixture_client(self, inventory, _port):
        return open_usb_client(inventory.main.protocol)

    def fixture_servo_units(self, pin):
        # PA3 reaches TIM2 and TIM15. Prefer TIM15 to verify advanced-timer MOE (multi_controller/D-158).
        preferred = 15 if any(timer == 15 for timer, _ in h723_pins.timers(pin)) else None
        return (f'14={h723_pins.timer_for(pin, preferred=preferred)}',)

    def device(self, cli, board, port=None, **kwargs):
        # USB CDC has no rate to detect; skips --baud auto's probe (~55 ms per call).
        kwargs.setdefault('baud', self.raw_baud)
        return CdcDevice(cli, board.protocol, **kwargs)  # the port is found anew after each reboot

    def build(self, directory, wanted, begin, *, recovery=False):
        import bench_fw

        bench_fw.find_stm32_programmer()  # DFU is the fallback and the recovery path
        images = {}
        for name, found in self.images.items():
            if name == 'normal' or name in wanted:
                built = self.build_app(directory, name, found.mode, begin)
                if name == 'normal':  # for a rescue of a board whose loader is gone (hw_tests/D-61)
                    shutil.copyfile(built.path.with_name('drivelink_h723_loader.bin'), directory / 'loader.bin')
                images[name] = self.read_image(directory / f'{name}.bin')
        shutil.copyfile(bench_fw.H723_FIRMWARE / 'memory_map.json', directory / 'memory_map.json')
        for name in self.recovery_images if recovery else ():
            self.build_app(directory, name, name, begin)  # beside normal.bin, for --h723-images
        return images

    def build_app(self, directory, name, mode, begin):
        """Build the app in the startup-test `mode` into the run folder as `name`.bin. Returns the image as built."""
        import bench_fw

        begin(name, f'Building H723 {name} app')
        built = bench_fw.build_h723_app(directory / f'build-{name}.log', mode)
        shutil.copyfile(built.path, directory / f'{name}.bin')
        return built

    def build_ota_candidate(self, directory, baseline, begin):
        path = directory / 'variant.bin'  # image B, which the recovery cases install too
        if not path.is_file():
            self.build_app(directory, 'variant', 'variant', begin)
        return self.read_image(path)

    def artifacts(self, directory):
        loader = directory / 'loader.bin'
        return dict(memory_map_sha=file_sha(directory / 'memory_map.json'), normal_bin_sha=file_sha(directory / 'normal.bin'),
                    **(dict(loader_bin_sha=file_sha(loader)) if loader.is_file() else {}))

    def check_artifacts(self, directory, record):
        found = self.artifacts(directory)
        if 'loader_bin_sha' not in record:  # a run from before T3 kept no loader
            found.pop('loader_bin_sha', None)
        if any(record[name] != value for name, value in found.items()):
            raise ValueError('H723 recovery artifacts differ from the recorded loader, app or memory map')

    def read_image(self, path):
        import bench_fw

        return bench_fw.h723_app_image(path)

    def flash(self, board, device, port, directory, artifacts, logfile, lock, images=('normal',)):
        """OTA when the running app takes it, else reboot-to-loader and DFU (multi_controller/D-146)."""
        import bench_fw
        import h723_ota

        mmap = read_json(directory / 'memory_map.json')
        digests = {'normal.bin': artifacts['normal_bin_sha'],
                   **{f'{name}.bin': file_sha(directory / f'{name}.bin') for name in images if name != 'normal'}}
        dfu = bench_fw.H723Flash(board, device, logfile, lock, mmap, digests)
        return h723_ota.H723OtaFlash(dfu, board, device, logfile, lock, mmap, digests)

    def reach_for_restore(self, flash, inventory, lock, logfile, *, mutated, reset, may_pulse, note=print):
        flash.allow_existing_dfu = mutated
        if not mutated or not reset:
            return False
        try:
            return bool(h723_reach_dfu(inventory, lock, logfile, may_pulse))
        except Exception as exc:  # the fixture is one route of several
            note(f'The fixture did not bring the board into ROM DFU: {exc}')
            return False

    def dump(self, inventory_path, path, command, note):
        return h723_dump(inventory_path, path, command, note)

    def rescue(self, record, guard, device, directory, logfile):
        return h723_rescue(record, guard, device, directory, logfile)


ADAPTERS: dict[str, Board] = {board.kind: board for board in (Esp32S3(), WeActH723())}


def adapter(kind=DEFAULT_KIND) -> Board:
    try:
        return ADAPTERS[kind]
    except KeyError:
        raise ValueError(f'no main board adapter for {kind!r}; bench.boards has {", ".join(ADAPTERS)}') from None


def exclusion(board, case, ledger):
    """Why `board` does not run the collected `case`, or None when it does."""
    lacking = board.lacks(case['capabilities'])
    if lacking:
        return f'{board.kind} has no ' + ', '.join(lacking)
    gap = ledger.gap(board.kind, case['checklist'])
    if gap:
        return f'not on {board.kind} yet: {gap}'
    return None if case['image'] in board.images else f'{board.kind} has no image {case["image"]!r}'


def h723_reach_dfu(inventory, lock, log_path, may_pulse, *, open_fixture=None, programmer=None, sleep=time.sleep,
                   hold_wait_s=None):
    """Bring an H723 that holds in the loader into ROM DFU with the fixture's double NRST (multi_controller/D-150).

    Only when the inventory binds the fixture to the H723, neither the CDC port nor a ROM DFU device is
    present, and the fixture's LED trace shows a loader blink code within `hold_wait_s` (an erased app,
    the 3-fault or 3-hang hold, an image the loader refused). A board still installing, rolling back or
    restarting a fault image shows no hold and is left alone: a double NRST would only resume or restart
    it, and on an unconfirmed image it starts a rollback. `may_pulse()` is asked last, just before the first
    pulse: whether the wiring is confirmed (hw_tests/D-52). Returns whether it pulsed.
    """
    import bench_fw

    from . import h723_recovery
    from .fixture import open_fixture_for_reset

    fixture = inventory.fixture
    if inventory.main.kind != 'h723' or fixture is None or 'h723' not in fixture.reset_targets:
        return False
    if fixture.led_pin is None:
        print('Not sending the fixture double NRST: the inventory binds no H723 LED pin to see a loader hold.')
        return False
    if lock.path != board_lock_path('h723'):
        print(f'Not sending the fixture double NRST: the fixture binding uses {board_lock_path("h723")}, '
              f'not the lock {lock.path} this command holds.')
        return False
    programmer = programmer or bench_fw.find_stm32_programmer()
    hold_wait_s = h723_recovery.HOLD_WAIT_S if hold_wait_s is None else hold_wait_s
    with Path(log_path).open('a', encoding='utf-8') as log:
        try:
            inventory.main.protocol.resolve()
            return False
        except PortUnavailable:
            pass
        if bench_fw.h723_wait_dfu(programmer, inventory.main.device_id, log, timeout=0) is not None:
            return False
        with (open_fixture or open_fixture_for_reset)(inventory, 'h723') as client:
            hold = h723_recovery.StopAt(h723_recovery.BLINKS)
            client.led_trace(fixture.led_pin, hold_wait_s, until=hold)
            if not hold.found:
                print(f'No loader blink code on the H723 LED within {hold_wait_s:g} s (still installing, rolling '
                      'back or starting?): not sending the fixture double NRST.')
                return False
            target = fixture.reset_target_for('h723')
            if not may_pulse():
                print('The H723 holds in its loader. Not sending the fixture double NRST: the wiring is not confirmed.')
                return False
            client.timed_reset_pulse(target)
            sleep(h723_recovery.DOUBLE_GAP_S)  # inside the loader's 0.5 s window
            client.timed_reset_pulse(target)
        if bench_fw.h723_wait_dfu(programmer, inventory.main.device_id, log, timeout=10) is None:
            raise RuntimeError('the fixture double NRST did not bring the H723 into ROM DFU. '
                               + bench_fw.H723_HOLD_HELP)
    return True


def h723_dump(inventory_path, path, command, note=print, *, open_probe=None):
    """Save what the H723 still tells over ST-Link to `path`. A dump that isn't possible is noted, nothing more."""
    try:
        with path.with_suffix('.log').open('a', encoding='utf-8') as log, \
                (open_probe or swd.open_probe)('h723', inventory=inventory_path, command=command, log=log) as probe:
            dump = take_dump(probe)
        write_json(path, dump)
    except Exception as exc:  # a restore follows, whatever went wrong here
        note(f'The H723 does not answer, and there is no register dump over ST-Link: {exc}')
        return None
    note(f'The H723 does not answer. {path.name}: {summarize(dump)}')
    return dump


H723_COPY_WAIT_S = 180  # an install or rollback of the largest app takes under two minutes
H723_COPY_POLL_S = 5


def h723_wait_copied(probe, *, sleep=time.sleep):
    """Wait while the loader copies an app. Returns whether it did.

    Its journal resumes a copy that is cut short, over whatever was written there in the meantime.
    """
    for waited in range(0, H723_COPY_WAIT_S + 1, H723_COPY_POLL_S):
        try:
            copying = loader_copying(read_boot_record(probe))
        except swd.SwdError:
            copying = False  # after a power-up without a loader this ECC RAM can't be read
        if not copying:
            return waited > 0
        if not waited:
            print(f'The loader is copying an app: waiting up to {H723_COPY_WAIT_S} s for it to finish.')
        sleep(H723_COPY_POLL_S)
    raise RuntimeError(f'the H723 loader still copies an app after {H723_COPY_WAIT_S} s; nothing was written. '
                       'Power-cycle the board and run the recovery again')


def h723_rescue(record, guard, device, directory, log_path, *, open_probe=None):
    """Bring back over ST-Link an H723 that USB, ROM DFU and the fixture don't reach, as `recover`'s last step.

    Writes the run's app, and its loader when the board's is missing or too old (hw_tests/D-61), then waits for the app.
    The dump comes first, because the write discards the boot record it reads. The caller has checked the
    run's files, and checks and restores the board as after any other flash. A board that was only busy with an
    install is waited for and, when it answers then, not written here.
    """
    import bench_fw

    print('Nothing reaches the H723 over USB: going on over ST-Link.')
    loader = directory / 'loader.bin'
    if 'loader_bin_sha' not in record or not loader.is_file():
        loader = None
    with Path(log_path).open('a', encoding='utf-8') as log, \
            (open_probe or swd.open_probe)('h723', inventory=record['inventory'], command='hil.py recover',
                                           log=log) as probe:
        if h723_wait_copied(probe):
            try:
                device.connect(timeout=30)
                print('The board answers again after the copy; nothing was written over ST-Link.')
                return dict(loader_written=False, app_written=False)
            except AssertionError as exc:
                if not getattr(exc, 'no_reply', False):
                    raise
        dump = take_dump(probe)
        write_json(directory / 'recovery-swd-dump.json', dump)
        print(f'recovery-swd-dump.json: {summarize(dump)}')

        def before_loader():
            record['loader_pending'] = True
            write_json(guard, record)

        wrote_loader = bench_fw.h723_swd_rescue(
            probe, directory / 'normal.bin', read_json(directory / 'memory_map.json'), loader,
            loader_pending=record.get('loader_pending', False), before_loader=before_loader)
        if record.pop('loader_pending', None):
            write_json(guard, record)
    print('Wrote the loader and the app.' if wrote_loader else 'Wrote the app; the board keeps its loader.')
    try:
        device.connect(timeout=60)  # the loader checks and adopts the app first
    except AssertionError as error:
        raise RuntimeError('the H723 was written over ST-Link but its app does not answer '
                           f'({str(error)[:200]}). ' + bench_fw.H723_HOLD_HELP) from error
    return dict(loader_written=wrote_loader, app_written=True, dump='recovery-swd-dump.json')
