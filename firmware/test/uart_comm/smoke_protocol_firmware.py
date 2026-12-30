"""
smoke_protocol_firmware.py - check that the main firmware's diag and time
protocols answer over the link (docs/protocol/diag.md, time.md).

This is not a pytest suite: it runs against the main firmware (firmware/targets/), not
the uart_comm test app. Flash it, then run from firmware/test/uart_comm/:

    python smoke_protocol_firmware.py --port COM5            (the S3 devkit, at 921600 baud)

For the H723, give `--uid` and `--identity` as host/test/bench/boards.py does.

After GET_INFO has shown the board's identity, it checks, each with the protocol version
the firmware must speak:
  - diag      GetInfo (0x23) -> response on 0x63, diag v4
  - diag      GetEntries(0) -> response on 0x63 (the diag task's largest stack use)
  - time ping host request 0x02 -> stamped response 0x42, independent v1

Exit code 0 when every check passes. A wrong answer ends in an AssertionError, a missing one doesn't. Read task stack high-water marks over
the link (`drivelink-cli task-stats`).
"""

from __future__ import annotations

import argparse
import sys
import struct
import time

from protocol import UartCommProto
from smoke_core_firmware import Client, add_link_args

DIAG_QUERY, DIAG_RESPONSE, DIAG_VERSION = 0x23, 0x63, 0x04
TIME_REQUEST, TIME_RESPONSE, TIME_VERSION = 0x02, 0x42, 1



def wait_for(proto: UartCommProto, msg_type: int, seq: int | None, timeout: float) -> bytes:
    """Read frames until one of `msg_type` (with `seq` at payload[1], if given) arrives.
    Other traffic (diag events, status and other streams) is skipped."""
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(f"no frame of type 0x{msg_type:02X} within {timeout:.1f}s")
        t, payload = proto.read_frame(timeout=remaining)
        if t == msg_type and (seq is None or (len(payload) > 1 and payload[1] == seq)):
            return payload


def check(name: str, ok: bool | None, detail: str) -> bool | None:
    """`ok` is None if no answer came."""
    print(f"[{'PASS' if ok else 'FAIL'}] {name}: {detail}")
    return ok


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_link_args(parser)
    client = Client(parser.parse_args(argv))
    try:
        # Opening the port can reset the board (the first open after a flash does,
        # through the adapter's DTR/RTS lines), and a command sent while it boots is
        # lost. connect() repeats GET_INFO until the board answers.
        client.connect()
        results = run_checks(client.proto)
    finally:
        client.close()
    print("smoke test:", "PASS" if all(results) else "FAIL")
    assert False not in results, "a wrong answer"
    return 0 if all(results) else 1


def run_checks(proto: UartCommProto) -> list[bool | None]:
    results: list[bool | None] = []

    # diag GetInfo: version, seq, subcommand GetInfo.
    proto.send_command(DIAG_QUERY, bytes([DIAG_VERSION, 0x31, 0x01]))
    try:
        p = wait_for(proto, DIAG_RESPONSE, 0x31, 3.0)
        ok = len(p) >= 4 + 11 and p[0] == DIAG_VERSION and p[2] == 0x01 and p[3] == 0x00
        results.append(check("diag GetInfo", ok,
                             f"version {p[0]}, result {p[3] if len(p) > 3 else '?'}, "
                             f"{len(p)} bytes"))
    except TimeoutError as exc:
        results.append(check("diag GetInfo", None, str(exc)))

    # diag GetEntries from slot 0: version, seq, subcommand GetEntries, start.
    proto.send_command(DIAG_QUERY, bytes([DIAG_VERSION, 0x34, 0x02, 0x00]))
    try:
        p = wait_for(proto, DIAG_RESPONSE, 0x34, 3.0)
        ok = len(p) >= 6 and p[0] == DIAG_VERSION and p[2] == 0x02 and p[3] == 0x00
        results.append(check("diag GetEntries", ok,
                             f"version {p[0]}, result {p[3] if len(p) > 3 else '?'}, "
                             f"total {p[4] if len(p) > 4 else '?'}, {len(p)} bytes"))
    except TimeoutError as exc:
        results.append(check("diag GetEntries", None, str(exc)))

    # Neither invalid request may generate a time reply. The next reply must
    # belong to the valid request; then exercise ordinary diag/ping pool reuse.
    proto.send_command(TIME_REQUEST, b'\x01\x00')
    proto.send_command(TIME_REQUEST, struct.pack('<BH', 2, 0x7131))
    proto.send_command(TIME_REQUEST, struct.pack('<BH', TIME_VERSION, 0x7132))
    try:
        p = wait_for(proto, TIME_RESPONSE, None, 3.0)
        ok = len(p) == 19
        if ok:
            version, ident, rx, tx = struct.unpack('<BHQQ', p)
            ok = version == TIME_VERSION and ident == 0x7132 and tx >= rx > 0
        results.append(check('time ping', ok, f'{len(p)} bytes, RX/TX order and CRC'))
    except TimeoutError as exc:
        results.append(check('time ping', None, str(exc)))

    return results


if __name__ == "__main__":
    sys.exit(main())
