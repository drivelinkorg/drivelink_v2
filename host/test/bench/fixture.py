"""Host client and binary protocol v1 codec for the RP2350 HIL fixture."""
from __future__ import annotations

from dataclasses import asdict, dataclass
from enum import IntEnum, IntFlag
import struct
import time
from typing import Callable

from .endpoints import find_port

PROTO_VERSION = 1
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

    HELLO_RSP = 0x41
    RESET_TARGET_RSP = 0x42
    SELF_QUAL_RSP = 0x43
    REBOOT_TO_BOOTSEL_RSP = 0x44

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
    capabilities: int
    board_id: str
    fw_version: str
    channels: tuple[FixtureChannel, ...]

    def to_dict(self) -> dict:
        return {
            'proto_ver': self.proto_ver,
            'sys_clk_hz': self.sys_clk_hz,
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
    pwm: tuple[PwmQualMeasurement, ...]
    quad: tuple[QuadQualMeasurement, ...]

    def to_dict(self) -> dict:
        return {
            'status': int(self.status),
            'overall_pass': self.overall_pass,
            'pwm': [asdict(item) for item in self.pwm],
            'quad': [asdict(item) for item in self.quad],
        }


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


def decode_hello_payload(payload: bytes) -> FixtureHello:
    min_len = 1 + 2 + 4 + 4 + 8 + 1 + 1
    if len(payload) < min_len:
        raise FixtureError('HELLO response truncated')
    status_code, proto_ver, sys_clk_hz, capabilities, board_raw, fw_len = struct.unpack_from(
        '<BHII8sB', payload, 0
    )
    if status_code != Status.OK:
        raise FixtureError(f'HELLO failed with status {_status_name(status_code)!r}', status=Status(status_code))
    off = 20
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
        capabilities=capabilities,
        board_id=board_raw.hex(),
        fw_version=fw_version,
        channels=channels,
    )


def decode_reset_target_payload(payload: bytes) -> ResetTargetResult:
    if len(payload) == 1 and payload[0] != Status.OK:
        raise FixtureError(f'RESET_TARGET failed with status {_status_name(payload[0])!r}',
                           status=Status(payload[0]))
    if len(payload) != 3:
        raise FixtureError(f'RESET_TARGET response unexpected length {len(payload)}')
    status_code, target_id, lines_state = struct.unpack('<3B', payload)
    if status_code != Status.OK:
        raise FixtureError(f'RESET_TARGET failed with status {_status_name(status_code)!r}',
                           status=Status(status_code))
    return ResetTargetResult(target_id=target_id, lines_state=lines_state)


def decode_self_qual_payload(payload: bytes) -> SelfQualResult:
    if len(payload) == 1 and payload[0] != Status.OK:
        raise FixtureError(f'SELF_QUAL failed with status {_status_name(payload[0])!r}',
                           status=Status(payload[0]))
    if len(payload) < 4:
        raise FixtureError(f'SELF_QUAL response truncated ({len(payload)} bytes)')
    status_code, overall_pass, pwm_count = struct.unpack_from('<3B', payload, 0)
    off = 3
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
        pwm=tuple(pwm),
        quad=tuple(quad),
    )


def find_fixture_port(usb_serial: str) -> str | None:
    """Resolve the RP2350 fixture CDC serial port by USB serial string."""
    return find_port(usb_serial)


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
        self._stream.write(b'\x00')
        if hasattr(self._stream, 'flush'):
            self._stream.flush()
        return self

    def close(self) -> None:
        if self._stream is not None and self._owns_stream:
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
                    # Drop corrupt or partial resync frame and continue until deadline.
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
                if self.on_bulk is not None:
                    self.on_bulk(frame)
                continue
            if frame.msg_type == expected_rsp and frame.seq == seq:
                return frame.payload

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
