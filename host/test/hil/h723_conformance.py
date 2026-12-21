#!/usr/bin/env python3
"""Pinless descriptor conformance on the WeAct H723 (M7c, multi_controller/D-122).

The HIL runner drives the S3 bench; this runs the same pinless suite on the
H723's USB CDC port under the H723 bench lock. Bare-bench exclusions and GPIO
module types are skipped; only `bus.sim` is expected unregistered. It drives
no pins. The layout, params and saved state are restored by the suite.

  python host/test/hil/h723_conformance.py --port COM7 [--cli PATH] [--out FILE]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from hil._conformance import CORE_PINLESS_TYPES, MODULE_CATALOG, check_accounting, run_conformance_suite  # noqa: E402
from bench import Device, as_endpoint  # noqa: E402
from bench.lock import BenchLock, require_recovered  # noqa: E402
from bench.safety import checked_board  # noqa: E402

# Only after `hil` is imported: tools/hil.py, a regular module, would win over
# the hil namespace package.
sys.path.append(str(HERE.parents[2] / 'tools'))
from bench_fw import h723_cli, h723_lock_path  # noqa: E402  (the one H723 lock, multi_controller/D-53)
from validation.config import Unavailable  # noqa: E402


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--port', required=True, help='the H723 USB CDC port (COMx or /dev/...)')
    parser.add_argument('--cli', help='drivelink-cli (default: the host superbuild)')
    parser.add_argument('--out', type=Path, help='write the summary JSON here')
    args = parser.parse_args(argv)
    try:
        cli_path = h723_cli(args.cli)
    except Unavailable as error:
        parser.error(str(error))
    cli = Device(cli_path, as_endpoint(args.port))
    with BenchLock(h723_lock_path(), command='h723_conformance.py') as lock:
        require_recovered(lock.path, 'h723')
        checked_board(cli, cli.connect()['device_id'], 'h723')
        summary = run_conformance_suite(cli, target='h723', mode='pinless', catalog=MODULE_CATALOG)
    if args.out:
        args.out.write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    check_accounting(summary)
    tested = {row['name'] for row in summary['tested']}
    missing = CORE_PINLESS_TYPES - tested
    if missing:
        raise SystemExit(f'FAIL: pinless types not tested: {sorted(missing)}')
    print(f"PASS h723 conformance: {len(tested)} pinless types; "
          f"{len(summary['excluded'])} excluded, {len(summary['not_selected'])} GPIO skipped, "
          f"{len(summary['unregistered'])} unregistered as expected")
    return 0


if __name__ == '__main__':
    sys.exit(main())
