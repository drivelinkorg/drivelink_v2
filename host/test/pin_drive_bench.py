"""P5 bench verification for Pin drive across S3 main, STM32H723, S3 aux and STM32F411.

Confirms default (`auto`) and override drive levels by hardware register read on
unmodified normal images:
- STM32H723 and STM32F411 via ST-Link SWD hot-plug (`STM32_Programmer_CLI -c port=SWD mode=HOTPLUG -r32`);
- ESP32-S3 (main and aux) via USB-Serial-JTAG (`tools/jtag.py print`).

Every bench subcommand holds the matching board lock and restores the original
saved layout and settings on exit. See host/test/README.md.
"""

from __future__ import annotations

import argparse
from contextlib import ExitStack, contextmanager
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from aux_bus_bench import I2C, SPI, assignments
from aux_smoke import CYCLIC, LINK, LINK_DOWN, MOTOR as AUX_MOTOR, SERVO as AUX_SERVO, diag_active, wiring
from bench import (Device, as_endpoint, confirm, h723_pins, preflight, read_bench,
                   preserve_layout, wait_until, write_json)
from bench.cli import CdcDevice
from bench.lock import BenchLock, require_recovered, resource_lock_path

ROOT = Path(__file__).resolve().parents[2]
TOOLS = str(ROOT / 'tools')

# Protocol constants (protocol/defs/).
MOTOR = 0x21
SERVO = 0x23
SPI_ACTUAL_CLOCK_HZ = 256
LINK_STATE = 256
LINK_GOOD_CYCLES = 257
LINK_RESETS = 267
DRIVE_NOT_APPLIED = 19
I2C_RECOVERIES = 7
LOCKED_WHILE_ARMED = 8
DIAG_ACTIVE = 2
DIAG_OCCURRED = 1

# Drive enum values (hwcaps/defs/mcus/*.yaml).
LEVELS = {'auto': 0, 'low': 1, 'medium': 2, 'high': 3, 'very_high': 4}
LEVEL_REG = {'low': 0, 'medium': 1, 'high': 2, 'very_high': 3}
REG_NAME = {v: k for k, v in LEVEL_REG.items()}

# Hardware register addresses verified from CMSIS and ESP-IDF 5.5.2 headers (phase-p5.md).
H723_GPIO_BASE = 0x58020000
F411_GPIO_BASE = 0x40020000
STM32_GPIO_STRIDE = 0x400
STM32_OSPEEDR_OFFSET = 0x08

H723_SYSCFG_CCCSR = 0x58000420
H723_RCC_CR = 0x58024400
F411_SYSCFG_CMPCR = 0x40013820

S3_IO_MUX_GPIO0_REG = 0x60009004
S3_FUN_DRV_SHIFT = 10
S3_FUN_DRV_MASK = 0x3
S3_DEFAULTS = {17: 1, 18: 1, 19: 3, 20: 3}  # default=2 (high) for all other pins

R32_RE = re.compile(r'0x([0-9a-fA-F]{8})\s*:\s*(?:0x)?([0-9a-fA-F]{8})')
GDB_VAL_RE = re.compile(r'^\$\d+\s*=\s*(0x[0-9a-fA-F]+|\d+)', re.MULTILINE)


def pin_code(pin: int | str) -> int:
    return pin if isinstance(pin, int) else h723_pins.code(pin)


def stm32_ospeedr_addr(mcu: str, pin: int | str) -> tuple[int, int]:
    """Return (OSPEEDR address, bit shift) for an STM32 pin name ('PB13') or hwcaps code."""
    code = pin_code(pin)
    base = {'h723': H723_GPIO_BASE, 'f411': F411_GPIO_BASE}[mcu]
    port, bit = code >> 4, code & 0xF
    return base + port * STM32_GPIO_STRIDE + STM32_OSPEEDR_OFFSET, bit * 2


def decode_stm32_speed(word: int, shift: int) -> int:
    return (word >> shift) & 0x3


def decode_h723_cccsr(word: int) -> dict[str, int]:
    return {
        'raw': word,
        'en': word & 1,
        'cs': (word >> 1) & 1,
        'ready': (word >> 8) & 1,
        'hslv': (word >> 16) & 1,
    }


def decode_h723_rcc_cr(word: int) -> dict[str, int]:
    return {
        'raw': word,
        'hsion': word & 1,
        'hsirdy': (word >> 2) & 1,
        'csion': (word >> 7) & 1,
        'csirdy': (word >> 8) & 1,
    }


def decode_f411_cmpcr(word: int) -> dict[str, int]:
    return {'raw': word, 'cmp_pd': word & 1, 'ready': (word >> 8) & 1}


def s3_iomux_addr(gpio: int) -> int:
    return S3_IO_MUX_GPIO0_REG + 4 * int(gpio)


def decode_s3_drive(gpio: int, word: int) -> int:
    """Decode FUN_DRV [11:10] into logical gpio_drive_cap_t (handling GPIO17/18 swap)."""
    drv = (word >> S3_FUN_DRV_SHIFT) & S3_FUN_DRV_MASK
    if int(gpio) in (17, 18):
        drv = ((drv & 1) << 1) | ((drv & 2) >> 1)
    return drv


def s3_default_reg(gpio: int) -> int:
    return S3_DEFAULTS.get(int(gpio), 2)


def parse_r32_map(text: str) -> dict[int, int]:
    found = {int(addr, 16): int(val, 16) for addr, val in R32_RE.findall(text)}
    if not found:
        raise RuntimeError(f'could not parse -r32 output:\n{text[-500:]}')
    return found


def parse_r32(text: str) -> int:
    return next(iter(parse_r32_map(text).values()))


def parse_gdb_prints(text: str, count: int) -> list[int]:
    values = [int(m, 0) for m in GDB_VAL_RE.findall(text)]
    if len(values) != count:
        raise RuntimeError(f'expected {count} GDB values, got {len(values)}:\n{text[-500:]}')
    return values


