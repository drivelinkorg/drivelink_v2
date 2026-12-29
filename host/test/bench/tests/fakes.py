"""Offline CLI models: saved and pending bench layouts, and a board with two OTA slots. And bench files."""
from contextlib import contextmanager
import hashlib
from pathlib import Path
import re
import tempfile
from unittest.mock import patch

import aux_bus_bench as bench
from bench import Snapshot, confirm, read_bench
from bench.cli import CliError
from bench.layout import SAFE_MODE
from bench.lock import FIXTURE_LOCK_ENV, LOCK_ENV


EXAMPLE = Path(__file__).resolve().parents[4] / 'docs' / 'bench.example.toml'


def bench_text(*wired, text=None):
    """The example bench file, or `text`, with exactly these harnesses wired."""
    text = EXAMPLE.read_text(encoding='utf-8') if text is None else text
    names = re.findall(r'^\[harness\.([a-z0-9-]+)\]$', text, re.MULTILINE)
    assert set(wired) <= set(names), (wired, names)
    for name in names:
        text, found = re.subn(rf'(\[harness\.{name}\]\nwired = )\w+', rf'\g<1>{str(name in wired).lower()}', text)
        assert found == 1, name
    return text


def private_locks(directory):
    """The environment that keeps every bench lock in `directory`, whatever the machine config names."""
    root = Path(directory).resolve()
    return {LOCK_ENV: str(root / 'bench.lock'), FIXTURE_LOCK_ENV: str(root / 'fixture.lock'), **{
        f'DRIVELINK_{name}_BENCH_LOCK': str(root / f'bench-{name.lower().replace("_", "-")}.lock')
        for name in ('H723', 'F411', 'AUX_PEER')}}


@contextmanager
def private_bench():
    """Keeps the locks and the wiring confirmations of a whole test module away from the bench's own."""
    with tempfile.TemporaryDirectory() as directory, patch.dict('os.environ', private_locks(directory)):
        yield


@contextmanager
def harness_moved(path):
    """A person confirmed the harness `fixture` in the bench file at `path`, then wired `a` instead. What runs inside must
    end that confirmation: afterwards the old harness is wired again, and nothing may be confirmed."""
    write = lambda *wired: path.write_text(bench_text(*wired, text=path.read_text(encoding='utf-8')), encoding='utf-8')
    write('fixture')
    confirm.confirm(path, 'fixture', 'terminal', confirm.question(read_bench(path), 'fixture')['digest'])
    write('a')
    yield
    write('fixture')
    assert not confirm.refresh(read_bench(path)), 'the ended confirmation came back'


def with_bare_roles(text):
    """The bench file `text` with the H723's bare roles of the example declared, on unconnected pins."""
    start = text.index('# [boards.h723.harness.roles]')
    commented = text[start:text.index('\n\n', start)]
    declared = '\n'.join(line[2:] for line in commented.splitlines())
    pins = re.findall(r'= ("P\w+")', declared)
    return text.replace(commented, declared).replace('unconnected = []', f'unconnected = [{", ".join(pins)}]', 1)


def held_locks(directory):
    return {path.name for path in Path(directory).glob('*.lock')}


def group_state(groups, ms):
    """Python copy of `stm32_boot::ledGroupStateAt()` (firmware/platforms/stm32/boot/src/led_code.cpp)."""
    phase = ms % (2200 + sum(count * 300 + 1100 for count in groups))
    for count in groups:
        if phase < count * 300 + 1100:
            return phase < count * 300 and phase % 300 < 150
        phase -= count * 300 + 1100
    return False


