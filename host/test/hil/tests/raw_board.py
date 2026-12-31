"""A made-up main board for the raw smokes in `firmware/test/uart_comm/`: its core requests and its serial port.

It answers only what the smokes ask, as docs/protocol/core.md lays it out, on a virtual clock. With
`Board(..., usb=True)` the port goes away at each reset, comes back under another name, and the first
handle after it returned never works.
"""
from __future__ import annotations

import struct
from types import SimpleNamespace

from protocol import CORE_PROTOCOL_VERSION, UartCommProto, encode_frame

US = 1_000_000
UID = '13003b000251353036343835'
LINK_NAMES = ('link_rx', 'link_tx', 'usb_service', 'timer_service')
GROUP, SUBSCRIPTION = 0x90, 0xa0  # message types of the command group and the subscription
DIAG_QUERY, TIME_REQUEST = 0x23, 0x02  # a reply has 0x40 added
OK, MALFORMED, LOCKED, PENDING_REBOOT, BLOCKED, BAD_VALUE = 0, 1, 6, 8, 9, 4
MOTOR, ENCODER, FUSION = 112, 113, 115
SAFE_MODE_AFTER = 3
CRASH_COUNT_CLEARS_US = 30 * US


def raw_float(value):
    return struct.pack('<f', value)


def get_info(identity, *, device_id, count=0, flags=4, loops=()):
    """GET_INFO's reply body, as docs/protocol/core.md lays it out."""
    image = identity.image.encode()
    rows = b''.join(struct.pack('<BH', id_, len(name)) + name.encode() + struct.pack('<IB', rate, realtime)
                    for id_, name, rate, realtime in loops)
    return (b'\0' + struct.pack('<H', 0) * 2 + struct.pack('<IIHBB', 1, 2, 3, count, flags) + bytes((len(loops),))
            + rows + bytes((len(device_id),)) + device_id + b'\0' + struct.pack('<I', 0)
            + struct.pack('<BBHIB', identity.mcu, identity.cores, identity.board, 7, identity.transport)
            + bytes((len(image),)) + image + b'\0')


class Clock:
    """Stands in for the `time` module of the smokes."""

    def __init__(self):
        self.us = 100 * US

    def monotonic(self):
        return self.us / US

    def sleep(self, seconds):
        self.us += max(0, round(seconds * US))


class PortGone(OSError):
    """pyserial's SerialException is an OSError too."""