def resolve_programmer(override: str | None = None) -> str:
    if override:
        return override
    env = os.environ.get('DRIVELINK_STM32_PROGRAMMER_CLI')
    if env:
        return env
    if TOOLS not in sys.path:
        sys.path.append(TOOLS)
    from validation import workspace
    found = workspace.resolve('stm32.programmer')
    if found.ok and found.path:
        return str(found.path)
    raise RuntimeError('STM32_Programmer_CLI not found; pass --programmer or configure stm32.programmer')


class Stm32SwdReader:
    """Read live STM32H723 or STM32F411 registers over ST-Link SWD hot-plug."""

    def __init__(self, mcu: str, programmer: str | None = None, *, sn: str | None = None,
                 freq_khz: int = 25, confirm_reads: int = 2, runner=subprocess.run):
        assert mcu in ('h723', 'f411'), mcu
        assert confirm_reads >= 1, confirm_reads
        self.mcu = mcu
        self.programmer = resolve_programmer(programmer) if runner is subprocess.run else (programmer or 'cli')
        self.sn = sn
        self.freq_khz = freq_khz
        self.confirm_reads = confirm_reads
        self._run = runner

    def _read_once(self, unique: list[int]) -> dict[int, int] | None:
        conn = ['port=SWD', f'freq={self.freq_khz}', 'mode=HOTPLUG']
        if self.sn:
            conn.append(f'sn={self.sn}')
        argv = [self.programmer, '-c', *conn]
        for addr in unique:
            argv += ['-r32', f'0x{addr:08x}', '4']
        done = self._run(argv, capture_output=True, text=True, timeout=30)
        if done.returncode != 0:
            self._last_err = f'rc={done.returncode}: {done.stdout[-400:]}\n{done.stderr[-400:]}'
            return None
        found = parse_r32_map(done.stdout)
        if not all(a in found for a in unique):
            self._last_err = f'missing addresses in output: {done.stdout[-400:]}'
            return None
        return {a: found[a] for a in unique}

    def read_many(self, addrs: list[int]) -> dict[int, int]:
        unique = list(dict.fromkeys(addrs))
        self._last_err = ''
        prev: dict[int, int] | None = None
        matches = 0
        # Require two agreeing reads to reject occasional ST-Link V2 clone +4 word shifts.
        for attempt in range(6):
            sample = self._read_once(unique)
            if sample is not None:
                matches = matches + 1 if sample == prev else 1
                prev = sample
                if matches >= self.confirm_reads:
                    return sample
            elif attempt < 5 and self._run is subprocess.run:
                time.sleep(0.5)
        raise RuntimeError(f'SWD read {[hex(a) for a in unique]} failed: {self._last_err}')

    def read32(self, addr: int) -> int:
        return self.read_many([addr])[addr]

    def read_pins(self, pins: dict[str, int | str]) -> dict[str, int]:
        locs = {label: stm32_ospeedr_addr(self.mcu, pin) for label, pin in pins.items()}
        words = self.read_many([addr for addr, _ in locs.values()])
        return {label: decode_stm32_speed(words[addr], shift) for label, (addr, shift) in locs.items()}

    def read_compensation(self) -> dict[str, dict[str, int]]:
        if self.mcu == 'h723':
            words = self.read_many([H723_SYSCFG_CCCSR, H723_RCC_CR])
            return {
                'cccsr': decode_h723_cccsr(words[H723_SYSCFG_CCCSR]),
                'rcc_cr': decode_h723_rcc_cr(words[H723_RCC_CR]),
            }
        return {'cmpcr': decode_f411_cmpcr(self.read32(F411_SYSCFG_CMPCR))}


class Esp32JtagReader:
    """Read live ESP32-S3 IO_MUX drive bits via tools/jtag.py.

    With use_server=True (used for an S3 aux on an active I2C/SPI link), starts
    one tools/jtag.py server and reads IO_MUX over OpenOCD TCL in a single ~5 ms
    halt so the link master does not start a new session (resetting link pins to
    default for HELLO under pin_drive/D-22) between jtag.py's prime() and print halts.
    """

    def __init__(self, *, elf: str | None = None, runner=subprocess.run, use_server: bool = False):
        self.elf = elf
        self._run = runner
        self._use_server = use_server
        self._server: subprocess.Popen | None = None

    def __enter__(self):
        if self._use_server and self._run is subprocess.run:
            argv = [sys.executable, str(ROOT / 'tools' / 'jtag.py'), 'server']
            if self.elf:
                argv += ['--elf', self.elf]
            self._server = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            deadline = time.monotonic() + 30.0
            lines = []
            while time.monotonic() < deadline:
                line = self._server.stdout.readline() if self._server.stdout else ''
                if line:
                    lines.append(line)
                    if 'READY:' in line:
                        return self
                elif self._server.poll() is not None:
                    raise RuntimeError('jtag.py server exited early:\n' + ''.join(lines)[-500:])
                else:
                    time.sleep(0.05)
            self.__exit__(None, None, None)
            raise RuntimeError('jtag.py server timed out:\n' + ''.join(lines)[-500:])
        return self

    def __exit__(self, exc_type, exc, tb):
        if self._server is not None:
            try:
                subprocess.run([sys.executable, str(ROOT / 'tools' / 'jtag.py'), 'stop'],
                               capture_output=True, text=True, timeout=15)
            finally:
                try:
                    self._server.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    self._server.kill()
                    self._server.wait()
                self._server = None

    def read_pins(self, pins: dict[str, int]) -> dict[str, int]:
        labels = list(pins.keys())
        if self._server is not None:
            if TOOLS not in sys.path:
                sys.path.append(TOOLS)
            import jtag
            jtag.tcl('halt 1000')
            try:
                words = [int(jtag.tcl(f'read_memory 0x{s3_iomux_addr(pins[label]):08x} 32 1').strip(), 0)
                         for label in labels]
            finally:
                jtag.tcl('drivelink_release')
            return {label: decode_s3_drive(pins[label], word) for label, word in zip(labels, words, strict=True)}
        exprs = [f'*(unsigned int*)0x{s3_iomux_addr(pins[label]):08x}' for label in labels]
        argv = [sys.executable, str(ROOT / 'tools' / 'jtag.py'), 'print']
        if self.elf:
            argv += ['--elf', self.elf]
        argv += exprs
        done = self._run(argv, capture_output=True, text=True, timeout=60)
        if done.returncode != 0:
            raise RuntimeError(f'jtag.py print failed ({done.returncode}):\n'
                               f'{done.stdout[-400:]}\n{done.stderr[-400:]}')
        words = parse_gdb_prints(done.stdout, len(labels))
        return {label: decode_s3_drive(pins[label], word) for label, word in zip(labels, words, strict=True)}


