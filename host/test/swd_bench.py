"""Measure the ST-Link probes of the bench: identity, error rate over speed, and what a halt does.

The numbers behind the speeds in `bench/swd.py` and the ST-Link section of docs/bench.md come from here, so that they
can be measured again with other probes or wires. Nothing here judges the firmware. The boards stay unloaded: a halt
stops control, and `flash` replaces what is on the board.

    python host/test/swd_bench.py probes
    python host/test/swd_bench.py reads --board h723 --khz 25 240 950 1800 4000
    python host/test/swd_bench.py flash --board f411 --khz 4000 --write app.bin 0x0800C000
    python host/test/swd_bench.py halt --board h723 --tool programmer
"""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time

from bench import write_json
from bench.inventory import inventory_path
from bench.lock import board_lock_path, require_recovered, workspace
from bench.swd import (CHIPS, S_HALT, S_RESET_ST, Probe, ProbeNotFound, SwdError, list_probes, open_probe,
                       resolve_programmer, stm32_boards)
from bench.swd_dump import REGISTERS, SCB, WATCHDOG_FREEZE, read_boot_record, reset_causes

SPEEDS_KHZ = (25, 240, 950, 1800, 4000)
READ_WORDS = 64  # one read of the comparison: enough to see a shift by four words
# After the halt: an H723 whose clock check fails records it and is reset by its watchdog only some seconds later.
AFTER_S = 15
F411_SESSION = 0x2001FFE8  # SharedBlock::last_session, new at each start of the F411's bootloader or app
OPENOCD_TARGETS = {'h723': 'target/stm32h7x.cfg', 'f411': 'target/stm32f4x.cfg'}


def probes(args) -> dict:
    programmer = resolve_programmer(args.programmer)
    found = {'probes': [str(info) for info in list_probes(programmer)], 'boards': {}}
    for kind in sorted(stm32_boards(inventory_path(args.inventory))):
        try:
            with open_board(args, kind) as probe:
                found['boards'][kind] = str(probe.info)
        except ProbeNotFound as error:
            found['boards'][kind] = str(error)
    return found


def open_board(args, kind=None):
    return open_probe(kind or args.board, inventory=args.inventory, programmer=args.programmer,
                      allow_powered=args.allow_powered, command=f'swd_bench {args.cmd}')


def refuse_unrecovered(kind) -> None:
    """A board that waits for `hil.py recover` isn't written or reset by anything else."""
    if kind == 'h723':
        require_recovered(board_lock_path('h723'), 'h723')


def reads(args) -> dict:
    """Single reads of one flash block at each speed. A sample is wrong when it differs from the agreed content."""
    with open_board(args) as probe:
        origin = probe.chip.flash_origin
        reference = probe.read_blocks([(origin, READ_WORDS)])
        rows = []
        for khz in args.khz:
            count, last, started = Counter(), None, time.monotonic()
            for _ in range(args.count):
                try:
                    count['ok' if probe.sample(origin, READ_WORDS, khz) == reference else 'wrong'] += 1
                except SwdError as error:
                    count['failed'] += 1
                    last = str(error)
            rows.append({'khz': khz, 'ok': count['ok'], 'wrong': count['wrong'], 'failed': count['failed'],
                         'seconds_each': round((time.monotonic() - started) / args.count, 2),
                         'last_error': last})
            print(json.dumps(rows[-1]), flush=True)
        return {'board': args.board, 'probe': str(probe.info), 'words': READ_WORDS, 'reads': rows}


def flash(args) -> dict:
    """Write, verify and reset, `--count` times at each speed."""
    writes = [(Path(path), address) for path, address in args.write]
    refuse_unrecovered(args.board)
    with open_board(args) as probe:
        rows = []
        for khz in args.khz:
            errors, times = [], []
            for _ in range(args.count):
                started = time.monotonic()
                try:
                    probe.program(writes, freq_khz=khz)
                    times.append(round(time.monotonic() - started, 1))
                except SwdError as error:
                    errors.append(str(error))
            rows.append({'khz': khz, 'ok': len(times), 'failed': len(errors), 'errors': errors[:5],
                         'seconds': [min(times), max(times)] if times else None})
            print(json.dumps(rows[-1]), flush=True)
        return {'board': args.board, 'probe': str(probe.info), 'bytes': sum(path.stat().st_size for path, _ in writes),
                'flash': rows}


def observe(probe: Probe) -> dict:
    """What tells whether the board restarted, and whether its watchdog stops in a halt. The core keeps its state."""
    addresses = REGISTERS[probe.chip.kind]
    words = probe.read_words([addresses['dbgmcu_cr'], addresses['dbgmcu_freeze'], addresses['reset_flags'], SCB['dhcsr']])
    freeze = words[addresses['dbgmcu_freeze']]
    seen = {'halted': bool(words[SCB['dhcsr']] & S_HALT), 'dbgmcu_cr': f'0x{words[addresses["dbgmcu_cr"]]:08x}',
            'dbgmcu_freeze': f'0x{freeze:08x}',
            'watchdog_stops_in_halt': bool(freeze & WATCHDOG_FREEZE[probe.chip.kind]),
            'reset_flags': reset_causes(probe.chip.kind, words[addresses['reset_flags']])}
    if probe.chip.kind == 'h723':
        record = read_boot_record(probe)
        seen['boot'] = record.get('boot_seq')
        seen['reset_flags'] = record.get('reset_causes', seen['reset_flags'])  # the loader clears the register
        seen['crash'] = record.get('crash')
    else:
        seen['boot'] = f'0x{probe.read_words([F411_SESSION])[F411_SESSION]:08x}'
    return seen


