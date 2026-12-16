"""Host client, binary protocol v4 codec, and reduction helpers for the RP2350 HIL fixture."""
from __future__ import annotations

from collections.abc import Iterator, Sequence
from contextlib import contextmanager, ExitStack
from dataclasses import asdict, dataclass
from enum import IntEnum, IntFlag
import math
import struct
import time
from typing import TYPE_CHECKING, Callable

from .endpoints import find_port

if TYPE_CHECKING:
    from .inventory import Inventory

PROTO_VERSION = 4
CAPTURE_CYCLES_PER_TICK = 5
MAX_CAPTURE_CHANNELS = 8
MAX_ACTIVE_CAPTURE_CHANNELS = 4
TARGET_MAIN_S3 = 0
TARGET_H723 = 2
H723_CAP_PWM = 4
H723_CAP_DIR = 5
H723_CAP_SERVO = 6
H723_CAP_PWMB = 7
MAX_BULK_EDGE_WORDS = 120
MAX_PAYLOAD = 512
FRAME_HEADER_LEN = 4
FRAME_CRC_LEN = 2
MAX_FRAME_BYTES = FRAME_HEADER_LEN + MAX_PAYLOAD + FRAME_CRC_LEN
MAX_ENCODED_BYTES = MAX_FRAME_BYTES + MAX_FRAME_BYTES // 254 + 1
REBOOT_TO_BOOTSEL_MAGIC = 0xB0075E11

FIXTURE_USB_VID = 0x1209
FIXTURE_USB_PID = 0x0011


class MsgType(IntEnum):
    HELLO_REQ = 0x01
    RESET_TARGET_REQ = 0x02
    SELF_QUAL_REQ = 0x03
    REBOOT_TO_BOOTSEL_REQ = 0x04
    GET_CLOCK_REQ = 0x05
    GPIO_CONFIG_REQ = 0x06
    GPIO_READ_REQ = 0x07
    GPIO_WRITE_REQ = 0x08
    QUAD_START_REQ = 0x09
    QUAD_STOP_REQ = 0x0A
    QUAD_STATUS_REQ = 0x0B
    QUAD_GLITCH_REQ = 0x0C
    CAPTURE_START_REQ = 0x0D
    CAPTURE_STOP_REQ = 0x0E
    CAPTURE_READ_REQ = 0x0F

    HELLO_RSP = 0x41
    RESET_TARGET_RSP = 0x42
    SELF_QUAL_RSP = 0x43
    REBOOT_TO_BOOTSEL_RSP = 0x44
    GET_CLOCK_RSP = 0x45
    GPIO_CONFIG_RSP = 0x46
    GPIO_READ_RSP = 0x47
    GPIO_WRITE_RSP = 0x48
    QUAD_START_RSP = 0x49
    QUAD_STOP_RSP = 0x4A
    QUAD_STATUS_RSP = 0x4B
    QUAD_GLITCH_RSP = 0x4C
    CAPTURE_START_RSP = 0x4D
    CAPTURE_STOP_RSP = 0x4E
    CAPTURE_READ_RSP = 0x4F

    BULK_EDGE_STREAM = 0x81
    BULK_BUS_TAP = 0x82


class Status(IntEnum):
    OK = 0
    ERR_UNKNOWN_OP = 1
    ERR_BAD_LEN = 2
    ERR_BAD_ARG = 3
    ERR_BUSY = 4
    ERR_UNSUPPORTED = 5
    ERR_QUAL_FAILED = 6


class Capability(IntFlag):
    RESET_LINES = 1 << 0
    SELF_QUAL = 1 << 1
    REBOOT_BOOTSEL = 1 << 2
    CAPTURE = 1 << 3
    GPIO = 1 << 4
    QUADRATURE = 1 << 5
    CLOCK = 1 << 6
    H723_RESET = 1 << 7
    H723_SIGNALS = 1 << 8


class ResetAction(IntEnum):
    RELEASE = 0
    PULSE_RESET = 1
    ENTER_BOOTLOADER = 2
    HOLD_RESET = 3


class ChannelRole(IntEnum):
    LOOP_TX0 = 1
    LOOP_TX1 = 2
    LOOP_RX0 = 3
    LOOP_RX1 = 4
    MAIN_EN = 5
    MAIN_BOOT = 6
    AUX_EN = 7
    AUX_BOOT = 8
    PWM_CAP = 9
    DIR_CAP = 10
    SERVO_CAP = 11
    QUAD_A = 12
    QUAD_B = 13
    IMU_SDA = 14
    IMU_SCL = 15
    UART_TX = 16
    UART_RX = 17
    H723_NRST = 18
    H723_LED = 19
    H723_PWM_CAP = 20
    H723_DIR_CAP = 21
    H723_SERVO_CAP = 22
    H723_PWMB_CAP = 23
    H723_QUAD_A = 24
    H723_QUAD_B = 25


class ChannelKind(IntEnum):
    SELF_QUAL_TX = 1
    SELF_QUAL_RX = 2
    RESET_OD = 3
    CAPTURE_IN = 4
    QUAD_OUT = 5
    I2C_TARGET = 6
    UART = 7
    SENSE_IN = 8


class GpioMode(IntEnum):
    INPUT_HIZ = 0
    INPUT_PULL_UP = 1
    INPUT_PULL_DOWN = 2
    OUTPUT = 3


class CaptureFlag(IntFlag):
    STREAM_BULK = 1 << 0


class BulkEdgeFlag(IntFlag):
    FINAL_FLUSH = 1 << 0


class FixtureError(RuntimeError):
    """Raised when fixture communication, framing, protocol version, or execution fails."""

    def __init__(self, message: str, *, status: Status | None = None):
        self.status = status
        super().__init__(message)


@dataclass(frozen=True)
class DecodedFrame:
    msg_type: int
    seq: int
    flags: int
    payload: bytes


@dataclass(frozen=True)
class FixtureChannel:
    role_id: int
    kind: int
    pin_a: int
    pin_b: int


@dataclass(frozen=True)
class FixtureHello:
    proto_ver: int
    sys_clk_hz: int
    capture_tick_hz: int
    capabilities: int
    board_id: str
    fw_version: str
    channels: tuple[FixtureChannel, ...]

    def to_dict(self) -> dict:
        return {
            'proto_ver': self.proto_ver,
            'sys_clk_hz': self.sys_clk_hz,
            'capture_tick_hz': self.capture_tick_hz,
            'capabilities': self.capabilities,
            'board_id': self.board_id,
            'fw_version': self.fw_version,
            'channels': [asdict(ch) for ch in self.channels],
        }


@dataclass(frozen=True)
class ResetTargetResult:
    target_id: int
    lines_state: int

    @property
    def en_low(self) -> bool:
        return bool(self.lines_state & 0x01)

    @property
    def boot_low(self) -> bool:
        return bool(self.lines_state & 0x02)


@dataclass(frozen=True)
class PwmQualMeasurement:
    target_hz: int
    target_duty_ppm: int
    measured_period_ticks: int
    measured_high_ticks: int
    edges: int
    passed: bool


@dataclass(frozen=True)
class QuadQualMeasurement:
    target_edge_hz: int
    measured_edges: int
    period_ticks: int
    phase_ticks: int
    direction: int
    passed: bool


@dataclass(frozen=True)
class SelfQualResult:
    status: Status
    overall_pass: bool
    handoff_ok: bool
    clk_window_us: int
    clk_measured_ticks: int
    clk_expected_ticks: int
    clk_pass: bool
    quad_tx_underruns: int
    pwm: tuple[PwmQualMeasurement, ...]
    quad: tuple[QuadQualMeasurement, ...]

    def to_dict(self) -> dict:
        return {
            'status': int(self.status),
            'overall_pass': self.overall_pass,
            'handoff_ok': self.handoff_ok,
            'clk_window_us': self.clk_window_us,
            'clk_measured_ticks': self.clk_measured_ticks,
            'clk_expected_ticks': self.clk_expected_ticks,
            'clk_pass': self.clk_pass,
            'quad_tx_underruns': self.quad_tx_underruns,
            'pwm': [asdict(item) for item in self.pwm],
            'quad': [asdict(item) for item in self.quad],
        }


