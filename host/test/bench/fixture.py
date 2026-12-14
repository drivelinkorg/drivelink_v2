"""Host client, binary protocol v2 codec, and reduction helpers for the RP2350 HIL fixture."""
from __future__ import annotations

from collections.abc import Sequence
from dataclasses import asdict, dataclass
from enum import IntEnum, IntFlag
import struct
import time
from typing import Callable

from .endpoints import find_port

PROTO_VERSION = 2
CAPTURE_CYCLES_PER_TICK = 5
MAX_CAPTURE_CHANNELS = 4
MAX_BULK_EDGE_WORDS = 120
MAX_PAYLOAD = 512
FRAME_HEADER_LEN = 4
FRAME_CRC_LEN = 2
MAX_FRAME_BYTES = FRAME_HEADER_LEN + MAX_PAYLOAD + FRAME_CRC_LEN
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


class ChannelKind(IntEnum):
    SELF_QUAL_TX = 1
    SELF_QUAL_RX = 2
    RESET_OD = 3
    CAPTURE_IN = 4
    QUAD_OUT = 5
    I2C_TARGET = 6
    UART = 7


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
        return self.high_sum_ticks / self.period_sum_ticks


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
    if fw_len == 0 or off + fw_len + 1 > len(payload):
        raise FixtureError('HELLO response invalid firmware version length')
    fw_version = payload[off:off + fw_len].decode('utf-8', errors='strict')
    off += fw_len
    channel_count = payload[off]
    off += 1
    if off + channel_count * 4 != len(payload):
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
    if off + pwm_count * 21 + 1 > len(payload):
        raise FixtureError('SELF_QUAL PWM list length mismatch')
    pwm = []
    for _ in range(pwm_count):
        thz, tduty, mper, mhigh, edges, p = struct.unpack_from('<5IB', payload, off)
        off += 21
        pwm.append(PwmQualMeasurement(thz, tduty, mper, mhigh, edges, bool(p)))
    quad_count = payload[off]
    off += 1
    if off + quad_count * 18 != len(payload):
        raise FixtureError('SELF_QUAL quadrature list length mismatch')
    quad = []
    for _ in range(quad_count):
        thz, edges, per, ph, direction, p = struct.unpack_from('<4IbB', payload, off)
        off += 18
        quad.append(QuadQualMeasurement(thz, edges, per, ph, direction, bool(p)))
    try:
        status = Status(status_code)
    except ValueError as exc:
        raise FixtureError(f'SELF_QUAL unknown status {status_code}') from exc
    if status not in (Status.OK, Status.ERR_QUAL_FAILED):
        raise FixtureError(f'SELF_QUAL failed with status {status!r}', status=status)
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
    if count > MAX_CAPTURE_CHANNELS or off + count * _CHANNEL_SUMMARY_STRUCT.size != len(payload):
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
    """Compare fixture `time_us_64()` against host `time.monotonic()` over `[start, end]`.

    Catches a wrong `clk_sys` or crystal assumption on every run.
    For `dt_host >= 60 s`, enforces `max_rel_err` (default 0.5%).
    For shorter dev windows (`min_window_s < 60 s`), dynamically adds USB CDC round-trip jitter
    `(start.rtt_s + end.rtt_s + 0.020) / dt_host` while still catching >2% crystal errors.
    """
    dt_host = end.host_mid_s - start.host_mid_s
    if dt_host < min_window_s or dt_host <= 0.0:
        raise FixtureError(f'clock verification window {dt_host:.3f}s shorter than minimum {min_window_s:.3f}s')
    if end.uptime_us <= start.uptime_us:
        raise FixtureError('fixture clock did not advance across verification window')
    dt_pico_s = (end.uptime_us - start.uptime_us) / 1_000_000.0
    rel_err = abs(dt_pico_s - dt_host) / dt_host
    bound = max_rel_err if dt_host >= 60.0 else max(max_rel_err, (start.rtt_s + end.rtt_s + 0.020) / dt_host)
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
    initial_pwm_level: int = 0,
) -> dict[str, float | int]:
    """Verify DIR never flips while PWM is high and follows at least `min_zero_period_s` of low PWM."""
    if capture_tick_hz <= 0:
        raise ValueError('capture_tick_hz must be positive')
    events = [(e.tick64, 0, e.level) for e in pwm_edges] + [(e.tick64, 1, e.level) for e in dir_edges]
    events.sort(key=lambda item: (item[0], item[1]))

    pwm_level = 1 if initial_pwm_level else 0
    last_pwm_fall_tick: int | None = None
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
            if last_pwm_fall_tick is not None:
                quiet_s = (tick - last_pwm_fall_tick) / capture_tick_hz
                if min_quiet_s is None or quiet_s < min_quiet_s:
                    min_quiet_s = quiet_s
                if quiet_s < min_zero_period_s:
                    raise FixtureError(
                        f'reversal rule violation: quiet gap {quiet_s * 1e6:.2f} us < '
                        f'{min_zero_period_s * 1e6:.2f} us before DIR flip at tick {tick}'
                    )
    if dir_transitions == 0:
        raise FixtureError('reversal rule check observed zero DIR transitions')
    return {
        'dir_transitions': dir_transitions,
        'min_quiet_before_dir_s': min_quiet_s if min_quiet_s is not None else float('inf'),
    }


