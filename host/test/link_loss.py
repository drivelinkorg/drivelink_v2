"""Count the CLI calls that a lost serial frame slows down. Read-only: it never arms, sets or reboots.

    python host/test/link_loss.py --endpoint serial://COM3 --cli OLD.exe --cli NEW.exe --minutes 10

Every call is a CLI process that finds the serial rate and reads, as the calls of a
smoke's command loop do. With several CLIs the calls alternate, so that all see the
same PC and link. After a slow or failed call it reads the board's link counters: a
change shows that the board received a damaged frame, none that the frame, or its
answer, got lost elsewhere. A call that is slow together with its neighbours is a
busy PC, not a lost frame.
"""
import argparse
import json
from pathlib import Path
import time

from bench import CliError, Device
from bench.lock import require_board_access

LINK_COUNTERS = {1: 'CrcError', 2: 'PartialFrame', 3: 'FrameOrParityError', 4: 'RxOverflow',
                 5: 'LengthError', 6: 'DiscardedBytes', 7: 'HeaderCrcError'}  # source 2, diag_codes.yaml
WATCHDOG_S = 1.


def link_counters(cli):
    return {LINK_COUNTERS[row['code']]: row['count'] for row in cli('diag-entries')
            if row['source'] == 2 and row['code'] in LINK_COUNTERS}


def measure(devices, seconds, clock=time.monotonic):
    """Alternate `groups` reads for `seconds`; return each device's durations and its slow calls."""
    counters = link_counters(devices[0])
    results = [{'cli': str(device.cli_path), 'durations': [], 'slow': []} for device in devices]
    recent = []
    end = clock() + seconds
    while clock() < end:
        for device, result in zip(devices, results, strict=True):
            began, failed = clock(), None
            try:
                device('groups')
            except CliError as error:
                failed = str(error)[:300]
            took = clock() - began
            result['durations'].append(took)
            if failed or took > WATCHDOG_S:
                now = link_counters(devices[0])
                changed = {name: now[name] - counters.get(name, 0) for name in now if now[name] != counters.get(name, 0)}
                counters = now
                result['slow'].append({'call': len(result['durations']) - 1, 'seconds': round(took, 3), 'error': failed,
                                       'before': [round(value, 3) for value in recent[-4:]], 'counters': changed})
            recent.append(took)
    return results


def summary(result):
    durations = sorted(result['durations'])
    return (f"{result['cli']}: {len(durations)} calls, median {durations[len(durations) // 2]:.3f} s, "
            f"longest {durations[-1]:.3f} s, {len(result['slow'])} failed or took over {WATCHDOG_S:g} s")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cli', action='append', required=True, help='repeat it to compare CLIs')
    ap.add_argument('--endpoint', default='serial://COM3')
    ap.add_argument('--minutes', type=float, default=1)
    ap.add_argument('--report')
    args = ap.parse_args()
    devices = [Device(cli, args.endpoint) for cli in args.cli]
    require_board_access('h723' if devices[0].connect().get('mcu_kind') == 3 else 'esp32s3')
    results = measure(devices, args.minutes * 60)
    for result in results:
        print(summary(result))
        for slow in result['slow']:
            print(' ', json.dumps(slow))
    if args.report:
        Path(args.report).write_text(json.dumps(results, indent=2), encoding='utf-8')


if __name__ == '__main__':
    main()
