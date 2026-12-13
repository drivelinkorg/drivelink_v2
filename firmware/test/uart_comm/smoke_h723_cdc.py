"""Check the time protocol and reconnect isolation on the STM32H723 USB CDC bench.

Since M7c the H723 runs the real Core: status heartbeats (0x80), diag events
(0xC0) and core events (0xC1) arrive without a request. They are decoded and
counted; any other frame that was not asked for, such as a reply left over
from an earlier session, fails the check.
"""

import argparse
import json
import statistics
import struct
import sys
import time

import serial
from serial.tools import list_ports

from protocol import (CORE_PROTOCOL_VERSION, DIAG_PROTOCOL_VERSION, OVERHEAD,
                      UartCommProto, encode_frame, time_ping_payload)
from smoke_protocol_firmware import TIME_REQUEST, TIME_RESPONSE, TIME_VERSION

STATUS_STREAM, DIAG_EVENT, CORE_EVENT = 0x80, 0xC0, 0xC1
DIAG_KINDS = {1: 'record', 2: 'counter_delta', 3: 'cleared', 4: 'boot'}

VID_PID = (0x1209, 0x0010)  # Shared private test identity. Never select by VID/PID alone.
PRODUCT = 'DriveLink WeAct MiniSTM32H723'


def validate_port(port, uid):
    if port is None or (port.vid, port.pid) != VID_PID or (port.serial_number or '').casefold() != uid:
        return None
    # Some Windows drivers omit the manufacturer/product fields in list_ports.
    # Verify the device-specific strings where the OS exposes them.
    if port.manufacturer and port.manufacturer != 'DriveLink' and port.manufacturer != 'Microsoft':
        raise ValueError(f'unexpected manufacturer {port.manufacturer!r}')
    if port.product and port.product != PRODUCT:
        raise ValueError(f'unexpected product {port.product!r}')
    return port


def match_port(port_name, uid):
    port = next((p for p in list_ports.comports() if p.device.casefold() == port_name.casefold()), None)
    return validate_port(port, uid)


def match_uid(uid):
    for port in list_ports.comports():
        matched = validate_port(port, uid)
        if matched is not None:
            return matched
    return None


def open_cdc(port_name, retry_s=0.0, retry_delay_s=0.05):
    """Open the CDC port with DTR clear; retry briefly on Windows reopen races."""
    deadline = time.monotonic() + retry_s
    while True:
        device = serial.Serial(baudrate=115200, timeout=0.02, write_timeout=1)
        # The H723 uses CDC readiness independently of DTR and line coding.
        device.port = port_name
        device.dtr = False
        try:
            device.open()
            return device
        except (serial.SerialException, OSError):
            if retry_s <= 0 or time.monotonic() >= deadline:
                raise
            time.sleep(retry_delay_s)


class Unsolicited:
    """Frames the device sends unasked: decoded, counted and kept."""

    def __init__(self):
        self.status = 0
        self.arm_states = set()
        self.diag = []
        self.core_events = 0

    def take(self, msg_type, payload):
        if msg_type == STATUS_STREAM:
            # version u8 | epoch u8 | counter u16 | timestamp u64 | arm_state u8 | ...
            if len(payload) < 19:
                raise ValueError(f'short status frame ({len(payload)} B): {payload.hex()}')
            loops = payload[17]
            if (payload[0] != CORE_PROTOCOL_VERSION or payload[12] > 2
                    or loops > 8 or len(payload) != 19 + 5 * loops):
                raise ValueError(f'invalid status frame: {payload.hex()}')
            self.status += 1
            self.arm_states.add(payload[12])
        elif msg_type == DIAG_EVENT:
            # version u8 | sequence u16 | kind u8 | flags u8 | body
            if len(payload) < 5:
                raise ValueError(f'short diag event ({len(payload)} B): {payload.hex()}')
            kind = payload[3]
            size = {1: 31, 3: 17, 4: 17}.get(kind)
            if kind == 2 and len(payload) >= 14:
                size = 14 + 12 * payload[13]
            if payload[0] != DIAG_PROTOCOL_VERSION or len(payload) != size:
                raise ValueError(f'invalid diag event: {payload.hex()}')
            event = dict(sequence=struct.unpack_from('<H', payload, 1)[0], kind=DIAG_KINDS[kind])
            if kind == 1:
                _, severity, source, instance, code = struct.unpack_from('<QBBBH', payload, 5)
                event.update(severity=severity, source=source, instance=instance, code=code)
            self.diag.append(event)
        elif msg_type == CORE_EVENT:
            if (len(payload) < 2 or payload[0] != CORE_PROTOCOL_VERSION
                    or len(payload) != {1: 11, 2: 8}.get(payload[1])):
                raise ValueError(f'invalid core event: {payload.hex()}')
            self.core_events += 1
        else:
            return False
        return True

    def summary(self):
        return dict(status=self.status, arm_states=sorted(self.arm_states),
                    core_events=self.core_events, diag=self.diag)