@dataclass(frozen=True)
class ClockReading:
    uptime_us: int
    sys_clk_hz: int
    host_mid_s: float
    rtt_s: float


@dataclass(frozen=True)
class GpioConfigResult:
    pin: int
    mode: GpioMode
    level: int


@dataclass(frozen=True)
class GpioReadResult:
    levels_mask: int
    uptime_us: int


@dataclass(frozen=True)
class GpioWriteResult:
    pin: int
    level: int
    uptime_us: int


@dataclass(frozen=True)
class QuadStartResult:
    actual_edge_hz: int
    actual_glitch_ns: int
    start_uptime_us: int


@dataclass(frozen=True)
class QuadStopResult:
    edges_emitted: int
    glitches_emitted: int
    tx_underrun_count: int


@dataclass(frozen=True)
class QuadStatusResult:
    active: bool
    edges_emitted: int
    glitches_emitted: int
    tx_underrun_count: int


@dataclass(frozen=True)
class QuadGlitchResult:
    actual_width_ns: int
    emitted: int
    tx_underrun_count: int


@dataclass(frozen=True)
class CaptureStartResult:
    active_mask: int
    start_uptime_us: int
    initial_levels: int


@dataclass(frozen=True)
class ChannelSummary:
    chan: int
    initial_level: int
    final_level: int
    overflow_count: int
    edges: int
    cycles: int
    min_period_ticks: int
    max_period_ticks: int
    period_sum_ticks: int
    min_high_ticks: int
    max_high_ticks: int
    high_sum_ticks: int

    def avg_period_ticks(self) -> float | None:
        return (self.period_sum_ticks / self.cycles) if self.cycles > 0 else None

    def avg_freq_hz(self, capture_tick_hz: int) -> float | None:
        if self.cycles == 0 or self.period_sum_ticks == 0:
            return None
        return capture_tick_hz * self.cycles / self.period_sum_ticks

    def avg_duty(self) -> float | None:
        if self.cycles == 0 or self.period_sum_ticks == 0:
            return None
        # The wire sums include all complete high pulses, including one
        # that may follow the last complete rise-to-rise period.
        highs = (self.edges - self.initial_level - self.final_level) // 2
        if highs <= 0 or self.overflow_count:
            return None
        return (self.high_sum_ticks / highs) / (self.period_sum_ticks / self.cycles)


@dataclass(frozen=True)
class CaptureStopResult:
    stop_uptime_us: int
    channels: tuple[ChannelSummary, ...]


@dataclass(frozen=True)
class CaptureReadResult:
    uptime_us: int
    channels: tuple[ChannelSummary, ...]


@dataclass(frozen=True)
class BulkEdgeChunk:
    chan: int
    flags: int
    dropped: int
    base_tick: int
    raw_words: tuple[int, ...]


@dataclass(frozen=True)
class CapturedEdge:
    chan: int
    level: int
    tick64: int