def assert_h723_compensation(comp: dict[str, dict[str, int]]) -> None:
    cccsr = comp['cccsr']
    rcc = comp['rcc_cr']
    assert cccsr['en'] == 1 and cccsr['cs'] == 0 and cccsr['ready'] == 1 and cccsr['hslv'] == 0, comp
    assert rcc['csion'] == 1 and rcc['csirdy'] == 1, comp


@contextmanager
def report_session(out: Path, report: dict, *, after_note: str | None = None):
    try:
        yield
    except Exception as exc:
        report['error'] = str(exc)
        raise
    finally:
        write_json(out / 'report.json', report)
        if after_note:
            print(after_note, file=sys.stderr, flush=True)


def require_confirm_pins(args) -> None:
    if not getattr(args, 'confirm_pins', False):
        raise SystemExit('refusing to drive pins or arm without --confirm-pins '
                         '(confirm outputs/buses are safe and unloaded per docs/bench.md)')


def expect_regs(actual: dict[str, int], expected: dict[str, int], stage: str) -> None:
    mismatches = {k: (actual.get(k), v) for k, v in expected.items() if actual.get(k) != v}
    if mismatches:
        detail = ', '.join(f'{k}: got {got} ({REG_NAME.get(got)}) != expected {exp} ({REG_NAME.get(exp)})'
                           for k, (got, exp) in mismatches.items())
        raise AssertionError(f'{stage}: register mismatch: {detail}')


def diag_state(cli: Device, source: int, code: int, instance: int) -> int:
    for entry in cli('diag-entries'):
        if entry['source'] == source and entry['code'] == code and entry['instance'] == instance:
            return int(entry['state'])
    return 0


def diag_count(cli: Device, source: int, code: int, instance: int) -> int:
    for entry in cli('diag-entries'):
        if entry['source'] == source and entry['code'] == code and entry['instance'] == instance:
            return int(entry['count'])
    return 0


def read_signals(cli: Device, loop: int, *refs: str, group: int = 0, rate: int = 50) -> list:
    cli('sub-config', group, loop, rate, *refs)
    try:
        return cli('sub-stream', group)['typed_values']
    finally:
        cli('sub-clear', group)


def wait_cyclic(cli: Device, link: int, loop: int, *, min_good_delta: int = 20, timeout_s: float = 15.0) -> dict:
    wait_until(lambda: not diag_active(cli, LINK, LINK_DOWN, link), 'LinkDown to clear', timeout=timeout_s)
    refs = (f'{LINK}:{link}:{LINK_STATE}', f'{LINK}:{link}:{LINK_GOOD_CYCLES}', f'{LINK}:{link}:{LINK_RESETS}')
    cli('sub-config', 0, loop, 50, *refs)
    try:
        start_good = int(cli('sub-stream', 0)['typed_values'][1])
        latest = [0, start_good, 0]

        def ready():
            nonlocal latest
            latest = cli('sub-stream', 0)['typed_values']
            return int(latest[0]) == CYCLIC and int(latest[1]) >= start_good + min_good_delta

        wait_until(ready, 'cyclic exchanges advancing', timeout=timeout_s)
        return {'state': int(latest[0]), 'good_cycles': int(latest[1]), 'resets': int(latest[2])}
    finally:
        cli('sub-clear', 0)


def main_bare_layout(board: str, inventory) -> dict:
    if board == 's3':
        roles = inventory.harness.roles
        unconnected = set(inventory.harness.unconnected)
        # Both buses run at once here, so the I2C bus needs a BOOT0 pin of its own.
        i2c_boot0 = 21
        aux = {role: pin for role, pin in roles.items() if role.startswith('aux_')}
        for role, pin in {**aux, 'I2C boot0': i2c_boot0}.items():
            assert pin in unconnected, f'S3 {role} pin {pin} not in unconnected'
        return {
            'mcu': 's3',
            'spi': dict(sclk=roles['aux_sclk'], mosi=roles['aux_mosi'], miso=roles['aux_miso'],
                        cs0=roles['aux_cs0'], boot0=roles['aux_boot0'], unit=2, clock_hz=10_000_000),
            'i2c': dict(sda=roles['aux_sda'], scl=roles['aux_scl'], boot0=i2c_boot0,
                        unit=0, clock_hz=400_000),
            'motor': dict(pwm_pin=roles['pwm'], dir_pin=roles['dir'], unit=0),
            'servo': dict(pwm_pin=roles['servo'], unit=0, ledc_timer=0),
            'nrst': roles['aux_nrst'],
            'expected_spi_hz': None,
        }
    h = inventory.harness
    aux = h723_pins.AUX_HARNESS
    roles = h.roles
    boot0 = h723_pins.code('PD5')
    spi_unit = h723_pins.bus_unit('spi', sclk=aux['aux_sclk'], mosi=aux['aux_mosi'], miso=aux['aux_miso'])
    i2c_unit = h723_pins.bus_unit('i2c', sda=aux['aux_sda'], scl=aux['aux_scl'])
    return {
        'mcu': 'h723',
        'spi': dict(sclk=pin_code(aux['aux_sclk']), mosi=pin_code(aux['aux_mosi']),
                    miso=pin_code(aux['aux_miso']), cs0=pin_code(aux['aux_cs0']),
                    boot0=boot0, unit=spi_unit, clock_hz=15_000_000),
        'i2c': dict(sda=pin_code(aux['aux_sda']), scl=pin_code(aux['aux_scl']),
                    boot0=boot0, unit=i2c_unit, clock_hz=400_000),
        'motor': dict(pwm_pin=pin_code(roles['pwm']), dir_pin=pin_code(roles['dir']),
                      unit=h723_pins.pwm_timer(roles['pwm'])),
        'servo': dict(pwm_pin=pin_code(roles['servo']), unit=h723_pins.pwm_timer(roles['servo']),
                      ledc_timer=0xFF),
        'nrst': pin_code(aux['aux_nrst']),
        'expected_spi_hz': 10_000_000,  # 80 MHz / 8 (15 MHz requested rounds down)
    }