class BenchCli:
    endpoint = 'serial://COM3'
    cli_path = Path('drivelink-cli')

    def __init__(self):
        self.info = {
            'device_id': 'test-board', 'firmware_version': 'test-fw', 'flags': 0,
            'loops': [{'id': 0, 'realtime': True}, {'id': 1, 'realtime': False}],
        }
        self.original = [dict(type=5, instance=i, loop=255, label=label, state=0)
                         for i, label in enumerate(('control', 'sensor'))]
        self.original_values = {'5:0:1': 1000, '5:1:1': 100, '0:0:4': 200}
        self.running = list(self.original)
        self.pending = list(self.original)
        self.saved = list(self.original)
        self.values = dict(self.original_values)
        self.fail_reboot = ''
        self.offline = False
        self.removals = []
        self.fail_remove = False
        self.commands = []

    def restore_target(self):
        return ['--endpoint', self.endpoint]

    def connect(self):
        if self.offline:
            raise ConnectionError('serial device unavailable')
        return self.info

    def reboot(self):
        self('save')
        self('reboot')
        if self.fail_reboot:
            failure = self.fail_reboot
            self.fail_reboot = ''
            self.offline = failure == 'offline'
            if failure == 'safe':
                self.info['flags'] |= SAFE_MODE
            raise AssertionError(f'original bench failure ({failure})')
        return self.connect()

    def __call__(self, op, *args):
        self.connect()
        self.commands.append((op, *args))
        if op == 'info':
            return self.info
        if op == 'types':
            return [{'type': t, 'name': name} for t, name in (
                (bench.SPI, 'bus.spi'), (bench.I2C, 'bus.i2c'),
                (bench.LINK, 'link.aux'), (bench.SERVO, 'actuator.aux_servo_pwm'))]
        if op == 'status':
            return {'arm_state': 0, 'flags': 0}
        if op == 'groups':
            return {'groups': []}
        if op in ('disarm', 'cmd-clear', 'sub-clear', 'capture-abort'):
            return {}
        if op == 'discard':
            self.pending = list(self.running)
            return {}
        if op == 'instances':
            return self.pending if args else self.running
        if op in ('get', 'get-pending'):
            return {'typed_values': [self.values[r] for r in args]}
        if op == 'set':
            for item in args:
                ref, val = item.split('=')
                self.values[ref] = val == 'true' if val in ('true', 'false') else int(val)
            return {}
        if op == 'remove':
            self.removals.append(args)
            self.pending = [r for r in self.pending if (r['type'], r['instance']) != args]
            if self.fail_remove:
                self.fail_remove = False
                raise ConnectionError('response dropped after remove')
            return {}
        if op == 'save':
            self.saved = list(self.pending)
            return {}
        if op in ('reboot', 'exit-safe-mode'):
            self.running = list(self.saved)
            if op == 'exit-safe-mode':
                self.info['flags'] &= ~SAFE_MODE
            return {}
        raise AssertionError((op, args))

    def setup_layout(self, layout, loop):
        self.pending = list(self.original)
        found = []
        for type_id, label in bench.devices(layout):
            self.pending.append(dict(type=type_id, instance=0, loop=loop, label=label, state=0))
            found.append((type_id, 0))
        ref = f'5:{loop}:1'
        self.values[ref] = layout[3]
        return found, 0, 0, [f'{ref}={layout[3]}']

    def preflight(self, cli):
        return self.info, Snapshot(self.info['device_id'], self.original,
                                   list(self.original_values), list(self.original_values.values()))


class Refused(Exception):
    """A refusal with its protocol detail, on its way to an exit 5."""