def crc16_ccitt(data: bytes) -> int:
    """CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection/xorout)."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


def cobs_encode(raw: bytes) -> bytes:
    """COBS-encode `raw` (without trailing 0x00 delimiter)."""
    out = bytearray([0])
    code_idx = 0
    code = 1
    for byte in raw:
        if byte == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(byte)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                code_idx = len(out)
                out.append(0)
                code = 1
    out[code_idx] = code
    return bytes(out)


def cobs_decode(encoded: bytes) -> bytes:
    """COBS-decode `encoded` (without trailing 0x00 delimiter)."""
    if not encoded:
        raise ValueError('empty COBS frame')
    out = bytearray()
    idx = 0
    length = len(encoded)
    while idx < length:
        code = encoded[idx]
        idx += 1
        if code == 0:
            raise ValueError('unexpected 0x00 inside COBS frame')
        copy_len = code - 1
        if idx + copy_len > length:
            raise ValueError('truncated COBS block')
        chunk = encoded[idx:idx + copy_len]
        if 0 in chunk:
            raise ValueError('embedded 0x00 inside COBS data')
        out.extend(chunk)
        idx += copy_len
        if code < 0xFF and idx < length:
            out.append(0)
    return bytes(out)


def encode_frame(msg_type: int, seq: int, payload: bytes = b'', *, flags: int = 0) -> bytes:
    """Encode a complete COBS + CRC-16 wire packet (including trailing 0x00 delimiter)."""
    if len(payload) > MAX_PAYLOAD:
        raise ValueError(f'payload length {len(payload)} exceeds {MAX_PAYLOAD}')
    body = struct.pack('<BHB', msg_type, seq & 0xFFFF, flags & 0xFF) + payload
    crc = crc16_ccitt(body)
    return cobs_encode(body + struct.pack('<H', crc)) + b'\x00'


def decode_frame(encoded: bytes) -> DecodedFrame:
    """Decode one COBS-encoded frame (without trailing 0x00) and verify its CRC-16."""
    raw = cobs_decode(encoded)
    if len(raw) < FRAME_HEADER_LEN + FRAME_CRC_LEN or len(raw) > MAX_FRAME_BYTES:
        raise ValueError(f'decoded frame length {len(raw)} out of range')
    body = raw[:-FRAME_CRC_LEN]
    (got_crc,) = struct.unpack_from('<H', raw, len(body))
    calc_crc = crc16_ccitt(body)
    if got_crc != calc_crc:
        raise ValueError(f'CRC-16 mismatch: got 0x{got_crc:04X}, expected 0x{calc_crc:04X}')
    msg_type, seq, flags = struct.unpack_from('<BHB', body, 0)
    if flags != 0:
        raise ValueError('fixture frame has reserved flags set')
    return DecodedFrame(msg_type=msg_type, seq=seq, flags=flags, payload=body[FRAME_HEADER_LEN:])


def _status_name(code: int) -> Status | int:
    try:
        return Status(code)
    except ValueError:
        return code


def _raise_if_error(op: str, payload: bytes, expected_len: int) -> None:
    if len(payload) == 1 and payload[0] != Status.OK:
        st = _status_name(payload[0])
        raise FixtureError(f'{op} failed with status {st!r}', status=st if isinstance(st, Status) else None)
    if len(payload) != expected_len:
        raise FixtureError(f'{op} response unexpected length {len(payload)} (expected {expected_len})')
    if payload[0] != Status.OK:
        st = _status_name(payload[0])
        raise FixtureError(f'{op} failed with status {st!r}', status=st if isinstance(st, Status) else None)


def decode_hello_payload(payload: bytes) -> FixtureHello:
    min_len = 25
    if len(payload) < min_len:
        raise FixtureError('HELLO response truncated')
    status_code, proto_ver, sys_clk_hz, capture_tick_hz, capabilities, board_raw, fw_len = struct.unpack_from(
        '<BHIII8sB', payload, 0
    )
    if status_code != Status.OK:
        st = _status_name(status_code)
        raise FixtureError(f'HELLO failed with status {st!r}', status=st if isinstance(st, Status) else None)
    off = 24
    if not 1 <= fw_len <= 64 or off + fw_len + 1 > len(payload):
        raise FixtureError('HELLO response invalid firmware version length')
    fw_version = payload[off:off + fw_len].decode('utf-8', errors='strict')
    off += fw_len
    channel_count = payload[off]
    off += 1
    if channel_count > 32 or off + channel_count * 4 != len(payload):
        raise FixtureError('HELLO response channel list length mismatch')
    channels = tuple(
        FixtureChannel(*struct.unpack_from('<4B', payload, off + i * 4))
        for i in range(channel_count)
    )
    return FixtureHello(
        proto_ver=proto_ver,
        sys_clk_hz=sys_clk_hz,
        capture_tick_hz=capture_tick_hz,
        capabilities=capabilities,
        board_id=board_raw.hex(),
        fw_version=fw_version,
        channels=channels,
    )


def decode_reset_target_payload(payload: bytes) -> ResetTargetResult:
    _raise_if_error('RESET_TARGET', payload, 3)
    _, target_id, lines_state = struct.unpack('<3B', payload)
    return ResetTargetResult(target_id=target_id, lines_state=lines_state)


def decode_self_qual_payload(payload: bytes) -> SelfQualResult:
    if len(payload) == 1 and payload[0] != Status.OK:
        st = _status_name(payload[0])
        raise FixtureError(f'SELF_QUAL failed with status {st!r}', status=st if isinstance(st, Status) else None)
    if len(payload) < 22:
        raise FixtureError(f'SELF_QUAL response truncated ({len(payload)} bytes)')
    (status_code, overall_pass, handoff_ok, clk_window_us, clk_measured_ticks,
     clk_expected_ticks, clk_pass, quad_tx_underruns, pwm_count) = struct.unpack_from('<3B3IBIB', payload, 0)
    off = 21
    if pwm_count != 4 or off + pwm_count * 21 + 1 > len(payload):
        raise FixtureError('SELF_QUAL PWM list length mismatch')
    pwm = []
    for _ in range(pwm_count):
        thz, tduty, mper, mhigh, edges, p = struct.unpack_from('<5IB', payload, off)
        off += 21
        if p not in (0, 1):
            raise FixtureError('SELF_QUAL invalid PWM pass flag')
        pwm.append(PwmQualMeasurement(thz, tduty, mper, mhigh, edges, bool(p)))
    quad_count = payload[off]
    off += 1
    if quad_count != 2 or off + quad_count * 18 != len(payload):
        raise FixtureError('SELF_QUAL quadrature list length mismatch')
    quad = []
    for _ in range(quad_count):
        thz, edges, per, ph, direction, p = struct.unpack_from('<4IbB', payload, off)
        off += 18
        if p not in (0, 1) or direction not in (-1, 0, 1):
            raise FixtureError('SELF_QUAL invalid quad pass flag or direction')
        quad.append(QuadQualMeasurement(thz, edges, per, ph, direction, bool(p)))
    try:
        status = Status(status_code)
    except ValueError as exc:
        raise FixtureError(f'SELF_QUAL unknown status {status_code}') from exc
    if status not in (Status.OK, Status.ERR_QUAL_FAILED):
        raise FixtureError(f'SELF_QUAL failed with status {status!r}', status=status)
    if any(flag not in (0, 1) for flag in (overall_pass, handoff_ok, clk_pass)):
        raise FixtureError('SELF_QUAL invalid qualification flags')
    passed = bool(handoff_ok and clk_pass and quad_tx_underruns == 0 and
                  all(point.passed for point in (*pwm, *quad)))
    if passed != bool(overall_pass) or passed != (status == Status.OK):
        raise FixtureError('SELF_QUAL inconsistent qualification result')
    return SelfQualResult(
        status=status,
        overall_pass=bool(overall_pass),
        handoff_ok=bool(handoff_ok),
        clk_window_us=clk_window_us,
        clk_measured_ticks=clk_measured_ticks,
        clk_expected_ticks=clk_expected_ticks,
        clk_pass=bool(clk_pass),
        quad_tx_underruns=quad_tx_underruns,
        pwm=tuple(pwm),
        quad=tuple(quad),
    )


def decode_get_clock_payload(payload: bytes, *, host_mid_s: float = 0.0, rtt_s: float = 0.0) -> ClockReading:
    _raise_if_error('GET_CLOCK', payload, 13)
    _, uptime_us, sys_clk_hz = struct.unpack('<BQI', payload)
    return ClockReading(uptime_us=uptime_us, sys_clk_hz=sys_clk_hz, host_mid_s=host_mid_s, rtt_s=rtt_s)


def decode_gpio_config_payload(payload: bytes) -> GpioConfigResult:
    _raise_if_error('GPIO_CONFIG', payload, 4)
    _, pin, mode_val, level = struct.unpack('<4B', payload)
    return GpioConfigResult(pin=pin, mode=GpioMode(mode_val), level=level)


def decode_gpio_read_payload(payload: bytes) -> GpioReadResult:
    _raise_if_error('GPIO_READ', payload, 13)
    _, levels_mask, uptime_us = struct.unpack('<BIQ', payload)
    return GpioReadResult(levels_mask=levels_mask, uptime_us=uptime_us)


def decode_gpio_write_payload(payload: bytes) -> GpioWriteResult:
    _raise_if_error('GPIO_WRITE', payload, 11)
    _, pin, level, uptime_us = struct.unpack('<3BQ', payload)
    return GpioWriteResult(pin=pin, level=level, uptime_us=uptime_us)


def decode_quad_start_payload(payload: bytes) -> QuadStartResult:
    _raise_if_error('QUAD_START', payload, 17)
    _, actual_hz, actual_glitch_ns, start_us = struct.unpack('<BIIQ', payload)
    return QuadStartResult(actual_edge_hz=actual_hz, actual_glitch_ns=actual_glitch_ns, start_uptime_us=start_us)


def decode_quad_stop_payload(payload: bytes) -> QuadStopResult:
    _raise_if_error('QUAD_STOP', payload, 17)
    _, edges, glitches, underruns = struct.unpack('<BQII', payload)
    return QuadStopResult(edges_emitted=edges, glitches_emitted=glitches, tx_underrun_count=underruns)


def decode_quad_status_payload(payload: bytes) -> QuadStatusResult:
    _raise_if_error('QUAD_STATUS', payload, 18)
    _, active, edges, glitches, underruns = struct.unpack('<2BQII', payload)
    return QuadStatusResult(
        active=bool(active), edges_emitted=edges, glitches_emitted=glitches, tx_underrun_count=underruns
    )


def decode_quad_glitch_payload(payload: bytes) -> QuadGlitchResult:
    _raise_if_error('QUAD_GLITCH', payload, 11)
    _, width_ns, emitted, underruns = struct.unpack('<BIHI', payload)
    return QuadGlitchResult(actual_width_ns=width_ns, emitted=emitted, tx_underrun_count=underruns)


def decode_capture_start_payload(payload: bytes) -> CaptureStartResult:
    _raise_if_error('CAPTURE_START', payload, 11)
    _, active_mask, start_us, init_levels = struct.unpack('<2BQB', payload)
    return CaptureStartResult(active_mask=active_mask, start_uptime_us=start_us, initial_levels=init_levels)


_CHANNEL_SUMMARY_STRUCT = struct.Struct('<3B5IQ2IQ')


def _decode_channel_summaries(payload: bytes, count: int, off: int) -> tuple[ChannelSummary, ...]:
    if count > MAX_ACTIVE_CAPTURE_CHANNELS or off + count * _CHANNEL_SUMMARY_STRUCT.size != len(payload):
        raise FixtureError('channel summary list length mismatch')
    out = []
    for _ in range(count):
        out.append(ChannelSummary(*_CHANNEL_SUMMARY_STRUCT.unpack_from(payload, off)))
        off += _CHANNEL_SUMMARY_STRUCT.size
    return tuple(out)


def decode_capture_stop_payload(payload: bytes) -> CaptureStopResult:
    if len(payload) == 1 and payload[0] != Status.OK:
        st = _status_name(payload[0])
        raise FixtureError(f'CAPTURE_STOP failed with status {st!r}', status=st if isinstance(st, Status) else None)
    if len(payload) < 10:
        raise FixtureError(f'CAPTURE_STOP response truncated ({len(payload)} bytes)')
    status_code, stop_us, count = struct.unpack_from('<BQB', payload, 0)
    if status_code != Status.OK:
        st = _status_name(status_code)
        raise FixtureError(f'CAPTURE_STOP failed with status {st!r}', status=st if isinstance(st, Status) else None)
    return CaptureStopResult(stop_uptime_us=stop_us, channels=_decode_channel_summaries(payload, count, 10))


def decode_capture_read_payload(payload: bytes) -> CaptureReadResult:
    if len(payload) == 1 and payload[0] != Status.OK:
        st = _status_name(payload[0])
        raise FixtureError(f'CAPTURE_READ failed with status {st!r}', status=st if isinstance(st, Status) else None)
    if len(payload) < 10:
        raise FixtureError(f'CAPTURE_READ response truncated ({len(payload)} bytes)')
    status_code, uptime_us, count = struct.unpack_from('<BQB', payload, 0)
    if status_code != Status.OK:
        st = _status_name(status_code)
        raise FixtureError(f'CAPTURE_READ failed with status {st!r}', status=st if isinstance(st, Status) else None)
    return CaptureReadResult(uptime_us=uptime_us, channels=_decode_channel_summaries(payload, count, 10))


def decode_bulk_edge_stream_payload(payload: bytes) -> BulkEdgeChunk:
    if len(payload) < 16:
        raise FixtureError(f'BULK_EDGE_STREAM truncated ({len(payload)} bytes)')
    chan, flags, dropped, count, base_tick = struct.unpack_from('<2BIHQ', payload, 0)
    if chan >= MAX_CAPTURE_CHANNELS or flags & ~int(BulkEdgeFlag.FINAL_FLUSH) or base_tick & 0x7FFFFFFF:
        raise FixtureError('BULK_EDGE_STREAM invalid channel, flags or tick epoch')
    if count > MAX_BULK_EDGE_WORDS or 16 + count * 4 != len(payload):
        raise FixtureError('BULK_EDGE_STREAM word count length mismatch')
    words = struct.unpack_from(f'<{count}I', payload, 16) if count else ()
    return BulkEdgeChunk(chan=chan, flags=flags, dropped=dropped, base_tick=base_tick, raw_words=words)


def verify_host_clock(
    start: ClockReading,
    end: ClockReading,
    *,
    min_window_s: float = 60.0,
    max_rel_err: float = 0.005,
) -> dict[str, float]:
    """Compare the fixture timer against host monotonic time and check the reported system clock."""
    if start.sys_clk_hz != 150_000_000 or end.sys_clk_hz != start.sys_clk_hz:
        raise FixtureError('unexpected or inconsistent fixture system clock')
    if (not all(math.isfinite(value) for value in
                (start.host_mid_s, end.host_mid_s, start.rtt_s, end.rtt_s, min_window_s, max_rel_err))
            or min(start.rtt_s, end.rtt_s) < 0.0 or min_window_s < 5.0 or not 0.0 < max_rel_err <= 0.02):
        raise ValueError('invalid clock verification inputs')
    dt_host = end.host_mid_s - start.host_mid_s
    if dt_host < min_window_s or dt_host <= 0.0:
        raise FixtureError(f'clock verification window {dt_host:.3f}s shorter than minimum {min_window_s:.3f}s')
    if end.uptime_us <= start.uptime_us:
        raise FixtureError('fixture clock did not advance across verification window')
    dt_pico_s = (end.uptime_us - start.uptime_us) / 1_000_000.0
    rel_err = abs(dt_pico_s - dt_host) / dt_host
    jitter = (start.rtt_s + end.rtt_s + 0.020) / dt_host
    if jitter > (max_rel_err if dt_host >= 60.0 else 0.02):
        raise FixtureError('fixture clock check inconclusive because of USB round-trip latency')
    bound = max_rel_err if dt_host >= 60.0 else max(max_rel_err, jitter)
    if rel_err > bound:
        raise FixtureError(
            f'host-vs-fixture clock error {rel_err * 100:.3f}% exceeds bound {bound * 100:.3f}% '
            f'(host={dt_host:.6f}s, fixture={dt_pico_s:.6f}s)'
        )
    return {'dt_host_s': dt_host, 'dt_pico_s': dt_pico_s, 'rel_err': rel_err, 'bound': bound}


def check_reversal_rule(
    pwm_edges: Sequence[CapturedEdge],
    dir_edges: Sequence[CapturedEdge],
    *,
    capture_tick_hz: int,
    min_zero_period_s: float,
    initial_pwm_level: int,
    capture_start_tick: int,
    expected_pwm_hz: float | None = None,
) -> dict[str, float | int]:
    """Verify DIR never flips while PWM is high and follows at least `min_zero_period_s` of low PWM."""
    if capture_tick_hz <= 0 or not math.isfinite(min_zero_period_s) or min_zero_period_s <= 0:
        raise ValueError('a positive capture rate and quiet period are required')
    _check_trace(pwm_edges, capture_start_tick, initial_level=initial_pwm_level)
    _check_trace(dir_edges, capture_start_tick)
    if {e.tick64 for e in pwm_edges}.intersection(e.tick64 for e in dir_edges):
        raise FixtureError('reversal rule has simultaneous PWM and DIR edges')
    events = [(e.tick64, 0, e.level) for e in pwm_edges] + [(e.tick64, 1, e.level) for e in dir_edges]
    events.sort(key=lambda item: (item[0], item[1]))

    pwm_level = 1 if initial_pwm_level else 0
    last_pwm_fall_tick: int | None = None if pwm_level else capture_start_tick
    min_quiet_s: float | None = None
    dir_transitions = 0

    for tick, kind, level in events:
        if kind == 0:
            if pwm_level == 1 and level == 0:
                last_pwm_fall_tick = tick
            pwm_level = 1 if level else 0
        else:
            dir_transitions += 1
            if pwm_level != 0:
                raise FixtureError(f'reversal rule violation: DIR flipped while PWM high at tick {tick}')
            if last_pwm_fall_tick is None:
                raise FixtureError('reversal rule check lacks PWM quiet-period history')
            quiet_s = (tick - last_pwm_fall_tick) / capture_tick_hz
            if min_quiet_s is None or quiet_s < min_quiet_s:
                min_quiet_s = quiet_s
            if quiet_s < min_zero_period_s:
                raise FixtureError(
                    f'reversal rule violation: quiet gap {quiet_s * 1e6:.2f} us < '
                    f'{min_zero_period_s * 1e6:.2f} us before DIR flip at tick {tick}'
                )
    if min_quiet_s is None:
        raise FixtureError('reversal rule check observed zero DIR transitions')
    if expected_pwm_hz is not None:
        # Each commanded direction must produce a steady train, including
        # the intervals before the first flip and after the last one.
        segment = []
        for tick, kind, level in events:
            if kind == 1:
                _check_pwm_cadence(segment, capture_tick_hz, expected_pwm_hz)
                segment.clear()
            elif level == 1:
                segment.append(tick)
        _check_pwm_cadence(segment, capture_tick_hz, expected_pwm_hz)
    return {
        'dir_transitions': dir_transitions,
        'min_quiet_before_dir_s': min_quiet_s,
    }


def _check_trace(
    edges: Sequence[CapturedEdge], start: int, end: int | None = None, *, initial_level: int | None = None
) -> None:
    previous_tick = start - 1
    level = initial_level
    for edge in edges:
        if (edge.tick64 <= previous_tick or (end is not None and edge.tick64 > end)
                or edge.level not in (0, 1) or edge.level == level or edge.chan != edges[0].chan):
            raise FixtureError('inconsistent edge trace or observation bounds')
        previous_tick = edge.tick64
        level = edge.level


def _check_pwm_cadence(rises: Sequence[int], tick_hz: int, pwm_hz: float) -> float:
    """Require three complete periods at the commanded frequency, within 1%."""
    if not math.isfinite(pwm_hz) or pwm_hz <= 0.0:
        raise ValueError('expected PWM frequency must be positive')
    period = tick_hz / pwm_hz
    if len(rises) < 4 or any(abs(b - a - period) > period * 0.01 for a, b in zip(rises, rises[1:])):
        raise FixtureError(f'expected a sustained {pwm_hz:g} Hz PWM train')
    return period


def measure_watchdog_active_window(
    pwm_edges: Sequence[CapturedEdge],
    *,
    capture_tick_hz: int,
    capture_start_tick: int,
    stimulus_tick: int,
    shutdown_tick: int,
    observation_end_tick: int,
    expected_pwm_hz: float | None = None,
) -> tuple[float, int]:
    """Return the active time and edges after an independently established shutdown boundary."""
    if capture_tick_hz <= 0 or not capture_start_tick <= stimulus_tick < shutdown_tick < observation_end_tick:
        raise ValueError('invalid watchdog observation bounds')
    if (observation_end_tick - shutdown_tick) * 5 < capture_tick_hz:
        raise FixtureError('watchdog check lacks 200 ms of post-shutdown evidence')
    _check_trace(pwm_edges, capture_start_tick, observation_end_tick, initial_level=0)
    active = [edge for edge in pwm_edges if stimulus_tick <= edge.tick64 <= shutdown_tick]
    if not active or active[0].level != 1 or active[-1].level != 0:
        raise FixtureError('watchdog check lacks a complete active PWM interval')
    if any(edge.tick64 < stimulus_tick for edge in pwm_edges):
        raise FixtureError('PWM was active before the watchdog stimulus')
    if expected_pwm_hz is not None:
        _check_pwm_cadence([edge.tick64 for edge in active if edge.level], capture_tick_hz, expected_pwm_hz)
    stray = sum(edge.tick64 > shutdown_tick for edge in pwm_edges)
    return ((active[-1].tick64 - active[0].tick64) / capture_tick_hz, stray)


def check_disarm_to_safe(
    pwm_edges: Sequence[CapturedEdge],
    *,
    disarm_reply_ticks: tuple[int, int],
    capture_start_tick: int,
    observation_end_tick: int,
    capture_tick_hz: int,
    initial_level: int,
    max_latency_s: float = 0.010,
    expected_pwm_hz: float | None = None,
) -> float:
    """Verify the latest possible PWM latency against reply bounds in fixture capture ticks."""
    earliest, latest = disarm_reply_ticks
    if (capture_tick_hz <= 0 or not math.isfinite(max_latency_s) or max_latency_s <= 0.0
            or not capture_start_tick <= earliest <= latest <= observation_end_tick
            or initial_level not in (0, 1)):
        raise ValueError('invalid DISARM observation bounds')
    _check_trace(pwm_edges, capture_start_tick, observation_end_tick, initial_level=initial_level)
    if not pwm_edges or pwm_edges[-1].level != 0:
        raise FixtureError('DISARM-to-safe check lacks a falling edge or ended high')
    last_fall = pwm_edges[-1].tick64
    if expected_pwm_hz is not None:
        rises = [edge.tick64 for edge in pwm_edges if edge.level and edge.tick64 <= earliest]
        period = _check_pwm_cadence(rises, capture_tick_hz, expected_pwm_hz)
        if earliest - rises[-1] > period * 1.01:
            raise FixtureError('PWM was already inactive before the DISARM command')
    if (observation_end_tick - max(last_fall, latest)) * 5 < capture_tick_hz:
        raise FixtureError('DISARM-to-safe check lacks 200 ms of quiet evidence')
    latency_s = max(0, last_fall - earliest) / capture_tick_hz
    if latency_s > max_latency_s:
        raise FixtureError(
            f'DISARM-to-safe latency {latency_s * 1000:.3f} ms exceeds {max_latency_s * 1000:.3f} ms bound'
        )
    return latency_s


def verify_bracketed_clock(start: tuple[int, int, int], end: tuple[int, int, int], *,
                           min_window_s: float, max_rel_err: float) -> dict[str, float]:
    """Compare target elapsed time with two fixture uptime brackets (all timestamps in µs)."""
    first_lo, first_target, first_hi = start
    last_lo, last_target, last_hi = end
    lower, upper = last_lo - first_hi, last_hi - first_lo
    target = last_target - first_target
    if first_lo > first_hi or last_lo > last_hi or target <= 0 or lower < min_window_s * 1e6:
        raise FixtureError('clock observations lack a forward, sufficiently long comparison window')
    error = max(abs(target / lower - 1), abs(target / upper - 1))
    if error > max_rel_err:
        raise FixtureError(f'bracketed clock error {error:.3%} exceeds {max_rel_err:.3%}')
    return dict(dt_target_s=target / 1e6, dt_fixture_min_s=lower / 1e6, dt_fixture_max_s=upper / 1e6,
                worst_rel_err=error, bound=max_rel_err)


def summarize_edges(
    edges: Sequence[CapturedEdge],
    *,
    initial_level: int,
    capture_tick_hz: int,
) -> dict[str, float | int | None]:
    """Host-side edge summary reducer mirroring firmware `CaptureReducer`."""
    if capture_tick_hz <= 0:
        raise ValueError('capture_tick_hz must be positive')
    last_rise: int | None = None
    high_open = False
    previous_high: int | None = None
    matched_high_sum = 0
    _check_trace(edges, 0, initial_level=initial_level)
    periods: list[int] = []
    highs: list[int] = []
    final_lvl = 1 if initial_level else 0
    for edge in edges:
        lvl = 1 if edge.level else 0
        final_lvl = lvl
        if lvl == 1:
            if last_rise is not None:
                periods.append(edge.tick64 - last_rise)
                if previous_high is not None:
                    matched_high_sum += previous_high
            previous_high = None
            last_rise = edge.tick64
            high_open = True
        elif high_open and last_rise is not None:
            previous_high = edge.tick64 - last_rise
            highs.append(previous_high)
            high_open = False

    period_sum = sum(periods)
    return {
        'edges': len(edges),
        'cycles': len(periods),
        'final_level': final_lvl,
        'avg_freq_hz': (capture_tick_hz * len(periods) / period_sum) if period_sum > 0 else None,
        'avg_duty': (matched_high_sum / period_sum) if period_sum > 0 else None,
        'min_period_s': (min(periods) / capture_tick_hz) if periods else None,
        'max_period_s': (max(periods) / capture_tick_hz) if periods else None,
        'min_high_s': (min(highs) / capture_tick_hz) if highs else None,
        'max_high_s': (max(highs) / capture_tick_hz) if highs else None,
    }


def find_fixture_port(usb_serial: str) -> str | None:
    """Resolve the RP2350 fixture CDC serial port by USB serial string."""
    return find_port(usb_serial)


class _BulkChannelReassembler:
    def __init__(self) -> None:
        self.last_tick: int | None = None
        self.last_level: int | None = None
        self.edge_count = 0
        self.dropped: int = 0
        self.final_flushed: bool = False
        self.edges: list[CapturedEdge] = []

    def push_chunk(self, chunk: BulkEdgeChunk) -> None:
        if self.final_flushed or chunk.dropped < self.dropped:
            raise FixtureError('BULK_EDGE_STREAM continued after final or reported a decreasing drop count')
        epoch = chunk.base_tick
        prev_low = None
        prev_tick = self.last_tick
        edges = []
        for word in chunk.raw_words:
            low = word & 0x7FFFFFFF
            if prev_low is not None and low < prev_low:
                epoch += 1 << 31
            tick = epoch | low
            if prev_tick is not None and tick <= prev_tick:
                raise FixtureError('BULK_EDGE_STREAM nonmonotonic tick')
            edges.append(CapturedEdge(chan=chunk.chan, level=word >> 31, tick64=tick))
            prev_tick = tick
            prev_low = low
        self.last_tick = prev_tick
        if edges:
            self.last_level = edges[-1].level
            self.edge_count += len(edges)
        self.edges.extend(edges)
        self.dropped = chunk.dropped
        self.final_flushed = bool(chunk.flags & BulkEdgeFlag.FINAL_FLUSH)


class FixtureClient:
    """Synchronous control client for the RP2350 fixture with bulk-stream demuxing."""

    def __init__(
        self,
        port: str | None = None,
        *,
        timeout_s: float = 5.0,
        on_bulk: Callable[[DecodedFrame], None] | None = None,
        stream=None,
        baudrate: int = 115200,
    ):
        if port is None and stream is None:
            raise ValueError('supply port or stream')
        self.port = port
        self.timeout_s = timeout_s
        self.on_bulk = on_bulk
        self._stream = stream
        self._owns_stream = stream is None
        self._baudrate = baudrate
        self._seq = 0
        self._rx_buf = bytearray()
        self._bulk: dict[int, _BulkChannelReassembler] = {}
        self._capture_active = False
        self._quad_active = False
        self._capture_mask = 0
        self._streaming_mask = 0
        self._reset_edge_counts: dict[int, int] = {}
        self._reset_overflow = False
        self._bulk_error: Exception | None = None
        self._discard_until_delimiter = False
        self._reset_target_id: int | None = None
        self._reset_board_kind = 'esp32s3'
        self._reset_may_be_asserted = False
        self._opened = False

    def open(self) -> FixtureClient:
        if self._opened:
            return self
        if self._stream is None:
            import serial  # type: ignore

            ser = serial.Serial()
            ser.port = self.port
            ser.baudrate = self._baudrate
            ser.timeout = 0.05
            ser.write_timeout = self.timeout_s
            ser.dtr = True
            ser.rts = False
            ser.open()
            try:
                ser.reset_input_buffer()
            except BaseException:
                ser.close()
                raise
            self._stream = ser
        self._rx_buf.clear()
        self._bulk.clear()
        self._capture_mask = 0
        self._streaming_mask = 0
        self._bulk_error = None
        self._discard_until_delimiter = False
        self._capture_active = False
        self._quad_active = False
        try:
            if self._stream.write(b'\x00') != 1:
                raise OSError('could not send fixture frame delimiter')
            if hasattr(self._stream, 'flush'):
                self._stream.flush()
        except BaseException:
            if self._owns_stream:
                stream, self._stream = self._stream, None
                stream.close()
            raise
        self._opened = True
        return self

    def close(self) -> None:
        if self._stream is None:
            return
        failures = []
        if self._reset_target_id is not None and self._reset_may_be_asserted:
            try:
                result = self.reset_target(self._reset_target_id, ResetAction.RELEASE)
                if result.lines_state:
                    raise FixtureError('fixture reset lines still asserted after release')
            except Exception as exc:
                failures.append(exc)
        failures.extend(self._stop_signals())
        if self._owns_stream:
            stream, self._stream = self._stream, None
            try:
                stream.dtr = False
            except (AttributeError, OSError) as exc:
                failures.append(exc)
            try:
                stream.close()
            except OSError as exc:
                failures.append(exc)
        if not failures or self._owns_stream:
            self._opened = False
        if failures:
            raise FixtureError('fixture cleanup failed: ' + '; '.join(map(str, failures))) from failures[0]

    def _stop_signals(self) -> list[Exception]:
        failures = []
        if self._quad_active:
            try:
                self.quad_stop()
            except Exception as exc:
                failures.append(exc)
        if self._capture_active:
            try:
                self.capture_stop()
            except Exception as exc:
                failures.append(exc)
        return failures

    def stop_signals(self) -> None:
        """Stop both signal engines. On an uncertain stop, close to drop DTR."""
        failures = self._stop_signals()
        if failures:
            try:
                self.close()
            except Exception as exc:
                failures.append(exc)
            raise FixtureError('fixture signal cleanup failed: ' + '; '.join(map(str, failures))) from failures[0]

    def __enter__(self) -> FixtureClient:
        return self.open()

    def __exit__(self, _type, error, _traceback) -> None:
        try:
            self.close()
        except FixtureError as cleanup:
            if error is None:
                raise
            error.add_note(str(cleanup))

    def _next_seq(self) -> int:
        self._seq = (self._seq + 1) & 0xFFFF
        return self._seq

    def _read_some(self) -> bytes:
        assert self._stream is not None
        waiting = getattr(self._stream, 'in_waiting', 0)
        if callable(waiting):
            waiting = waiting()
        chunk = self._stream.read(max(1, min(int(waiting), 4096)))
        return chunk if chunk else b''

    def _record_bulk_error(self, exc: Exception) -> None:
        if self._bulk_error is None:
            self._bulk_error = exc

    def _handle_bulk_frame(self, frame: DecodedFrame) -> None:
        try:
            if frame.msg_type == MsgType.BULK_EDGE_STREAM:
                chunk = decode_bulk_edge_stream_payload(frame.payload)
                if self._capture_active and not (self._streaming_mask & (1 << chunk.chan)):
                    raise FixtureError('BULK_EDGE_STREAM for an unrequested channel')
                self._bulk.setdefault(chunk.chan, _BulkChannelReassembler()).push_chunk(chunk)
            if self.on_bulk is not None:
                self.on_bulk(frame)
        except Exception as exc:
            self._record_bulk_error(exc)

    def _buffered_frame(self) -> DecodedFrame | None:
        while True:
            delimiter = self._rx_buf.find(0x00)
            if delimiter < 0:
                if len(self._rx_buf) > MAX_ENCODED_BYTES:
                    self._rx_buf.clear()
                    self._discard_until_delimiter = True
                    if self._streaming_mask:
                        self._record_bulk_error(FixtureError('oversized fixture frame during bulk capture'))
                return None
            if self._discard_until_delimiter:
                self._discard_until_delimiter = False
                del self._rx_buf[:delimiter + 1]
                continue
            encoded = bytes(self._rx_buf[:delimiter])
            del self._rx_buf[:delimiter + 1]
            if encoded:
                try:
                    if len(encoded) > MAX_ENCODED_BYTES:
                        raise ValueError('oversized fixture frame')
                    return decode_frame(encoded)
                except ValueError as exc:
                    if self._streaming_mask:
                        self._record_bulk_error(exc)

    def _next_frame(self, deadline: float) -> DecodedFrame:
        while time.monotonic() < deadline:
            frame = self._buffered_frame()
            if frame is not None:
                return frame
            chunk = self._read_some()
            if chunk:
                self._rx_buf.extend(chunk)
            else:
                time.sleep(0.002)
        raise TimeoutError('timed out waiting for fixture response frame')

    def _request(self, msg_type: MsgType, payload: bytes = b'', *, timeout_s: float | None = None) -> bytes:
        if self._stream is None:
            raise RuntimeError('FixtureClient is not open')
        seq = self._next_seq()
        wire = encode_frame(int(msg_type), seq, payload)
        if self._stream.write(wire) != len(wire):
            raise OSError('partial fixture command write')
        if hasattr(self._stream, 'flush'):
            self._stream.flush()

        expected_rsp = int(msg_type) | 0x40
        deadline = time.monotonic() + (self.timeout_s if timeout_s is None else timeout_s)
        while True:
            frame = self._next_frame(deadline)
            if 0x80 <= frame.msg_type <= 0xBF:
                self._handle_bulk_frame(frame)
                continue
            if frame.msg_type == expected_rsp and frame.seq == seq:
                return frame.payload

    def poll_bulk(self, *, duration_s: float = 0.0) -> None:
        """Read and demux any queued unsolicited bulk frames for `duration_s` seconds."""
        if self._stream is None:
            raise RuntimeError('FixtureClient is not open')
        deadline = time.monotonic() + max(0.0, duration_s)
        while True:
            chunk = self._read_some()
            if chunk:
                self._rx_buf.extend(chunk)
            while (frame := self._buffered_frame()) is not None:
                if 0x80 <= frame.msg_type <= 0xBF:
                    self._handle_bulk_frame(frame)
            if time.monotonic() >= deadline:
                break
            time.sleep(0.002)
        if self._bulk_error is not None:
            raise FixtureError('fixture bulk stream failed') from self._bulk_error

    def drain_edges(self, chan: int) -> list[CapturedEdge]:
        state = self._bulk.get(chan)
        if not state:
            return []
        out = list(state.edges)
        state.edges.clear()
        return out

    def drain_all_edges(self) -> dict[int, list[CapturedEdge]]:
        return {ch: self.drain_edges(ch) for ch in sorted(self._bulk)}

    def bulk_dropped(self, chan: int) -> int:
        state = self._bulk.get(chan)
        return state.dropped if state else 0

    def hello(self, *, expected_board_id: str | None = None) -> FixtureHello:
        payload = self._request(MsgType.HELLO_REQ)
        if len(payload) >= 3 and payload[0] == Status.OK:
            (version,) = struct.unpack_from('<H', payload, 1)
            if version != PROTO_VERSION:
                raise FixtureError(f'unsupported fixture protocol version {version}; expected {PROTO_VERSION}')
        info = decode_hello_payload(payload)
        if info.capture_tick_hz <= 0 or info.capture_tick_hz != info.sys_clk_hz // CAPTURE_CYCLES_PER_TICK:
            raise FixtureError('fixture HELLO reports inconsistent capture and system clocks')
        if expected_board_id is not None and info.board_id != expected_board_id.lower():
            raise FixtureError(
                f'fixture board_id {info.board_id} does not match expected {expected_board_id.lower()}'
            )
        return info

    def reset_target(
        self,
        target_id: int,
        action: ResetAction,
        *,
        pulse_ms: int = 50,
        boot_hold_ms: int = 100,
    ) -> ResetTargetResult:
        if self._owns_stream:
            from .lock import require_fixture_reset_locks

            if target_id != self._reset_target_id:
                raise FixtureError('physical reset requires the matching inventory binding')
            require_fixture_reset_locks(self._reset_board_kind)
        req = struct.pack('<BBHH', target_id, int(action), pulse_ms, boot_hold_ms)
        timeout = max(self.timeout_s, (pulse_ms + boot_hold_ms) / 1000.0 + 2.0)
        if action != ResetAction.RELEASE:
            self._reset_may_be_asserted = True
        result = decode_reset_target_payload(self._request(MsgType.RESET_TARGET_REQ, req, timeout_s=timeout))
        if result.target_id != target_id or result.lines_state & ~0x03:
            raise FixtureError('fixture reset response reported an invalid target or line state')
        self._reset_may_be_asserted = bool(result.lines_state)
        return result

    def self_qual(self) -> SelfQualResult:
        payload = self._request(MsgType.SELF_QUAL_REQ)
        return decode_self_qual_payload(payload)

    def reboot_to_bootsel(self) -> None:
        req = struct.pack('<I', REBOOT_TO_BOOTSEL_MAGIC)
        payload = self._request(MsgType.REBOOT_TO_BOOTSEL_REQ, req)
        if len(payload) != 1 or payload[0] != Status.OK:
            code = payload[0] if payload else -1
            raise FixtureError(f'REBOOT_TO_BOOTSEL failed with status {code}')
        self._capture_active = False
        self._quad_active = False
        self._reset_may_be_asserted = False

    def get_clock(self) -> ClockReading:
        t0 = time.monotonic()
        payload = self._request(MsgType.GET_CLOCK_REQ)
        t1 = time.monotonic()
        return decode_get_clock_payload(payload, host_mid_s=(t0 + t1) / 2.0, rtt_s=t1 - t0)

    def gpio_config(self, pin: int, mode: GpioMode, *, initial_level: int = 0) -> GpioConfigResult:
        req = struct.pack('<3B', pin, int(mode), initial_level)
        payload = self._request(MsgType.GPIO_CONFIG_REQ, req)
        return decode_gpio_config_payload(payload)

    def gpio_read(self, pin_mask: int) -> GpioReadResult:
        req = struct.pack('<I', pin_mask & 0xFFFFFFFF)
        payload = self._request(MsgType.GPIO_READ_REQ, req)
        return decode_gpio_read_payload(payload)

    def led_trace(
        self,
        pin: int,
        duration_s: float,
        *,
        interval_s: float = 0.005,
        sleep: Callable[[float], None] = time.sleep,
        monotonic: Callable[[], float] = time.monotonic,
        until: Callable[[list[tuple[int, int]]], bool] | None = None,
    ) -> list[tuple[int, int]]:
        """Poll `GPIO_READ` on one input pin for `duration_s`; return `(fixture uptime_us, level)` samples.

        About 200 Hz by default (Fixture Protocol v3, M9c). The stamps are the fixture's own clock, the
        same clock `timed_reset_pulse()` brackets an NRST pulse with, so a decoded LED pattern and a
        pulse can be compared directly. A missed poll only widens the gap between two samples.

        `until(samples)` runs after each sample and may use this client (an NRST pulse at a moment
        the trace shows); the trace ends early when it returns true.
        """
        if duration_s <= 0 or interval_s <= 0:
            raise ValueError('led_trace needs a positive duration and interval')
        self.gpio_config(pin, GpioMode.INPUT_HIZ)
        mask = 1 << pin
        samples: list[tuple[int, int]] = []
        end = monotonic() + duration_s
        next_poll = monotonic()
        while True:
            reading = self.gpio_read(mask)
            samples.append((reading.uptime_us, 1 if reading.levels_mask & mask else 0))
            next_poll += interval_s
            if until is not None and until(samples):
                return samples
            now = monotonic()
            if now >= end:
                return samples
            if next_poll > now:
                sleep(min(next_poll, end) - now)
            else:
                next_poll = now

    def timed_reset_pulse(self, target_id: int, *, pulse_ms: int = 20) -> tuple[int, int]:
        """`PULSE_RESET` bracketed by `GET_CLOCK`: return the fixture uptimes just before and after it."""
        before = self.get_clock().uptime_us
        result = self.reset_target(target_id, ResetAction.PULSE_RESET, pulse_ms=pulse_ms)
        if result.lines_state:
            raise FixtureError('fixture reset line still asserted after the pulse')
        return before, self.get_clock().uptime_us

    def gpio_write(self, pin: int, level: int) -> GpioWriteResult:
        req = struct.pack('<2B', pin, level)
        payload = self._request(MsgType.GPIO_WRITE_REQ, req)
        return decode_gpio_write_payload(payload)

    def quad_start(
        self,
        edge_hz: int,
        dir: int = 1,
        *,
        edge_count: int = 0,
        glitch_width_ns: int = 0,
        glitch_every_n: int = 0,
        glitch_chan_mask: int = 0,
        target_id: int = TARGET_MAIN_S3,
    ) -> QuadStartResult:
        req = struct.pack(
            '<Ib3I2B',
            edge_hz,
            dir,
            edge_count,
            glitch_width_ns,
            glitch_every_n,
            glitch_chan_mask,
            target_id,
        )
        if self._quad_active:
            raise FixtureError('quad is active or its previous start is uncertain', status=Status.ERR_BUSY)
        self._quad_active = True
        try:
            return decode_quad_start_payload(self._request(MsgType.QUAD_START_REQ, req))
        except FixtureError as exc:
            if exc.status in (Status.ERR_BAD_ARG, Status.ERR_BAD_LEN, Status.ERR_UNSUPPORTED):
                self._quad_active = False
            raise

    def quad_stop(self) -> QuadStopResult:
        payload = self._request(MsgType.QUAD_STOP_REQ)
        res = decode_quad_stop_payload(payload)
        self._quad_active = False
        return res

    def quad_status(self) -> QuadStatusResult:
        payload = self._request(MsgType.QUAD_STATUS_REQ)
        return decode_quad_status_payload(payload)

    def quad_glitch(
        self,
        chan_mask: int,
        width_ns: int,
        gap_ns: int,
        count: int,
        *,
        target_id: int = TARGET_MAIN_S3,
    ) -> QuadGlitchResult:
        req = struct.pack('<BIIHB', chan_mask, width_ns, gap_ns, count, target_id)
        est_s = count * (width_ns + gap_ns) / 1e9
        timeout = max(self.timeout_s, est_s + 2.0)
        if self._quad_active:
            raise FixtureError('quad is active or its previous start is uncertain', status=Status.ERR_BUSY)
        self._quad_active = True
        try:
            payload = self._request(MsgType.QUAD_GLITCH_REQ, req, timeout_s=timeout)
            result = decode_quad_glitch_payload(payload)
        except FixtureError as exc:
            if exc.status in (Status.ERR_BAD_ARG, Status.ERR_BAD_LEN, Status.ERR_UNSUPPORTED):
                self._quad_active = False
            raise
        self._quad_active = False
        if result.emitted != count or result.tx_underrun_count:
            raise FixtureError('fixture glitch burst was incomplete or had a TX underrun')
        return result

    def capture_start(self, chan_mask: int, *, stream_bulk: bool = False) -> CaptureStartResult:
        if chan_mask == 0 or chan_mask > 0xFF or ((chan_mask & 0x0F) and (chan_mask & 0xF0)):
            raise FixtureError('capture mask must select a non-empty single bank (0x0F or 0xF0)', status=Status.ERR_BAD_ARG)
        flags = int(CaptureFlag.STREAM_BULK) if stream_bulk else 0
        req = struct.pack('<2B', chan_mask, flags)
        if self._capture_active:
            raise FixtureError('capture is active or its previous start is uncertain', status=Status.ERR_BUSY)
        previous_bulk, previous_error = self._bulk, self._bulk_error
        self._capture_mask = chan_mask
        self._streaming_mask = chan_mask if stream_bulk else 0
        self._bulk = {}
        self._bulk_error = None
        self._reset_edge_counts.clear()
        self._reset_overflow = False
        self._capture_active = True
        try:
            result = decode_capture_start_payload(self._request(MsgType.CAPTURE_START_REQ, req))
        except FixtureError as exc:
            if exc.status in (Status.ERR_BAD_ARG, Status.ERR_BAD_LEN, Status.ERR_UNSUPPORTED):
                self._capture_active = False
                self._capture_mask = 0
                self._streaming_mask = 0
                self._bulk, self._bulk_error = previous_bulk, previous_error
            raise
        if result.active_mask != chan_mask:
            raise FixtureError('capture start returned the wrong channel mask')
        return result

    def capture_stop(self) -> CaptureStopResult:
        payload = self._request(MsgType.CAPTURE_STOP_REQ)
        try:
            res = decode_capture_stop_payload(payload)
        except FixtureError as exc:
            if exc.status in (Status.ERR_BUSY, Status.ERR_BAD_ARG):
                self._capture_active = False
                self._capture_mask = 0
                self._streaming_mask = 0
            raise
        self._capture_active = False
        mask, self._capture_mask = self._capture_mask, 0
        stream_mask, self._streaming_mask = self._streaming_mask, 0
        if {channel.chan for channel in res.channels} != {ch for ch in range(MAX_CAPTURE_CHANNELS) if mask & (1 << ch)}:
            raise FixtureError('capture stop returned the wrong summary channels')
        if stream_mask:
            if self._bulk_error is not None:
                raise FixtureError('capture ended with an invalid bulk stream') from self._bulk_error
            for channel in res.channels:
                ch = channel.chan
                state = self._bulk.get(ch)
                if state is None or not state.final_flushed:
                    raise FixtureError(f'capture channel {ch} lacks a final bulk frame')
                if state.dropped:
                    raise FixtureError(f'capture channel {ch} dropped bulk edges ({state.dropped})')
                expected = channel.edges + self._reset_edge_counts.get(ch, 0)
                if state.edge_count != expected:
                    raise FixtureError(f'capture channel {ch} received {state.edge_count} bulk edges, expected {expected}')
                if state.last_level is not None and state.last_level != channel.final_level:
                    raise FixtureError(f'capture channel {ch} bulk and summary disagree on the final level')
        if self._reset_overflow or any(channel.overflow_count for channel in res.channels):
            raise FixtureError('capture ended with a DMA or PIO overflow')
        return res

    def capture_read(self, chan_mask: int, *, reset_summary: bool = False) -> CaptureReadResult:
        req = struct.pack('<2B', chan_mask, 1 if reset_summary else 0)
        payload = self._request(MsgType.CAPTURE_READ_REQ, req)
        try:
            result = decode_capture_read_payload(payload)
        except FixtureError as exc:
            if exc.status in (Status.ERR_BUSY, Status.ERR_BAD_ARG):
                self._capture_active = False
                self._capture_mask = 0
                self._streaming_mask = 0
            raise
        if reset_summary:
            expected = {ch for ch in range(MAX_CAPTURE_CHANNELS) if chan_mask & (1 << ch)}
            if {channel.chan for channel in result.channels} != expected:
                raise FixtureError('capture read returned the wrong summary channels')
            for channel in result.channels:
                ch = channel.chan
                self._reset_edge_counts[ch] = self._reset_edge_counts.get(ch, 0) + channel.edges
                self._reset_overflow |= bool(channel.overflow_count)
        return result


@contextmanager
def open_fixture_for_reset(inventory: Inventory, board: str = 'main') -> Iterator[FixtureClient]:
    """Bind a declared reset target while holding the target's board lock, then the fixture lock.

    `board` is `main` or `aux` (S3 EN, `bench.lock`) or `h723` (the WeAct NRST, target 2,
    `bench-h723.lock`, Fixture Protocol v4).
    """
    from .lock import (BenchLock, board_lock_path, fixture_lock_path, require_board_access,
                       require_fixture_access)

    fixture = inventory.fixture
    if fixture is None or fixture.board_id is None:
        raise FixtureError('fixture reset requires inventory with a Pico board identity')
    try:
        target_id = fixture.reset_target_for(board)
    except ValueError as exc:
        raise FixtureError(str(exc)) from exc
    kind = 'h723' if board == 'h723' else 'esp32s3'
    board_path, fixture_path = board_lock_path(kind), fixture_lock_path()
    if board_path == fixture_path:
        raise FixtureError('board and fixture must have distinct lock paths')
    with ExitStack() as stack:
        if require_board_access(kind, board_path) is None:
            if require_fixture_access(fixture_path) is not None:
                raise FixtureError('acquire the target lock before the fixture lock')
            stack.enter_context(BenchLock(board_path, command='fixture reset'))
        if require_fixture_access(fixture_path) is None:
            stack.enter_context(BenchLock(fixture_path, command='fixture reset'))
        client = stack.enter_context(FixtureClient(fixture.resolve_port()))
        hello = client.hello(expected_board_id=fixture.board_id)
        if not hello.capabilities & Capability.RESET_LINES:
            raise FixtureError('fixture does not advertise reset lines')
        if kind == 'h723' and not hello.capabilities & Capability.H723_RESET:
            raise FixtureError('fixture does not advertise the H723 NRST line (CAP_H723_RESET)')
        client._reset_target_id = target_id
        client._reset_board_kind = kind
        yield client