def refuse_wired_pins(cfg: dict, inventory) -> None:
    """The bare layout drives its pins as unconnected ones, so none may be on the wired harness (hw_tests/D-53)."""
    pins = [cfg['nrst'], *(value for name in ('spi', 'i2c', 'motor', 'servo') for key, value in cfg[name].items()
                           if key not in ('unit', 'clock_hz', 'ledc_timer'))]
    if reasons := inventory.wired_pin_reasons(pins):
        raise SystemExit(f'main-bare needs its pins free: {"; ".join(reasons)}')


def bench_inventory(args, board: str):
    """The main `board` of the bench file. Ends the wiring confirmations that no longer match it."""
    bench = read_bench(args.inventory)
    confirm.refresh(bench)
    return bench.inventory(board)


def run_main_bare(args) -> dict:
    require_confirm_pins(args)
    inventory = bench_inventory(args, 'main' if args.board == 's3' else 'h723')
    cfg = main_bare_layout(args.board, inventory)
    refuse_wired_pins(cfg, inventory)
    lock_name = 'bench' if args.board == 's3' else 'h723'
    lock_path = resource_lock_path(lock_name)
    require_recovered(lock_path, 'esp32s3' if args.board == 's3' else 'h723')
    if args.board == 's3':
        endpoint = args.endpoint or as_endpoint(inventory.main.protocol.resolve())
        cli = Device(args.cli, endpoint, transcript=args.out / 'cli.jsonl')
        reader = None if args.skip_regs else Esp32JtagReader(elf=args.elf)
    else:
        b = inventory.main
        cli = CdcDevice(args.cli, b.protocol, inventory=inventory, transcript=args.out / 'cli.jsonl')
        reader = None if args.skip_regs else Stm32SwdReader('h723', args.programmer, sn=args.stlink_sn)

    report = {'mode': 'main-bare', 'board': args.board, 'verdict': 'fail', 'checks': {}}
    with report_session(args.out, report), BenchLock(lock_path, command=f'pin_drive_bench main-bare {args.board}'):
        info, snapshot = preflight(cli)
        # Note: boot0 can only be on one bus at a time (pin conflict if shared on H723), so put boot0 on SPI only.
        i2c_params = {k: v for k, v in cfg['i2c'].items() if k != 'boot0'}
        if args.board == 's3':
            i2c_params['boot0'] = cfg['i2c']['boot0']
        snapshot.temporary = [(SPI, 'pd_spi'), (I2C, 'pd_i2c'), (MOTOR, 'pd_motor'),
                              (SERVO, 'pd_servo'), (LINK, 'pd_link')]
        with preserve_layout(cli, info, snapshot):
            spi_i = cli('add', SPI, 'pd_spi', 0)['instance']
            i2c_i = cli('add', I2C, 'pd_i2c', 1)['instance']
            mot_i = cli('add', MOTOR, 'pd_motor', 0)['instance']
            srv_i = cli('add', SERVO, 'pd_servo', 1)['instance']
            lnk_i = cli('add', LINK, 'pd_link', 0)['instance']
            cli('set',
                *assignments(cli, SPI, spi_i, **cfg['spi']),
                *assignments(cli, I2C, i2c_i, **i2c_params),
                *assignments(cli, MOTOR, mot_i, **cfg['motor']),
                *assignments(cli, SERVO, srv_i, **cfg['servo']),
                *assignments(cli, LINK, lnk_i, bus=wiring(SPI, spi_i), node_id=0, nrst=cfg['nrst']))
            cli.reboot()

            actual_hz = int(read_signals(cli, 0, f'{SPI}:{spi_i}:{SPI_ACTUAL_CLOCK_HZ}')[0])
            report['checks']['actual_clock_hz'] = actual_hz
            if cfg['expected_spi_hz'] is not None:
                assert actual_hz == cfg['expected_spi_hz'], (actual_hz, cfg['expected_spi_hz'])
            else:
                assert actual_hz > 0, actual_hz

            pin_map = {
                'spi.sclk': cfg['spi']['sclk'], 'spi.mosi': cfg['spi']['mosi'],
                'spi.cs0': cfg['spi']['cs0'], 'spi.boot0': cfg['spi']['boot0'],
                'i2c.sda': cfg['i2c']['sda'], 'i2c.scl': cfg['i2c']['scl'],
                'motor.pwm': cfg['motor']['pwm_pin'], 'motor.dir': cfg['motor']['dir_pin'],
                'servo.pwm': cfg['servo']['pwm_pin'], 'link.nrst': cfg['nrst'],
            }
            if args.board == 's3':
                pin_map['i2c.boot0'] = cfg['i2c']['boot0']

            if args.board == 's3':
                defaults = {k: s3_default_reg(p) for k, p in pin_map.items()}
                overrides_level = {k: ('low' if defaults[k] != 0 else 'medium') for k in pin_map}
            else:
                defaults = {k: (0 if k == 'link.nrst' else 1) for k in pin_map}
                overrides_level = {k: ('medium' if k == 'link.nrst' else 'low') for k in pin_map}
            overrides_reg = {k: LEVEL_REG[v] for k, v in overrides_level.items()}

            if reader is not None:
                regs_auto = reader.read_pins(pin_map)
                report['checks']['regs_auto'] = regs_auto
                expect_regs(regs_auto, defaults, 'auto')

            # Live-apply overrides while disarmed (one SET batch per loop).
            cli('set',
                *assignments(cli, SPI, spi_i, **{
                    'sclk.drive': LEVELS[overrides_level['spi.sclk']],
                    'mosi.drive': LEVELS[overrides_level['spi.mosi']],
                    'cs0.drive': LEVELS[overrides_level['spi.cs0']],
                    'boot0.drive': LEVELS[overrides_level['spi.boot0']],
                }),
                *assignments(cli, MOTOR, mot_i, **{
                    'pwm_pin.drive': LEVELS[overrides_level['motor.pwm']],
                    'dir_pin.drive': LEVELS[overrides_level['motor.dir']],
                }),
                *assignments(cli, LINK, lnk_i, **{'nrst.drive': LEVELS[overrides_level['link.nrst']]}))
            cli('set',
                *assignments(cli, I2C, i2c_i, **{
                    'sda.drive': LEVELS[overrides_level['i2c.sda']],
                    'scl.drive': LEVELS[overrides_level['i2c.scl']],
                    **({'boot0.drive': LEVELS[overrides_level['i2c.boot0']]} if args.board == 's3' else {}),
                }),
                *assignments(cli, SERVO, srv_i, **{'pwm_pin.drive': LEVELS[overrides_level['servo.pwm']]}))
            time.sleep(0.05)  # allow the 100 Hz loop (10 ms period) to tick and apply live drive callbacks
            if reader is not None:
                regs_live = reader.read_pins(pin_map)
                report['checks']['regs_live_override'] = regs_live
                expect_regs(regs_live, overrides_reg, 'live override')

            # H723 compensation cell + QSPI NOR check at `high`.
            if args.board == 'h723':
                cli('set', *assignments(cli, MOTOR, mot_i, **{'pwm_pin.drive': LEVELS['high']}))
                time.sleep(0.05)
                if reader is not None:
                    comp = reader.read_compensation()
                    report['checks']['h723_compensation'] = comp
                    assert_h723_compensation(comp)
                # Persist overrides (with motor.pwm at high) across SAVE + reboot -> exercises QSPI NOR with cell on.
                overrides_reg['motor.pwm'] = LEVEL_REG['high']
                cli('save')
                cli.reboot()
                if reader is not None:
                    regs_post_reboot = reader.read_pins(pin_map)
                    report['checks']['regs_post_reboot'] = regs_post_reboot
                    expect_regs(regs_post_reboot, overrides_reg, 'post-reboot')
                    comp_post = reader.read_compensation()
                    report['checks']['h723_compensation_post_reboot'] = comp_post
                    assert_h723_compensation(comp_post)
            else:
                cli('save')
                cli.reboot()
                if reader is not None:
                    regs_post_reboot = reader.read_pins(pin_map)
                    report['checks']['regs_post_reboot'] = regs_post_reboot
                    expect_regs(regs_post_reboot, overrides_reg, 'post-reboot')

            # LockedWhileArmed check: remove bare link.aux (LinkDown blocks ARM), reboot cleanly (clears S3 JTAG WDT).
            cli('remove', LINK, lnk_i)
            cli('save')
            cli.reboot()
            cli('set', '0:0:4=2000')
            cli('cmd-config', 0, 1, f'{SERVO}:{srv_i}:512')
            try:
                cli('arm')
                try:
                    ref = assignments(cli, MOTOR, mot_i, **{'pwm_pin.drive': LEVELS['medium']})[0]
                    res = cli('set', ref, code=5)
                    assert res['detail'] == LOCKED_WHILE_ARMED, res
                    report['checks']['locked_while_armed'] = {'detail': res['detail']}
                finally:
                    cli('disarm')
            finally:
                cli('cmd-clear', 0)
            report['verdict'] = 'pass'
    print(f"PASS pin_drive_bench main-bare ({args.board})", flush=True)
    return report


