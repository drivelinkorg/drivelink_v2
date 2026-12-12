"""Check the time protocol and reconnect isolation on an M7a STM32H723 USB CDC bench."""

import argparse
import json
import statistics
import struct
import sys
import time

import serial
from serial.tools import list_ports

from protocol import UartCommProto, encode_frame, time_ping_payload
from smoke_protocol_firmware import TIME_REQUEST, TIME_RESPONSE, TIME_VERSION, wait_for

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


def open_cdc(port_name):
    device = serial.Serial(baudrate=115200, timeout=0.02, write_timeout=1)
    # The H723 uses CDC readiness independently of DTR and line coding.
    device.port = port_name
    device.dtr = False
    device.open()
    return device


def drain_and_check_clean(device):
    time.sleep(0.05)
    waiting = device.in_waiting
    stale = device.read(waiting) if waiting else b''
    if stale:
        raise ValueError(f'unexpected stale incoming bytes before test traffic ({len(stale)} B): {stale.hex()}')


def send_pings(proto, base_id, count, record_samples=False):
    latency_us = []
    samples = []
    seen_ids = set()
    for i in range(count):
        ident = base_id + i
        start_ns = time.monotonic_ns()
        proto.send_command(TIME_REQUEST, time_ping_payload(ident))
        reply = wait_for(proto, TIME_RESPONSE, None, 1.0)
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
                   p95_us=ordered[int((count - 1) * .95)], max_us=ordered[-1])
    if record_samples:
        summary['samples'] = samples
    return summary


def run(port, count, record_samples=False):
    device = open_cdc(port)
    try:
        proto = UartCommProto(device)
        drain_and_check_clean(device)
        proto.send_command(TIME_REQUEST, b'\x01\x00')
        proto.send_command(TIME_REQUEST, struct.pack('<BH', 2, 0x7131))
        return send_pings(proto, 0x8000, count, record_samples=record_samples)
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
        drain_and_check_clean(device)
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

    device = open_cdc(port.device)
    try:
        drain_and_check_clean(device)
        proto = UartCommProto(device)
        if leave_partial:
            # Send the trailing bytes of the pre-reconnect partial frame; must NOT assemble a reply.
            partial_frame = encode_frame(TIME_REQUEST, time_ping_payload(0x8FFF))
            device.write(partial_frame[-2:])
            device.flush()
        post = send_pings(proto, 0x9000, count, record_samples=record_samples)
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