def measure_watchdog_active_window(
    pwm_edges: Sequence[CapturedEdge],
    *,
    capture_tick_hz: int,
) -> tuple[float, int]:
    """Return `(active_window_s, stray_edges_after_fall)` purely from fixture edge timestamps."""
    if capture_tick_hz <= 0:
        raise ValueError('capture_tick_hz must be positive')
    rises = [e.tick64 for e in pwm_edges if e.level == 1]
    falls = [e.tick64 for e in pwm_edges if e.level == 0]
    if not rises or not falls:
        raise FixtureError('watchdog check observed missing PWM rises or falls')
    first_rise = rises[0]
    last_fall = falls[-1]
    if last_fall <= first_rise:
        raise FixtureError('watchdog check observed last fall before first rise')
    stray = sum(1 for e in pwm_edges if e.tick64 > last_fall)
    return ((last_fall - first_rise) / capture_tick_hz, stray)


def check_disarm_to_safe(
    pwm_edges: Sequence[CapturedEdge],
    *,
    disarm_reply_uptime_us: int,
    capture_start_uptime_us: int,
    capture_tick_hz: int,
    max_latency_s: float = 0.010,
) -> float:
    """Verify PWM drops and stays low within `max_latency_s` (10 ms core_monitor bound) of DISARM."""
    if capture_tick_hz <= 0:
        raise ValueError('capture_tick_hz must be positive')
    if not pwm_edges:
        raise FixtureError('DISARM-to-safe check observed no PWM edges')
    last_edge = pwm_edges[-1]
    if last_edge.level != 0:
        raise FixtureError('DISARM-to-safe check ended with PWM still high')
    disarm_offset_s = (disarm_reply_uptime_us - capture_start_uptime_us) / 1_000_000.0
    last_fall_s = last_edge.tick64 / capture_tick_hz
    latency_s = last_fall_s - disarm_offset_s
    if latency_s > max_latency_s:
        raise FixtureError(
            f'DISARM-to-safe latency {latency_s * 1000:.3f} ms exceeds {max_latency_s * 1000:.3f} ms bound'
        )
    return latency_s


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
    periods: list[int] = []
    highs: list[int] = []
    final_lvl = 1 if initial_level else 0
    for edge in edges:
        lvl = 1 if edge.level else 0
        final_lvl = lvl
        if lvl == 1:
            if last_rise is not None:
                periods.append(edge.tick64 - last_rise)
            last_rise = edge.tick64
            high_open = True
        elif high_open and last_rise is not None:
            highs.append(edge.tick64 - last_rise)
            high_open = False

    period_sum = sum(periods)
    high_sum = sum(highs)
    return {
        'edges': len(edges),
        'cycles': len(periods),
        'final_level': final_lvl,
        'avg_freq_hz': (capture_tick_hz * len(periods) / period_sum) if period_sum > 0 else None,
        'avg_duty': (high_sum / period_sum) if period_sum > 0 else None,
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
        self.epoch: int = 0
        self.prev_t31: int | None = None
        self.dropped: int = 0
        self.final_flushed: bool = False
        self.edges: list[CapturedEdge] = []

    def push_chunk(self, chunk: BulkEdgeChunk) -> None:
        self.dropped = max(self.dropped, chunk.dropped)
        if chunk.flags & BulkEdgeFlag.FINAL_FLUSH:
            self.final_flushed = True
        if chunk.raw_words:
            chunk_epoch = chunk.base_tick & ~0x7FFFFFFF
            for idx, word in enumerate(chunk.raw_words):
                level = (word >> 31) & 0x01
                t31 = word & 0x7FFFFFFF
                if idx == 0:
                    self.epoch = chunk_epoch
                elif self.prev_t31 is not None and t31 < self.prev_t31:
                    self.epoch += 1 << 31
                self.prev_t31 = t31
                self.edges.append(CapturedEdge(chan=chunk.chan, level=level, tick64=self.epoch | t31))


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

    def open(self) -> FixtureClient:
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
            ser.reset_input_buffer()
            self._stream = ser
        self._rx_buf.clear()
        self._bulk.clear()
        self._capture_active = False
        self._quad_active = False
        self._stream.write(b'\x00')
        if hasattr(self._stream, 'flush'):
            self._stream.flush()
        return self

    def close(self) -> None:
        if self._stream is not None:
            if self._capture_active:
                try:
                    self.capture_stop()
                except (FixtureError, TimeoutError, OSError):
                    pass
                self._capture_active = False
            if self._quad_active:
                try:
                    self.quad_stop()
                except (FixtureError, TimeoutError, OSError):
                    pass
                self._quad_active = False
            if self._owns_stream:
                try:
                    self._stream.close()
                finally:
                    self._stream = None

    def __enter__(self) -> FixtureClient:
        return self.open()

    def __exit__(self, *_exc) -> None:
        self.close()

    def _next_seq(self) -> int:
        self._seq = (self._seq + 1) & 0xFFFF
        return self._seq

    def _read_some(self) -> bytes:
        assert self._stream is not None
        waiting = getattr(self._stream, 'in_waiting', 0)
        if callable(waiting):
            waiting = waiting()
        chunk = self._stream.read(max(1, int(waiting)))
        return chunk if chunk else b''

    def _handle_bulk_frame(self, frame: DecodedFrame) -> None:
        if frame.msg_type == MsgType.BULK_EDGE_STREAM and len(frame.payload) >= 16:
            chunk = decode_bulk_edge_stream_payload(frame.payload)
            self._bulk.setdefault(chunk.chan, _BulkChannelReassembler()).push_chunk(chunk)
        if self.on_bulk is not None:
            self.on_bulk(frame)

    def _next_frame(self, deadline: float) -> DecodedFrame:
        while True:
            zero_idx = self._rx_buf.find(0x00)
            if zero_idx >= 0:
                raw_enc = bytes(self._rx_buf[:zero_idx])
                del self._rx_buf[:zero_idx + 1]
                if not raw_enc:
                    continue
                try:
                    return decode_frame(raw_enc)
                except ValueError:
                    continue
            if time.monotonic() >= deadline:
                raise TimeoutError('timed out waiting for fixture response frame')
            chunk = self._read_some()
            if chunk:
                self._rx_buf.extend(chunk)
            else:
                time.sleep(0.002)

    def _request(self, msg_type: MsgType, payload: bytes = b'', *, timeout_s: float | None = None) -> bytes:
        if self._stream is None:
            raise RuntimeError('FixtureClient is not open')
        seq = self._next_seq()
        wire = encode_frame(int(msg_type), seq, payload)
        self._stream.write(wire)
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
            while True:
                zero_idx = self._rx_buf.find(0x00)
                if zero_idx < 0:
                    break
                raw_enc = bytes(self._rx_buf[:zero_idx])
                del self._rx_buf[:zero_idx + 1]
                if not raw_enc:
                    continue
                try:
                    frame = decode_frame(raw_enc)
                except ValueError:
                    continue
                if 0x80 <= frame.msg_type <= 0xBF:
                    self._handle_bulk_frame(frame)
            if time.monotonic() >= deadline:
                break
            time.sleep(0.002)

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
        info = decode_hello_payload(payload)
        if info.proto_ver != PROTO_VERSION:
            raise FixtureError(
                f'unsupported fixture protocol version {info.proto_ver}; expected {PROTO_VERSION}'
            )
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
        req = struct.pack('<BBHH', target_id, int(action), pulse_ms, boot_hold_ms)
        timeout = max(self.timeout_s, (pulse_ms + boot_hold_ms) / 1000.0 + 2.0)
        payload = self._request(MsgType.RESET_TARGET_REQ, req, timeout_s=timeout)
        return decode_reset_target_payload(payload)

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

    def get_clock(self) -> ClockReading:
        t0 = time.monotonic()
        payload = self._request(MsgType.GET_CLOCK_REQ)
        t1 = time.monotonic()
        return decode_get_clock_payload(payload, host_mid_s=(t0 + t1) / 2.0, rtt_s=t1 - t0)

    def gpio_config(self, pin: int, mode: GpioMode, *, initial_level: int = 0) -> GpioConfigResult:
        req = struct.pack('<3B', pin, int(mode), 1 if initial_level else 0)
        payload = self._request(MsgType.GPIO_CONFIG_REQ, req)
        return decode_gpio_config_payload(payload)

    def gpio_read(self, pin_mask: int) -> GpioReadResult:
        req = struct.pack('<I', pin_mask & 0xFFFFFFFF)
        payload = self._request(MsgType.GPIO_READ_REQ, req)
        return decode_gpio_read_payload(payload)

    def gpio_write(self, pin: int, level: int) -> GpioWriteResult:
        req = struct.pack('<2B', pin, 1 if level else 0)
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
    ) -> QuadStartResult:
        req = struct.pack(
            '<Ib3IB',
            edge_hz,
            dir,
            edge_count,
            glitch_width_ns,
            glitch_every_n,
            glitch_chan_mask,
        )
        payload = self._request(MsgType.QUAD_START_REQ, req)
        res = decode_quad_start_payload(payload)
        self._quad_active = True
        return res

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
    ) -> QuadGlitchResult:
        req = struct.pack('<BIIH', chan_mask, width_ns, gap_ns, count)
        est_s = count * (width_ns + gap_ns) / 1e9
        timeout = max(self.timeout_s, est_s + 2.0)
        payload = self._request(MsgType.QUAD_GLITCH_REQ, req, timeout_s=timeout)
        return decode_quad_glitch_payload(payload)

    def capture_start(self, chan_mask: int, *, stream_bulk: bool = False) -> CaptureStartResult:
        for ch in range(MAX_CAPTURE_CHANNELS):
            if chan_mask & (1 << ch):
                self._bulk[ch] = _BulkChannelReassembler()
        flags = int(CaptureFlag.STREAM_BULK) if stream_bulk else 0
        req = struct.pack('<2B', chan_mask, flags)
        payload = self._request(MsgType.CAPTURE_START_REQ, req)
        res = decode_capture_start_payload(payload)
        self._capture_active = True
        return res

    def capture_stop(self) -> CaptureStopResult:
        payload = self._request(MsgType.CAPTURE_STOP_REQ)
        res = decode_capture_stop_payload(payload)
        self._capture_active = False
        return res

    def capture_read(self, chan_mask: int, *, reset_summary: bool = False) -> CaptureReadResult:
        req = struct.pack('<2B', chan_mask, 1 if reset_summary else 0)
        payload = self._request(MsgType.CAPTURE_READ_REQ, req)
        return decode_capture_read_payload(payload)