def h723_aux_setup(args, *, aux: str, clock_hz: int | None = None):
    inventory = bench_inventory(args, 'h723')
    b = inventory.main
    aux_roles = inventory.harness.aux_roles
    if not aux_roles:
        raise SystemExit('declare the aux harness, with wired = true: no wired harness of the H723 has aux_roles')
    lock_path = resource_lock_path('h723')
    require_recovered(lock_path, 'h723')
    cli = CdcDevice(args.cli, b.protocol, inventory=inventory, transcript=args.out / 'cli.jsonl')
    is_spi = args.transport == 'spi'
    bus_type = SPI if is_spi else I2C
    loop_id, loop_rate = (0, 1000) if is_spi else (1, 100)
    node_id = 0 if is_spi else (0x30 if aux == 'f411' else 0x28)
    nrst_code = pin_code(aux_roles['aux_nrst'])
    if is_spi:
        bus_cfg = dict(sclk=pin_code(aux_roles['aux_sclk']), mosi=pin_code(aux_roles['aux_mosi']),
                       miso=pin_code(aux_roles['aux_miso']), cs0=pin_code(aux_roles['aux_cs0']),
                       unit=h723_pins.bus_unit('spi', sclk=aux_roles['aux_sclk'],
                                               mosi=aux_roles['aux_mosi'], miso=aux_roles['aux_miso']),
                       clock_hz=clock_hz or 10_000_000)
        main_bus_pins = {'sclk': bus_cfg['sclk'], 'mosi': bus_cfg['mosi'], 'cs0': bus_cfg['cs0']}
    else:
        bus_cfg = dict(sda=pin_code(aux_roles['aux_sda']), scl=pin_code(aux_roles['aux_scl']),
                       unit=h723_pins.bus_unit('i2c', sda=aux_roles['aux_sda'], scl=aux_roles['aux_scl']),
                       clock_hz=clock_hz or 400_000)
        main_bus_pins = {'sda': bus_cfg['sda'], 'scl': bus_cfg['scl']}
    return lock_path, cli, is_spi, bus_type, loop_id, loop_rate, node_id, nrst_code, bus_cfg, main_bus_pins