def openocd_path() -> str:
    found = shutil.which('openocd')
    if found:
        return found
    from validation import toolchains  # ESP-IDF's OpenOCD has the ST-Link driver and both targets
    found = shutil.which('openocd', path=toolchains.idf_env()['PATH'])
    if not found:
        raise SwdError('OpenOCD not found; it comes with ESP-IDF')
    return found


def halt_with_openocd(probe: Probe, seconds: float, programmer: str, run=subprocess.run) -> None:
    """Halt, wait and resume in one OpenOCD session."""
    # OpenOCD picks an ST-Link by serial number, and the clones share theirs.
    if len(list_probes(programmer)) != 1:
        raise SwdError('OpenOCD can\'t tell two probes with one serial number apart: unplug the other one')
    argv = [openocd_path(), '-f', 'interface/stlink.cfg', '-f', OPENOCD_TARGETS[probe.chip.kind], '-c', 'gdb_port disabled',
            '-c', 'tcl_port disabled', '-c', 'telnet_port disabled', '-c', 'init', '-c', 'halt', '-c',
            f'sleep {int(seconds * 1000)}', '-c', 'resume', '-c', 'shutdown']
    done = run(argv, capture_output=True, text=True, timeout=seconds + 40)
    if done.returncode:
        raise SwdError(f'OpenOCD exited {done.returncode}: {done.stderr.strip()[-400:]}')


def hold_with_programmer(probe: Probe, seconds: float) -> dict:
    """Halt and hold in one programmer session, and what the core and its debug bits said inside it."""
    addresses = REGISTERS[probe.chip.kind]
    started = time.monotonic()
    dhcsr, words = probe.held_halt(seconds, [addresses['dbgmcu_cr'], addresses['dbgmcu_freeze']])
    freeze = words[addresses['dbgmcu_freeze']]
    return {'session_seconds': round(time.monotonic() - started, 1), 'halted': bool(dhcsr[0] & S_HALT),
            'halted_at_end': bool(dhcsr[1] & S_HALT),  # false when a reset in the halt let the core run again
            'reset_in_halt': bool(dhcsr[1] & S_RESET_ST), 'dbgmcu_cr': f'0x{words[addresses["dbgmcu_cr"]]:08x}',
            'dbgmcu_freeze': f'0x{freeze:08x}',
            'watchdog_stops_in_halt': bool(freeze & WATCHDOG_FREEZE[probe.chip.kind])}


def halt(args) -> dict:
    """Halt the board for `--seconds`, let it run again, and compare what it says before and after.

    `after_reset` shows which debug bits a software reset leaves; for a power cycle run `observe` before and after it.
    """
    refuse_unrecovered(args.board)
    with open_board(args) as probe:
        report = {'board': args.board, 'tool': args.tool, 'seconds': args.seconds, 'before': observe(probe)}
        if args.tool == 'programmer':
            report['held'] = hold_with_programmer(probe, args.seconds)
        else:
            halt_with_openocd(probe, args.seconds, resolve_programmer(args.programmer))
        time.sleep(AFTER_S)
        report['after'] = observe(probe)
        report['restarted'] = report['after']['boot'] != report['before']['boot']
        probe.reset()
        time.sleep(2)
        report['after_reset'] = observe(probe)
        return report


def observe_command(args) -> dict:
    with open_board(args) as probe:
        return {'board': args.board, 'probe': str(probe.info), **observe(probe)}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--inventory', type=Path, help='bench inventory (default: the configured one)')
    parser.add_argument('--programmer', help='path to STM32_Programmer_CLI')
    parser.add_argument('--allow-powered', action='store_true',
                        help='connect although a motor or driver supply is declared (an agent asks the user first)')
    parser.add_argument('--out', type=Path, help='write the report to this JSON file too')
    commands = parser.add_subparsers(dest='cmd', required=True)
    commands.add_parser('probes', help='list the probes and the board behind each')
    speeds = argparse.ArgumentParser(add_help=False)
    speeds.add_argument('--khz', type=int, nargs='+', default=SPEEDS_KHZ)
    speeds.add_argument('--count', type=int, default=20)
    board = argparse.ArgumentParser(add_help=False)
    board.add_argument('--board', choices=sorted(CHIPS), required=True)
    commands.add_parser('reads', parents=[board, speeds], help='wrong and failed reads at each speed')
    writer = commands.add_parser('flash', parents=[board, speeds], help='flash and verify cycles at each speed')
    writer.add_argument('--write', nargs=2, action='append', required=True, metavar=('FILE', 'ADDRESS'))
    commands.add_parser('observe', parents=[board], help='boot count, reset flags and debug bits, without a halt')
    halter = commands.add_parser('halt', parents=[board], help='halt the board and see what its watchdog did')
    halter.add_argument('--tool', choices=('programmer', 'openocd'), required=True)
    halter.add_argument('--seconds', type=float, default=10)
    args = parser.parse_args(argv)
    if getattr(args, 'count', 1) < 1:
        parser.error('--count must be positive')
    try:
        report = {'probes': probes, 'reads': reads, 'flash': flash, 'observe': observe_command, 'halt': halt}[args.cmd](args)
    except (RuntimeError, ValueError, OSError, workspace.WorkspaceError) as error:
        print(f'FAIL swd_bench {args.cmd}: {error}', file=sys.stderr)
        return 1
    if args.out:
        write_json(args.out, report)
    print(json.dumps(report, indent=2))
    return 1 if any(row['failed'] for row in report.get('flash', ())) else 0


if __name__ == '__main__':
    raise SystemExit(main())