def read_expected(proto, unsolicited, msg_type, timeout):
    """The next frame of msg_type; unsolicited frames are taken, anything else fails."""
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(f'no frame of type 0x{msg_type:02X} within {timeout:.1f}s')
        got, payload = proto.read_frame(timeout=remaining)
        if got == msg_type:
            return payload
        if not unsolicited.take(got, payload):
            raise ValueError(f'unexpected frame 0x{got:02X} ({len(payload)} B): {payload.hex()}')


class _CountingSerial:
    """Counts the bytes read, so bytes the frame scanner skips are seen."""

    def __init__(self, ser):
        self.ser, self.count = ser, 0

    @property
    def in_waiting(self):
        return self.ser.in_waiting

    def read(self, n):
        data = self.ser.read(n)
        self.count += len(data)
        return data


def drain_and_check_clean(proto, unsolicited, window_s=0.2):
    """Before test traffic only unsolicited frames may arrive: no replies, no stray bytes."""
    counting = _CountingSerial(proto.ser)
    proto.ser, framed, held = counting, 0, len(proto._rx)
    try:
        deadline = time.monotonic() + window_s
        while (remaining := deadline - time.monotonic()) > 0:
            try:
                got, payload = proto.read_frame(timeout=remaining)
            except TimeoutError:
                break
            framed += OVERHEAD + len(payload)
            if not unsolicited.take(got, payload):
                raise ValueError(f'stale frame 0x{got:02X} before test traffic ({len(payload)} B): {payload.hex()}')
    finally:
        proto.ser = counting.ser
    # A frame still in flight starts with the preamble; anything else is stray.
    pending = bytes(proto._rx)
    skipped = held + counting.count - framed - len(pending)
    if skipped or (pending and not pending.startswith(b'\xAA')):
        raise ValueError(f'unexpected stale incoming bytes before test traffic ({skipped} B skipped, '
                         f'{len(pending)} B pending: {pending.hex()})')


def send_pings(proto, base_id, count, record_samples=False, unsolicited=None):
    unsolicited = unsolicited if unsolicited is not None else Unsolicited()
    latency_us = []
    samples = []
    seen_ids = set()
    for i in range(count):
        ident = base_id + i
        start_ns = time.monotonic_ns()
        proto.send_command(TIME_REQUEST, time_ping_payload(ident))
        reply = read_expected(proto, unsolicited, TIME_RESPONSE, 1.0)
        stop_ns = time.monotonic_ns()
        version, echoed, rx, tx = struct.unpack('<BHQQ', reply)
        if version != TIME_VERSION or not 0 < rx <= tx:
            raise ValueError(f'bad reply to ping {i}: version={version}, id={echoed}, rx={rx}, tx={tx}')
        if echoed in seen_ids:
            raise ValueError(f'duplicate time reply id=0x{echoed:04X}')
        if echoed != ident:
            raise ValueError(f'unexpected time reply id=0x{echoed:04X}, expected 0x{ident:04X}')
        seen_ids.add(echoed)
        rtt_us = (stop_ns - start_ns) // 1000
        latency_us.append(rtt_us)
        if record_samples:
            samples.append(dict(id=ident, host_start_ns=start_ns, host_stop_ns=stop_ns,
                                rtt_us=rtt_us, rx_us=rx, tx_us=tx))
    ordered = sorted(latency_us)
    summary = dict(pings=count, median_us=statistics.median(ordered),
                   p95_us=ordered[int((count - 1) * .95)], max_us=ordered[-1],
                   unsolicited=unsolicited.summary())
    if record_samples:
        summary['samples'] = samples
    return summary