def run_aux_drive(args) -> dict:
    require_confirm_pins(args)
    (lock_path, cli, is_spi, bus_type, loop_id, loop_rate,
     node_id, nrst_code, bus_cfg, main_bus_pins) = h723_aux_setup(args, aux=args.aux, clock_hz=args.clock_hz)
    aux_lock_path = resource_lock_path('aux-peer')
    main_reader = None if args.skip_main_regs else Stm32SwdReader('h723', args.programmer, sn=args.main_stlink_sn)
    if args.skip_aux_regs:
        aux_reader = None
    elif args.aux == 'f411':
        aux_reader = Stm32SwdReader('f411', args.programmer, sn=args.aux_stlink_sn)
    else:
        aux_reader = Esp32JtagReader(elf=args.aux_elf, use_server=True)

    if args.aux == 'f411':
        aux_pins = {'servo.pwm': h723_pins.code('PA8')}
        if is_spi:
            aux_pins.update({'motor.pwm': h723_pins.code('PA6'), 'motor.dir': h723_pins.code('PA5')})
        aux_link_pins = {'miso': h723_pins.code('PB14')} if is_spi else {
            'sda': h723_pins.code('PB3'), 'scl': h723_pins.code('PB10')}
        aux_motor_cfg = dict(pwm_pin=h723_pins.code('PA6'), dir_pin=h723_pins.code('PA5'), unit=3)
        aux_servo_cfg = dict(pwm_pin=aux_pins['servo.pwm'], unit=1, ledc_timer=0xFF)
    else:
        aux_pins = {'servo.pwm': 8}
        if is_spi:
            aux_pins.update({'motor.pwm': 1, 'motor.dir': 2})
        aux_link_pins = {'miso': 13} if is_spi else {'sda': 4, 'scl': 5}
        aux_motor_cfg = dict(pwm_pin=1, dir_pin=2, unit=0)
        aux_servo_cfg = dict(pwm_pin=8, unit=0, ledc_timer=0)
    all_aux_pins = {**aux_link_pins, **aux_pins}

    report = {'mode': 'aux-drive', 'aux': args.aux, 'transport': args.transport, 'verdict': 'fail', 'checks': {}}
    jtag_note = ('NOTE: S3 aux was halted over JTAG; reset/reboot the S3 aux before arming so its watchdogs re-enable.'
                 if isinstance(aux_reader, Esp32JtagReader) else None)
    with ExitStack() as stack:
        stack.enter_context(report_session(args.out, report, after_note=jtag_note))
        cmd_label = f'pin_drive_bench aux-drive {args.aux} {args.transport}'
        stack.enter_context(BenchLock(lock_path, command=cmd_label))
        stack.enter_context(BenchLock(aux_lock_path, command=cmd_label))
        if isinstance(aux_reader, Esp32JtagReader):
            stack.enter_context(aux_reader)
        info, snapshot = preflight(cli)
        snapshot.temporary = [(bus_type, 'pd_bus'), (LINK, 'pd_aux'), (AUX_SERVO, 'pd_asrv')]
        if is_spi:
            snapshot.temporary.append((AUX_MOTOR, 'pd_amot'))
        with preserve_layout(cli, info, snapshot):
            bus_i = cli('add', bus_type, 'pd_bus', loop_id)['instance']
            lnk_i = cli('add', LINK, 'pd_aux', loop_id)['instance']
            srv_i = cli('add', AUX_SERVO, 'pd_asrv', loop_id)['instance']
            mot_i = cli('add', AUX_MOTOR, 'pd_amot', loop_id)['instance'] if is_spi else None
            setup_sets = [
                *assignments(cli, bus_type, bus_i, **bus_cfg),
                *assignments(cli, LINK, lnk_i, bus=wiring(bus_type, bus_i), node_id=node_id, nrst=nrst_code),
                *assignments(cli, AUX_SERVO, srv_i, node=wiring(LINK, lnk_i), **aux_servo_cfg),
            ]
            if is_spi:
                setup_sets += assignments(cli, AUX_MOTOR, mot_i, node=wiring(LINK, lnk_i), **aux_motor_cfg)
            cli('set', *setup_sets)
            cli('set', f'5:{loop_id}:1={loop_rate}')
            cli.reboot()
            report['checks']['initial_cyclic'] = wait_cyclic(cli, lnk_i, loop_id)

            aux_defaults = {k: (s3_default_reg(p) if args.aux == 's3' else 1) for k, p in all_aux_pins.items()}
            main_defaults = {**{k: 1 for k in main_bus_pins}, 'nrst': 0}
            if main_reader is not None:
                regs = main_reader.read_pins({**main_bus_pins, 'nrst': nrst_code})
                report['checks']['main_regs_auto'] = regs
                expect_regs(regs, main_defaults, 'main auto')
            if aux_reader is not None:
                regs = aux_reader.read_pins(all_aux_pins)
                report['checks']['aux_regs_auto'] = regs
                expect_regs(regs, aux_defaults, 'aux auto')

            # Live-change main bus pins + aux link role and channel pins.
            main_ov = 'low'
            aux_link_ov = 'low'
            aux_chan_ov = 'high' if args.aux == 'f411' else 'low'
            live_sets = [
                *assignments(cli, bus_type, bus_i, **{f'{k}.drive': LEVELS[main_ov] for k in main_bus_pins}),
                *assignments(cli, LINK, lnk_i, **{f'{k}.drive': LEVELS[aux_link_ov] for k in aux_link_pins}),
                *assignments(cli, AUX_SERVO, srv_i, **{'pwm_pin.drive': LEVELS[aux_chan_ov]}),
            ]
            expected_aux_ov = {**{k: LEVEL_REG[aux_link_ov] for k in aux_link_pins},
                               'servo.pwm': LEVEL_REG[aux_chan_ov]}
            if is_spi:
                live_sets += assignments(cli, AUX_MOTOR, mot_i,
                                         **{'pwm_pin.drive': LEVELS[aux_chan_ov], 'dir_pin.drive': LEVELS['low']})
                expected_aux_ov.update({'motor.pwm': LEVEL_REG[aux_chan_ov], 'motor.dir': LEVEL_REG['low']})
            cli('set', *live_sets)
            time.sleep(0.05)
            report['checks']['after_live_change'] = wait_cyclic(cli, lnk_i, loop_id)
            assert not diag_active(cli, LINK, DRIVE_NOT_APPLIED, lnk_i), 'unexpected DriveNotApplied'

            if main_reader is not None:
                regs = main_reader.read_pins({**main_bus_pins, 'nrst': nrst_code})
                report['checks']['main_regs_override'] = regs
                expect_regs(regs, {**{k: LEVEL_REG[main_ov] for k in main_bus_pins}, 'nrst': 0}, 'main override')
            if aux_reader is not None:
                regs = aux_reader.read_pins(all_aux_pins)
                report['checks']['aux_regs_override'] = regs
                expect_regs(regs, expected_aux_ov, 'aux override')
                if args.aux == 'f411':
                    comp = aux_reader.read_compensation()
                    report['checks']['f411_compensation'] = comp
                    assert comp['cmpcr']['cmp_pd'] == 1 and comp['cmpcr']['ready'] == 1, comp

            # Optional I2C reopen check: hold SDA/SCL low briefly, confirm main OSPEEDR survives reopen.
            if not is_spi and args.prompt_i2c_reopen:
                before_rec = diag_count(cli, I2C, I2C_RECOVERIES, bus_i)
                input('Hold I2C SDA low for ~1 s, release, then press Enter... ')
                wait_until(lambda: diag_count(cli, I2C, I2C_RECOVERIES, bus_i) > before_rec, 'I2C recovery count')
                report['checks']['after_i2c_reopen'] = wait_cyclic(cli, lnk_i, loop_id)
                if main_reader is not None:
                    regs = main_reader.read_pins(main_bus_pins)
                    report['checks']['main_regs_after_i2c_reopen'] = regs
                    expect_regs(regs, {k: LEVEL_REG[main_ov] for k in main_bus_pins}, 'after I2C reopen')

            # Optional aux restart check: reset aux, confirm session restarts and re-applies override.
            if args.prompt_aux_reset:
                before_resets = int(read_signals(cli, loop_id, f'{LINK}:{lnk_i}:{LINK_RESETS}')[0])
                input(f'Press and release {args.aux.upper()} reset button, then press Enter... ')
                wait_until(lambda: int(read_signals(cli, loop_id, f'{LINK}:{lnk_i}:{LINK_RESETS}')[0]) > before_resets,
                           'aux reset count')
                report['checks']['after_aux_reset'] = wait_cyclic(cli, lnk_i, loop_id)
                if aux_reader is not None:
                    regs = aux_reader.read_pins(all_aux_pins)
                    report['checks']['aux_regs_after_reset'] = regs
                    expect_regs(regs, expected_aux_ov, 'after aux reset')

            # SAVE + reboot persistence.
            cli('save')
            cli.reboot()
            report['checks']['after_save_reboot'] = wait_cyclic(cli, lnk_i, loop_id)
            if aux_reader is not None:
                regs = aux_reader.read_pins(all_aux_pins)
                report['checks']['aux_regs_post_reboot'] = regs
                expect_regs(regs, expected_aux_ov, 'post save+reboot')

            report['verdict'] = 'pass'
    print(f"PASS pin_drive_bench aux-drive ({args.aux} {args.transport})", flush=True)
    return report