class Board:
    """The core of a bare board: two loops, the mocks a smoke adds, and what resets it.

    `faults=False` is an image that accepts BenchStall and BenchCrash and does nothing; `bench=False`
    refuses them.
    """

    LOOPS = ((0, 'control', 1000, 1), (1, 'background', 100, 0))

    def __init__(self, clock, identity, *, usb=False, bench=True, faults=True, record=None, watchdog_s=5,
                 boot_us=1_200_000, uptime_us=60 * US):
        self.clock, self.identity, self.usb, self.bench, self.faults = clock, identity, usb, bench, faults
        # The S3 reports its MAC, the H723 its UID.
        self.device_id = bytes.fromhex(UID) if usb else bytes.fromhex('02444c010203')
        self.record_changes = record or {}  # fields of the crash record to report instead
        self.watchdog_us, self.boot_time_us = watchdog_s * US, boot_us
        self.saved, self.modules = {}, {}  # (type, instance) -> label
        self.added = []  # every (type, label) that a smoke added
        self.values = {(0, 0, 3): 0, (0, 0, 4): 500, (5, 0, 3): 1, **{(0, 0, item): 16 for item in range(16, 21)}}
        self.saved_values = dict(self.values)
        self.crash_count, self.safe_mode = 0, False
        self.port_name, self.stale_handles = 'COM7', 0
        self.resets = []  # (kind, uptime at the reset)
        self.record = struct.pack('<BB', 3, 0)
        self.start(clock.us - uptime_us)

    # -- time ------------------------------------------------------------------------------------

    def start(self, at_us):
        self.booted_us, self.reset_at = at_us, None
        self.arm, self.latched, self.reason, self.fault_active, self.blocked = 0, False, 0, False, False
        self.group = self.sub = None
        self.command = 0.0
        self.last_command_us = at_us
        self.stall_from, self.stall_until = None, at_us
        self.held = b''  # replies that wait for the end of a stall
        self.counter = 0
        self.modules = {} if self.safe_mode else dict(self.saved)
        self.values = dict(self.saved_values)
        self.next_status_us = self.next_sample_us = at_us

    @property
    def uptime_us(self):
        return self.clock.us - self.booted_us

    def present(self):
        """Whether the USB port is listed now."""
        self.advance()
        return not self.usb or self.uptime_us >= 0

    def reset(self, kind, at_us, task=b'', pc=0, cause=0):
        up = at_us - self.booted_us
        self.resets.append((kind, up / US))
        if kind == 'reboot':
            self.record = struct.pack('<BB', 3, 0)
            self.crash_count = 0
        else:
            if up >= CRASH_COUNT_CLEARS_US:
                self.crash_count = 0
            self.crash_count += 1
            fields = dict(reset_reason=4 if kind == 'panic' else 6, kind=1 if kind == 'panic' else 2, cpu=0, pc=pc,
                          cause=cause, address=0, elf=b'\xab' * 32, task=task)
            self.record = struct.pack('<BBBIII32s16s', *{**fields, **self.record_changes}.values())
        self.safe_mode = self.crash_count >= SAFE_MODE_AFTER
        self.start(at_us + self.boot_time_us)
        if self.usb:
            self.port_name = 'COM8' if self.port_name == 'COM7' else 'COM7'
            self.stale_handles = 1

    def advance(self):
        now = self.clock.us
        if self.reset_at is not None and now >= self.reset_at[0]:
            at, kind, record = self.reset_at
            self.reset(kind, at, **record)
        if self.arm == 1:
            if self.stall_from is not None and now >= self.stall_from + 50_000:
                self.arm, self.latched, self.reason = 2, True, 4
            elif now - self.last_command_us >= self.values[0, 0, 4] * 1000:
                self.arm, self.reason, self.command = 0, 2, 0.0

    # -- frames ----------------------------------------------------------------------------------

    def starved(self):
        """A busy loop holds the only core: nothing answers and nothing is sent."""
        return self.identity.cores == 1 and self.clock.us < self.stall_until

    def frames(self):
        """The frames that the board sends up to now, beside the replies that went out at once."""
        self.advance()
        now = self.clock.us
        if now < self.booted_us or self.starved():
            return b''
        out, self.held = self.held, b''
        if now >= self.next_status_us:
            self.next_status_us = now + 50_000
            rows = 0 if self.safe_mode else len(self.LOOPS)
            out += encode_frame(0x80, struct.pack('<BBHQBBBBBB', CORE_PROTOCOL_VERSION, 0, self.counter & 65535,
                                                  self.uptime_us, self.arm, 0, 0, 0, 255, rows)
                                + bytes(5 * rows) + bytes((self.reason,)))
            self.counter += 1
        if self.sub and now >= self.next_sample_us:
            self.next_sample_us = now + 10_000
            out += encode_frame(SUBSCRIPTION, bytes((CORE_PROTOCOL_VERSION, 1)) + bytes(10)
                                + raw_float(self.command) + raw_float(self.command))
        return out

    def receive(self, kind, payload):
        self.advance()
        if kind == GROUP:
            values = payload[4:]
            self.last_command_us = self.clock.us
            if self.arm == 1 and values:
                self.command = struct.unpack('<f', values)[0]
            return b''
        if kind == DIAG_QUERY:
            version, sequence, op = payload[:3]
            return encode_frame(DIAG_QUERY | 0x40, bytes((version, sequence, op, 0)) + bytes(11 if op == 1 else 2))
        if kind == TIME_REQUEST:  # a wrong length or version is dropped
            if len(payload) != 3 or payload[0] != 1:
                return b''
            return encode_frame(TIME_REQUEST | 0x40, payload + struct.pack('<QQ', self.uptime_us, self.uptime_us + 1))
        version, sequence, family, op = payload[:4]
        result, body = self.answer(family, op, payload[4:])
        reply = encode_frame(0x41, bytes((version, sequence, family, op, result, 0)) + body)
        if self.starved():
            self.held += reply
            return b''
        return reply

    def info(self):
        loops = () if self.safe_mode else self.LOOPS
        return get_info(self.identity, device_id=self.device_id, count=0 if self.safe_mode else len(self.LOOPS) + len(self.modules),
                        flags=4 | (8 if self.safe_mode else 0), loops=loops)

    def answer(self, family, op, body):
        handler = getattr(self, f'on_{family}_{op}', None)
        assert handler, f'the smoke asked for {family}/{op}, which this board does not know'
        found = handler(body)
        return found if isinstance(found, tuple) else (OK, found or b'')

    def on_1_1(self, body):
        return self.info()

    def on_1_2(self, body):
        if self.latched or self.blocked:
            return BLOCKED, b''
        self.arm, self.last_command_us, self.command = 1, self.clock.us, 0.0

    def on_1_3(self, body):
        self.arm, self.command = (2 if self.latched else 0), 0.0

    def on_1_4(self, body):
        if self.fault_active:
            return BLOCKED, b''
        self.arm, self.latched = 0, False

    def on_1_5(self, body):
        if self.arm == 1:
            return LOCKED, b''
        self.saved, self.saved_values = dict(self.modules), dict(self.values)

    def on_1_8(self, body):
        self.reset_at = self.clock.us + 20_000, 'reboot', {}

    on_1_9 = on_1_8

    def on_1_14(self, body):
        return self.record

    def on_1_253(self, body):
        if not self.bench:
            return MALFORMED, b''
        loop, ms = struct.unpack('<BH', body)
        if self.faults:
            self.stall_from, self.stall_until = self.clock.us, self.clock.us + ms * 1000
            if ms * 1000 >= self.watchdog_us:
                record = dict(task=LINK_NAMES[loop].encode()) if self.usb else dict(pc=0x42001234)
                self.reset_at = self.clock.us + self.watchdog_us + 1000, 'watchdog', record

    def on_1_254(self, body):
        if not self.bench:
            return MALFORMED, b''
        if self.faults:
            self.reset_at = self.clock.us + 20_000, 'panic', (
                dict(pc=0x0800_1234, cause=0x10000) if self.usb else dict(pc=0x42001234))

    def on_2_1(self, body):
        return struct.pack('<HHB', len(self.LOOPS) + len(self.modules), 65535, 1)

    def on_2_2(self, body):
        type_, _, length = body[:3]
        label = body[3:3 + length].decode()
        self.modules[type_, 0] = label
        self.added.append((type_, label))
        return bytes((0,))

    def on_2_3(self, body):
        del self.modules[body[0], body[1]]

    def on_3_1(self, body):
        return struct.pack('<HHB', 4, 65535, 1)

    on_3_2 = on_3_4 = on_3_1

    def on_4_1(self, body):
        refs = struct.iter_unpack('<BBH', body[1:])
        return bytes((body[0],)) + b''.join(struct.pack('<I', self.values[ref]) for ref in refs)

    def on_4_2(self, body):
        type_, instance, item, value = struct.unpack('<BBHI', body[1:])
        if type_ == ENCODER:
            return PENDING_REBOOT, b''
        if (type_, instance, item) == (0, 0, 16):
            return BAD_VALUE, b''
        if self.arm == 1:
            return LOCKED, b''
        self.values[type_, instance, item] = value

    def on_5_1(self, body):
        self.sub = True
        return bytes((1, SUBSCRIPTION))

    def on_5_4(self, body):
        self.group = True
        return bytes((1, GROUP))

    def on_5_5(self, body):
        return LOCKED if self.arm == 1 else OK, b''

    def on_5_6(self, body):
        return struct.pack('<HHB', 0, 65535, 0)

    def on_8_1(self, body):
        type_, _, action, first, second, *_ = struct.unpack_from('<BBH4IH', body)
        if action == 770 and first == 0:
            self.blocked = bool(second)
        elif action == 770:
            self.fault_active = bool(second)
            if second:
                self.arm, self.latched, self.reason = 2, True, 3
        return bytes(18) + body[struct.calcsize('<BBH4IH'):]