def run(port, count, record_samples=False):
    device = open_cdc(port)
    try:
        proto = UartCommProto(device)
        unsolicited = Unsolicited()
        drain_and_check_clean(proto, unsolicited)
        # Malformed time pings are dropped without a reply (time.md).
        proto.send_command(TIME_REQUEST, b'\x01\x00')
        proto.send_command(TIME_REQUEST, struct.pack('<BH', 2, 0x7131))
        return send_pings(proto, 0x8000, count, record_samples=record_samples, unsolicited=unsolicited)
    finally:
        device.close()


def wait_for_reconnect(port_name, uid, timeout_s):
    deadline = time.monotonic() + timeout_s
    saw_drop = False
    while time.monotonic() < deadline:
        port = match_port(port_name, uid) or match_uid(uid)
        if port is None:
            saw_drop = True
        elif saw_drop:
            return port
        time.sleep(0.05)
    raise TimeoutError(f'port {port_name} (uid={uid}) did not disconnect and re-enumerate within {timeout_s:.1f}s')


def run_reconnect(port_name, uid, count, wait_reconnect_s, leave_partial=False, record_samples=False):
    device = open_cdc(port_name)
    try:
        proto = UartCommProto(device)
        drain_and_check_clean(proto, Unsolicited())
        pre = send_pings(proto, 0x8000, min(10, count), record_samples=record_samples)
        if leave_partial:
            partial_frame = encode_frame(TIME_REQUEST, time_ping_payload(0x8FFF))
            device.write(partial_frame[:-2])
            device.flush()
    finally:
        device.close()

    print('Trigger USB reset/suspend/detach now; waiting for port disappearance and re-enumeration...',
          file=sys.stderr, flush=True)
    t0 = time.monotonic()
    port = wait_for_reconnect(port_name, uid, wait_reconnect_s)
    recovery_s = time.monotonic() - t0

    device = open_cdc(port.device, retry_s=5.0)
    try:
        proto = UartCommProto(device)
        unsolicited = Unsolicited()
        drain_and_check_clean(proto, unsolicited)
        if leave_partial:
            # Send the trailing bytes of the pre-reconnect partial frame; must NOT assemble a reply.
            partial_frame = encode_frame(TIME_REQUEST, time_ping_payload(0x8FFF))
            device.write(partial_frame[-2:])
            device.flush()
        post = send_pings(proto, 0x9000, count, record_samples=record_samples, unsolicited=unsolicited)
    finally:
        device.close()
    return dict(pre_reconnect=pre, recovery_s=round(recovery_s, 3), reconnected_port=port.device,
                post_reconnect=post)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True, help='CDC serial port')
    parser.add_argument('--uid', required=True, help='expected 24-digit USB serial')
    parser.add_argument('--count', type=int, default=100, help='number of pings per phase (default: 100)')
    parser.add_argument('--reconnect', action='store_true',
                        help='run two-session reconnect check checking stale bytes and unique IDs')
    parser.add_argument('--leave-partial', action='store_true',
                        help='send a partial frame before reconnect and its tail after reconnect')
    parser.add_argument('--wait-reconnect-s', type=float, default=30.0,
                        help='seconds to wait for disconnect and re-enumeration (default: 30)')
    parser.add_argument('--samples', action='store_true',
                        help='include raw per-ping host and device timestamps in JSON output')
    args = parser.parse_args()
    uid = args.uid.casefold()
    if len(uid) != 24 or any(c not in '0123456789abcdef' for c in uid):
        parser.error('--uid must be the expected 24-digit hexadecimal UID')
    port = match_port(args.port, uid)
    if port is None:
        parser.error('port does not match the expected H723 development VID/PID and UID')
    if args.reconnect:
        result = run_reconnect(port.device, uid, args.count, args.wait_reconnect_s,
                               leave_partial=args.leave_partial, record_samples=args.samples)
    else:
        result = run(port.device, args.count, record_samples=args.samples)
    print(json.dumps(result))


if __name__ == '__main__':
    main()