def run_f411_boot(args) -> dict:
    require_confirm_pins(args)
    (lock_path, cli, is_spi, bus_type, loop_id, loop_rate,
     node_id, nrst_code, bus_cfg, _) = h723_aux_setup(args, aux='f411')
    aux_lock_path = resource_lock_path('aux-peer')
    drive_cfg = ({'miso.drive': LEVELS[args.level]} if is_spi
                 else {'sda.drive': LEVELS[args.level], 'scl.drive': LEVELS[args.level]})

    report = {'mode': 'f411-boot', 'transport': args.transport, 'level': args.level,
              'pre_pin_drive': bool(args.pre_pin_drive), 'verdict': 'fail', 'checks': {}}
    cmd_label = f'pin_drive_bench f411-boot {args.transport}'
    with (report_session(args.out, report),
          BenchLock(lock_path, command=cmd_label),
          BenchLock(aux_lock_path, command=cmd_label)):
        info, snapshot = preflight(cli)
        snapshot.temporary = [(bus_type, 'pd_bus'), (LINK, 'pd_aux')]
        with preserve_layout(cli, info, snapshot):
            bus_i = cli('add', bus_type, 'pd_bus', loop_id)['instance']
            lnk_i = cli('add', LINK, 'pd_aux', loop_id)['instance']
            cli('set',
                *assignments(cli, bus_type, bus_i, **bus_cfg),
                *assignments(cli, LINK, lnk_i, bus=wiring(bus_type, bus_i), node_id=node_id,
                             nrst=nrst_code, **drive_cfg))
            cli('set', f'5:{loop_id}:1={loop_rate}')
            cli.reboot()
            if not args.pre_pin_drive:
                report['checks']['before_update'] = wait_cyclic(cli, lnk_i, loop_id)

            update = cli('aux-update', f'{LINK}:{lnk_i}', str(args.image), timeout=180)
            report['checks']['update'] = update
            state = diag_state(cli, LINK, DRIVE_NOT_APPLIED, lnk_i)
            report['checks']['drive_not_applied_state'] = state
            if args.pre_pin_drive:
                assert state & DIAG_OCCURRED, ('expected DriveNotApplied on pre-PIN_DRIVE bootloader', state)
            else:
                assert state == 0, ('expected DriveNotApplied never raised on current bootloader', state)
            report['checks']['after_update'] = wait_cyclic(cli, lnk_i, loop_id)
            report['verdict'] = 'pass'
    print(f"PASS pin_drive_bench f411-boot ({args.transport}, pre_pin_drive={args.pre_pin_drive})", flush=True)
    return report