class Port:
    """A pyserial handle on a `Board`. It dies with the reset, or never lived if it is stale."""

    def __init__(self, board, port=None, baudrate=None, timeout=.1, write_timeout=None):
        self.board, self.port, self.timeout = board, port, timeout
        self.dtr = True
        self.received = bytearray()
        if port is not None:
            self.open()

    def open(self):
        if not self.board.present() or (self.board.usb and self.port != self.board.port_name):
            raise PortGone(f'could not open port {self.port}')
        assert not (self.board.usb and self.dtr), 'the port was opened with DTR set'
        self.boot = self.board.booted_us
        self.stale = self.board.stale_handles > 0
        self.board.stale_handles = max(0, self.board.stale_handles - 1)
        self.is_open = True

    def alive(self):
        self.board.advance()
        return not self.board.usb or (self.boot == self.board.booted_us and not self.stale)

    @property
    def in_waiting(self):
        assert self.is_open
        if not self.alive():
            raise PortGone('ClearCommError failed: the device is gone')
        self.received += self.board.frames()
        return len(self.received)

    def write(self, data):
        assert self.is_open
        if not self.alive():
            raise PortGone('WriteFile failed: the device is gone')
        if self.board.uptime_us >= 0:
            self.received += self.board.receive(*UartCommProto._scan(bytearray(data)))

    def read(self, size):
        if not self.received:
            self.board.clock.sleep(min(self.timeout, .01))
        data = bytes(self.received[:size])
        del self.received[:size]
        return data

    def close(self):
        self.is_open = False


def list_ports(board):
    """`serial.tools.list_ports` with this board, another one and a port without a serial number."""
    def comports():
        ports = [SimpleNamespace(device='COM3', vid=0x1209, pid=0x0010, serial_number='00' * 12, manufacturer=None,
                                 product=None),
                 SimpleNamespace(device='COM1', vid=None, pid=None, serial_number=None, manufacturer=None,
                                 product=None)]
        if board.usb and board.present():
            ports.append(SimpleNamespace(device=board.port_name, vid=0x1209, pid=0x0010, serial_number=UID.upper(),
                                         manufacturer='Microsoft', product=None))
        return ports
    return SimpleNamespace(comports=comports)