class OtaBoard:
    """A disarmed bare board with two app slots and rollback, as the OTA commands show it.

    `slots` holds the ELF of each slot. `fail_at` makes the command with that number fail, before it runs
    or, with `lost_reply`, after it ran. `unrecorded` is an unconfirmed image whose trial the H723's loader
    could not record: the app refuses to confirm it, and the next boot starts the trial.
    """
    LOOPS = [{'id': 0, 'realtime': True}]

    def __init__(self, protocol_version, running, slot=0):
        self.slots = {slot: running, 1 - slot: None}
        self.running = self.boot = self.confirmed = slot
        self.state = self.size = self.offset = 0
        self.digest, self.data = '', b''
        self.info = dict(device_id='02444c010203', protocol_version=protocol_version, flags=0, loops=self.LOOPS,
                         firmware_version='0.3', mcu_kind=1, board_id=1)
        self.arm_state = 0
        self.commands, self.reboots = [], []
        self.fail_at, self.lost_reply = None, False
        self.unrecorded = False

    @property
    def pending(self):
        return self.running != self.confirmed

    def status(self):
        return dict(state=self.state, running_slot=self.running, boot_slot=self.boot, elf_sha256=self.slots[self.running],
                    pending_confirm=self.pending, offset=self.offset, size=self.size, capacity=1 << 20)

    def connect(self, timeout=20, probe='info'):
        return self(probe)

    def reboot(self, save=True, *, probe='info', timeout=20):
        self.reboots.append((save, probe, timeout))
        self('reboot')
        return self.connect(timeout, probe)

    def __call__(self, op, *args, code=0, timeout=None):
        self.commands.append((op, *args))
        failing = len(self.commands) == self.fail_at
        if failing and not self.lost_reply:
            raise CliError((op,), 4, None, '', 'made to fail')
        try:
            result, exit_code = getattr(self, 'do_' + op.replace('-', '_'))(*args), 0
        except Refused as refusal:
            result, exit_code = dict(result=1, detail=refusal.args[0]), 5
        if failing or exit_code != code:
            raise CliError((op,), 4 if failing else exit_code, result, '', 'unexpected CLI result')
        return result

    def do_info(self):
        return self.info

    def do_status(self):
        return dict(arm_state=self.arm_state, flags=0)

    def do_instances(self):
        return [dict(type=5, instance=0)]

    def do_get(self, *refs):
        return dict(values=[1] * len(refs))

    def do_disarm(self):
        self.arm_state = 0
        return {}

    def do_bench_crash(self):
        raise Refused(9)

    def do_arm(self):
        raise Refused(48 if self.pending else 47 if self.state else 41)

    def do_ota_status(self):
        return self.status()

    def do_ota_confirm(self):
        if self.arm_state or self.state:
            raise Refused(47)
        if self.unrecorded:
            raise Refused(46)
        self.confirmed = self.running
        return self.status()

    def do_ota_abort(self):
        if self.arm_state:
            raise Refused(1)
        if self.pending:
            raise Refused(48)
        self.state = self.size = self.offset = 0
        return self.status()

    def do_ota_begin(self, size, digest):
        if self.arm_state or self.pending or self.state:
            raise Refused(48 if self.pending else 47)
        self.state, self.size, self.offset, self.digest, self.data = 1, size, 0, digest, b''
        self.slots[1 - self.running] = None
        return self.status()

    def do_ota_write(self, offset, chunk):
        chunk = bytes.fromhex(chunk)
        if self.state != 1 or offset > self.offset:
            raise Refused(49)
        if offset < self.offset:
            if self.data[offset:offset + len(chunk)] != chunk:
                raise Refused(49)
            return self.status()
        self.data += chunk
        self.offset += len(chunk)
        return self.status()

    def do_ota_finish(self):
        if self.state != 1 or self.offset != self.size:
            raise Refused(46)
        if hashlib.sha256(self.data).hexdigest() != self.digest:
            raise Refused(50)
        if self.data[298:300] != b'\x01\x00':
            raise Refused(51)
        self.state = 2
        self.slots[1 - self.running] = self.data[344:376].hex()
        return self.status()

    def do_ota_upload(self, image, *options):
        data = Path(image).read_bytes()
        self.do_ota_begin(len(data), hashlib.sha256(data).hexdigest())
        self.do_ota_write(0, data.hex())
        self.do_ota_finish()
        if '--upload-only' in options:
            return self.status()
        self.boot = self.running = 1 - self.running
        self.state = self.size = self.offset = 0
        if '--no-confirm' not in options:
            self.do_ota_confirm()
        return dict(self.status(), confirmed=not self.pending)

    def do_reboot(self):
        """An ordinary reset: an unconfirmed image rolls back."""
        self.state = self.size = self.offset = 0
        if self.unrecorded:
            self.unrecorded = False
            return {}
        self.running = self.boot = self.confirmed
        return {}