def run_read_regs(args) -> dict:
    lock_name = {'s3': 'bench', 'h723': 'h723', 'f411': 'f411'}[args.mcu]
    with BenchLock(resource_lock_path(lock_name), command=f'pin_drive_bench read-regs {args.mcu}'):
        if args.mcu == 's3':
            reader = Esp32JtagReader(elf=args.elf)
            pins = {p: int(p) for p in args.pins}
            out = {'mcu': 's3', 'pins': reader.read_pins(pins)}
            print('NOTE: ESP32-S3 was halted over JTAG; reset/reboot it before arming so its watchdogs re-enable.',
                  file=sys.stderr, flush=True)
        else:
            reader = Stm32SwdReader(args.mcu, args.programmer, sn=args.stlink_sn)
            pins = {p: p for p in args.pins}
            out = {'mcu': args.mcu, 'pins': reader.read_pins(pins), 'compensation': reader.read_compensation()}
    print(json.dumps(out, indent=2), flush=True)
    return out


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='cmd', required=True)

    p_main = sub.add_parser('main-bare', help='Bare-board main controller register & drive check')
    p_main.add_argument('--board', choices=('s3', 'h723'), required=True)
    p_main.add_argument('--cli', required=True)
    p_main.add_argument('--out', type=Path, required=True)
    p_main.add_argument('--inventory', type=Path, help='bench inventory (default: the configured one)')
    p_main.add_argument('--endpoint')
    p_main.add_argument('--programmer')
    p_main.add_argument('--stlink-sn')
    p_main.add_argument('--elf')
    p_main.add_argument('--skip-regs', action='store_true')
    p_main.add_argument('--confirm-pins', action='store_true',
                        help='confirm outputs/buses are safe to drive and arm')

    p_aux = sub.add_parser('aux-drive', help='Wired H723 + aux register & live-change check')
    p_aux.add_argument('--aux', choices=('s3', 'f411'), required=True)
    p_aux.add_argument('--transport', choices=('spi', 'i2c'), required=True)
    p_aux.add_argument('--cli', required=True)
    p_aux.add_argument('--out', type=Path, required=True)
    p_aux.add_argument('--inventory', type=Path, help='bench inventory (default: the configured one)')
    p_aux.add_argument('--clock-hz', type=int)
    p_aux.add_argument('--programmer')
    p_aux.add_argument('--main-stlink-sn')
    p_aux.add_argument('--aux-stlink-sn')
    p_aux.add_argument('--aux-elf')
    p_aux.add_argument('--skip-main-regs', action='store_true')
    p_aux.add_argument('--skip-aux-regs', action='store_true')
    p_aux.add_argument('--prompt-i2c-reopen', action='store_true')
    p_aux.add_argument('--prompt-aux-reset', action='store_true')
    p_aux.add_argument('--confirm-pins', action='store_true',
                       help='confirm wired aux bus and channel pins are safe to drive')

    p_boot = sub.add_parser('f411-boot', help='F411 bootloader update check (changed level / pre-PIN_DRIVE)')
    p_boot.add_argument('--transport', choices=('spi', 'i2c'), required=True)
    p_boot.add_argument('--cli', required=True)
    p_boot.add_argument('--image', type=Path, required=True)
    p_boot.add_argument('--out', type=Path, required=True)
    p_boot.add_argument('--inventory', type=Path, help='bench inventory (default: the configured one)')
    p_boot.add_argument('--level', choices=('low', 'medium', 'high', 'very_high'), default='low')
    p_boot.add_argument('--pre-pin-drive', action='store_true')
    p_boot.add_argument('--confirm-pins', action='store_true',
                        help='confirm F411 bus wiring is safe to drive and update')

    p_reg = sub.add_parser('read-regs', help='One-shot hardware register read')
    p_reg.add_argument('--mcu', choices=('h723', 'f411', 's3'), required=True)
    p_reg.add_argument('--pins', nargs='+', required=True)
    p_reg.add_argument('--programmer')
    p_reg.add_argument('--stlink-sn')
    p_reg.add_argument('--elf')

    args = parser.parse_args(argv)
    if hasattr(args, 'out') and args.out is not None:
        args.out.mkdir(parents=True, exist_ok=True)
    {'main-bare': run_main_bare, 'aux-drive': run_aux_drive,
     'f411-boot': run_f411_boot, 'read-regs': run_read_regs}[args.cmd](args)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
