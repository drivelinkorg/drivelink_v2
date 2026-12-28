"""M14 bench: the H723's UART host link through the main S3's CH343 (docs/bench.md "H723 UART host link").

    python host/test/h723_uart_bench.py --confirm-pins [--steps b2,b3,...] [--baseline BIN --candidate BIN]

The WeAct H723's PD8 (USART3 TX) and PD9 (RX) are jumpered to the main S3
devkit's header GPIO43 and GPIO44, so the S3's CH343 port carries the H723's
UART link while the fixture holds the S3's EN low. The inventory declares the
wiring in [boards.h723.uart_link]. The script holds the H723 and S3 board locks
and the fixture lock throughout.

The S3's GPIO43 (U0TXD) and the H723's PD8 (TX) share one net, so the S3 may
run only while the H723 leaves PD8 undriven. Every run therefore starts and
ends on the H723's confirmed USB link: the UART steps switch to the UART
first, and at the end, pass or fail, the script returns the H723 to USB
before it releases the S3's EN. If it cannot, it asks the operator to remove
the PD8/PD9 jumpers before EN is released.

Steps, in order (--steps picks some):
  b2  USB to UART: an unconfirmed switch reverts to USB (LinkReverted); a
      confirmed one, confirmed over the UART, sticks
  b3  over the UART: GET_INFO says uart; time sync idle and with traffic
      (time_smoke.py, >= 95 % pings, the F8 residual)
  b4  every link rate confirms and survives a reboot; an unconfirmed one
      reverts in 30 s; back to 921600
  b5  OTA over the UART (ota_smoke.py with --baseline/--candidate)
  b7  headroom over the UART: every task > 1 KiB free, the heap recorded
  b6  K1 recovery (the operator presses K1 at reset): unconfirmed it returns
      to the UART after 120 s; confirmed on USB, USB becomes the confirmed link
  b8  restore: the confirmed USB link, then (after EN is released, with the
      locks still held) the S3 answers on its port again

--confirm-pins is the operator's statement that the jumpers are fitted as the
inventory says and that the H723 may drive PD8 (the run drives that pin).
The H723 must be unloaded with motor and driver supply off. A JSON report
goes to --out. Exit 0 pass, 1 fail, 2 refused.
"""

import argparse
from contextlib import ExitStack
import datetime
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from bench import as_endpoint, h723_pins, inventory_path, read_bench
from bench.confirm import refresh
from bench.endpoints import LINK_BAUD_RATES
from bench.inventory import PortUnavailable
from bench.stacks import require_free

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / 'host' / 'superbuild' / 'build' / 'windows-mingw'
STEPS = ('b2', 'b3', 'b4', 'b5', 'b7', 'b6', 'b8')
UART_STEPS = ('b3', 'b4', 'b5', 'b7', 'b6')  # need the H723 on its UART link
LINK_RATE = 921600
UART, USB = 'uart', 'usb_cdc'
CORE_SOURCE, LINK_REVERTED = 0x04, 0x000A
TRIAL_PINS_S = 120


class Fail(AssertionError):
    pass


def expect(condition, what, **evidence):
    if not condition:
        raise Fail(what, evidence)


def parse_probe(text):
    """link_probe's TSV: the last value of each key, every OUTCOME in order, and an ERROR line."""
    values, outcomes = {}, []
    for line in text.splitlines():
        key, _, value = line.partition('\t')
        if not value:
            continue
        values[key] = value
        if key == 'OUTCOME':
            outcomes.append(value)
    return values, outcomes


def select_steps(text):
    picked = STEPS if not text else tuple(step.strip().lower() for step in text.split(','))
    unknown = [step for step in picked if step not in STEPS]
    if unknown:
        raise ValueError(f'unknown steps {unknown}; expected some of {", ".join(STEPS)}')
    return tuple(step for step in STEPS if step in picked)


def uart_wiring(path):
    """[boards.h723.uart_link]: the port (or usb_serial) and the pins, as hwcaps codes."""
    data = tomllib.loads(Path(path).read_text(encoding='utf-8'))
    table = data.get('boards', {}).get('h723', {}).get('uart_link')
    if not isinstance(table, dict):
        raise ValueError('the inventory declares no [boards.h723.uart_link]')
    tx, rx = h723_pins.code(table.get('tx', 'PD8')), h723_pins.code(table.get('rx', 'PD9'))
    if (tx, rx) != (h723_pins.code('PD8'), h723_pins.code('PD9')):
        raise ValueError('boards.h723.uart_link: M14 checks the factory UART option, PD8 TX / PD9 RX')
    if not table.get('port') and not table.get('usb_serial'):
        raise ValueError('boards.h723.uart_link: expected port or usb_serial')
    if table.get('hold_main_en', True) is not True:
        raise ValueError('boards.h723.uart_link.hold_main_en: the S3 must be held in reset')
    return table, tx, rx


def child_lock_env(lock, base_env=None):
    """Return a child environment delegating the live H723 bench lock token."""
    from bench.lock import OWNER_ENV
    return {**(os.environ if base_env is None else base_env),
            OWNER_ENV: lock.info.token,
            'DRIVELINK_H723_BENCH_LOCK': str(lock.path)}


class Bench:
    """The two endpoints of one H723 and the tools that drive them."""

    def __init__(self, args, usb_port, uart_port, tx, rx, run=subprocess.run, sleep=time.sleep, env=None):
        self.args, self.tx, self.rx = args, tx, rx
        self.usb_port, self.uart_port = usb_port, uart_port
        self.run, self.sleep, self.env = run, sleep, env
        self.report = {'steps': {}, 'commands': []}
        self._usb_name = None

    def usb(self):
        # The CDC port is absent while the H723 runs its UART link: the name
        # it last had is where it comes back (link_probe --follow).
        try:
            self._usb_name = self.usb_port()
        except PortUnavailable:
            if self._usb_name is None:
                raise
        return as_endpoint(self._usb_name)

    def uart(self):
        return as_endpoint(self.uart_port())

    def _exec(self, argv, timeout):
        started = time.monotonic()
        kwargs = {'capture_output': True, 'text': True, 'timeout': timeout}
        if self.env is not None:
            kwargs['env'] = self.env
        done = self.run([str(part) for part in argv], **kwargs)
        self.report['commands'].append({'argv': [str(part) for part in argv], 'exit': done.returncode,
                                        'seconds': round(time.monotonic() - started, 1),
                                        'stdout': done.stdout[-4000:], 'stderr': done.stderr[-2000:]})
        return done

    def probe(self, endpoint, *command, transport=None, follow=None, baud='auto', window_ms=None,
              timeout=TRIAL_PINS_S + 60):
        argv = [self.args.link_probe, endpoint, '--baud', baud]
        if transport:
            argv += ['--transport', transport]
        if follow:
            argv += ['--follow', follow]
        if window_ms:
            argv += ['--window-ms', window_ms]
        done = self._exec([*argv, *command], timeout)
        values, outcomes = parse_probe(done.stdout)
        expect(done.returncode == 0 and 'ERROR' not in values, 'link_probe ran', argv=argv, stdout=done.stdout)
        return values, outcomes

    def cli(self, endpoint, *command, timeout=60):
        argv = [self.args.cli, '--endpoint', endpoint, '--baud', 'auto', '--json', *command]
        done = self._exec(argv, timeout)
        expect(done.returncode == 0, 'drivelink-cli ' + ' '.join(map(str, command)), stderr=done.stderr[-500:])
        return json.loads(done.stdout.strip().splitlines()[-1])['data']

    def state(self, endpoint, transport, *, trial=False):
        values, _ = self.probe(endpoint, 'state', timeout=60)
        expect(values.get('RUNNING_TRANSPORT') == transport, f'the device runs its {transport} link', state=values)
        expect((values.get('TRIAL', '0') != '0') == trial, 'a trial runs' if trial else 'no trial runs', state=values)
        return values

    def on(self, endpoint, transport):
        """The state when the device answers on `endpoint` with `transport` running, else None."""
        try:
            return self.state(endpoint() if callable(endpoint) else endpoint, transport)
        except (Fail, PortUnavailable):
            return None

    def wait_state(self, endpoint, transport, seconds):
        deadline = time.monotonic() + seconds
        while True:
            try:
                return self.state(endpoint, transport)
            except Fail:
                if time.monotonic() >= deadline:
                    raise
                self.sleep(5)

    def pins(self):
        return (LINK_RATE, self.tx, self.rx)

    def record(self, step, **result):
        self.report['steps'][step] = {'verdict': 'pass', **result}
        print(f'PASS {step}: {json.dumps(result)}', flush=True)


def b2(bench):
    bench.state(bench.usb(), USB)
    _, outcomes = bench.probe(bench.usb(), 'watch', *bench.pins(), transport=UART, follow=bench.uart(),
                              window_ms=20000, timeout=TRIAL_PINS_S + 90)
    expect('Unconfirmed' in outcomes and outcomes[-1] == 'NotReachable', 'the unconfirmed UART trial ran, then left',
           outcomes=outcomes)
    reverted = bench.wait_state(bench.usb(), USB, 60)
    expect(reverted.get('NEXT_TRANSPORT') == USB, 'the change is gone', state=reverted)
    entries = bench.cli(bench.usb(), 'diag-entries')
    expect(any(e['source'] == CORE_SOURCE and e['code'] == LINK_REVERTED for e in entries), 'LinkReverted recorded',
           entries=entries)
    events = bench.cli(bench.usb(), 'events', timeout=30)
    _, confirmed = bench.probe(bench.usb(), 'trial', *bench.pins(), transport=UART, follow=bench.uart())
    expect(confirmed[-1:] == ['Confirmed'], 'the UART trial is confirmed over the UART', outcomes=confirmed)
    bench.state(bench.uart(), UART)
    bench.record('b2', unconfirmed=outcomes, confirmed=confirmed, events=events)


def b3(bench):
    info = bench.cli(bench.uart(), 'info')
    expect(info.get('link_transport') == 1, 'GET_INFO says uart', info=info)
    results = {}
    for name, extra in (('idle', []), ('traffic', ['--traffic'])):
        report = Path(bench.args.out) / f'time-smoke-{name}.json'
        done = bench._exec([sys.executable, ROOT / 'host' / 'test' / 'time_smoke.py', '--cli', bench.args.cli,
                            '--endpoint', bench.uart(), '--report', report, *extra], 900)
        expect(done.returncode == 0, f'time_smoke {name} passes',
               stdout=done.stdout[-1500:], stderr=done.stderr[-1000:])
        results[name] = str(report)
    bench.record('b3', reports=results)


def b4(bench):
    confirmed = []
    for rate in LINK_BAUD_RATES:
        if rate == LINK_RATE:
            continue
        _, outcomes = bench.probe(bench.uart(), 'trial', rate, bench.tx, bench.rx)
        expect(outcomes[-1:] == ['Confirmed'], f'{rate} baud confirms', outcomes=outcomes)
        bench.cli(bench.uart(), 'reboot')
        after = bench.wait_state(bench.uart(), UART, 30)
        expect(after.get('RUNNING', '').split()[0] == str(rate), f'{rate} baud survives a reboot', state=after)
        confirmed.append(rate)
    _, outcomes = bench.probe(bench.uart(), 'trial', LINK_RATE, bench.tx, bench.rx)
    expect(outcomes[-1:] == ['Confirmed'], 'back to 921600', outcomes=outcomes)
    _, watched = bench.probe(bench.uart(), 'watch', 115200, bench.tx, bench.rx)
    expect(watched[-1:] == ['Reverted'], 'an unconfirmed rate reverts', outcomes=watched)
    after = bench.state(bench.uart(), UART)
    expect(after.get('RUNNING', '').split()[0] == str(LINK_RATE), 'the confirmed rate runs again', state=after)
    bench.record('b4', confirmed=confirmed, reverted=watched)


def b5(bench):
    if not (bench.args.baseline and bench.args.candidate):
        raise Fail('b5 needs --baseline and --candidate', {})
    done = bench._exec([sys.executable, ROOT / 'host' / 'test' / 'ota_smoke.py', '--cli', bench.args.cli,
                        '--endpoint', bench.uart(), '--baseline', bench.args.baseline,
                        '--candidate', bench.args.candidate], 1800)
    expect(done.returncode == 0, 'ota_smoke over the UART passes',
           stdout=done.stdout[-2000:], stderr=done.stderr[-1000:])
    bench.state(bench.uart(), UART)
    bench.record('b5', output=done.stdout[-600:])


def b7(bench):
    tasks = bench.cli(bench.uart(), 'task-stats')
    heap = bench.cli(bench.uart(), 'heap-stats')
    stacks = {task['name']: task['free_bytes'] for task in tasks}
    try:
        require_free(stacks, stacks.keys())
    except AssertionError as error:
        raise Fail('task stack high-water gate', {'error': str(error), 'stacks': stacks, 'heap': heap}) from error
    bench.record('b7', stacks=stacks, heap=heap)


def b6(bench):
    bench.state(bench.uart(), UART)
    input('Hold K1, press and release RESET, then release K1 within 1.5 s (the LED blinks at 2 Hz). Enter: ')
    bench.state(bench.usb(), USB, trial=True)
    returned = bench.wait_state(bench.uart(), UART, TRIAL_PINS_S + 40)
    input('Again: hold K1, press and release RESET, release K1 within 1.5 s. Enter: ')
    bench.state(bench.usb(), USB, trial=True)
    values, _ = bench.probe(bench.usb(), 'confirm', timeout=60)
    expect(values.get('CONFIRM') == 'Confirmed', 'the recovery trial is confirmed on USB', probe=values)
    kept = bench.state(bench.usb(), USB)
    expect(kept.get('NEXT_TRANSPORT') == USB, 'USB is the confirmed link', state=kept)
    bench.record('b6', returned=returned, confirmed=kept)


def to_uart(bench):
    """From the confirmed USB link to a confirmed UART link (the start of the UART steps)."""
    if bench.on(bench.usb, USB) is None:
        bench.state(bench.uart(), UART)  # already there
        return
    _, outcomes = bench.probe(bench.usb(), 'trial', *bench.pins(), transport=UART, follow=bench.uart())
    expect(outcomes[-1:] == ['Confirmed'], 'the UART link is confirmed over the UART', outcomes=outcomes)
    bench.state(bench.uart(), UART)


def to_usb(bench):
    """Back to the confirmed USB link, so PD8 is left undriven."""
    state = bench.on(bench.usb, USB)
    if state is not None and state.get('NEXT_TRANSPORT') == USB:
        return
    if state is None:
        _, outcomes = bench.probe(bench.uart(), 'trial', *bench.pins(), transport=USB, follow=bench.usb())
        expect(outcomes[-1:] == ['Confirmed'], 'back on the confirmed USB link', outcomes=outcomes)
    state = bench.state(bench.usb(), USB)
    expect(state.get('NEXT_TRANSPORT') == USB, 'USB is the confirmed link', state=state)


def park(bench, ask=input):
    """End of a run, EN still held: the H723 back on USB, or the jumpers off. True if parked on USB."""
    try:
        to_usb(bench)
        return True
    except Exception as error:  # whatever failed, PD8 may still be driven
        print(f'h723_uart_bench: the H723 may still drive PD8 ({error!r})', file=sys.stderr)
        bench.report['park_failure'] = repr(error)
    try:
        ask('The H723 could not be returned to USB and may drive PD8 onto the S3 GPIO43 net. '
            'Remove the PD8/PD9 jumpers before the S3 EN is released. Enter once they are off: ')
        bench.report['jumpers_removed'] = True
    except EOFError:
        # No operator to ask: EN is released all the same when the fixture closes.
        print('h723_uart_bench: no operator answered; remove the PD8/PD9 jumpers now', file=sys.stderr)
        bench.report['jumpers_removed'] = False
    return False


def b8(bench):
    to_usb(bench)
    bench.record('b8', h723=USB)


def s3_after_release(bench, endpoint, device_id, seconds=30):
    deadline = time.monotonic() + seconds
    while True:
        try:
            info = bench.cli(endpoint, 'info', timeout=20)
            expect(str(info.get('device_id', '')).lower() == device_id, 'the S3 answers on its port', info=info)
            return info['device_id']
        except Fail:
            if time.monotonic() >= deadline:
                raise
            bench.sleep(2)


RUNS = {'b2': b2, 'b3': b3, 'b4': b4, 'b5': b5, 'b7': b7, 'b6': b6, 'b8': b8}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--inventory', help='bench inventory (default: the configured one)')
    parser.add_argument('--steps', default='')
    parser.add_argument('--cli', default=BUILD / 'cli' / 'drivelink-cli.exe')
    parser.add_argument('--link-probe', default=BUILD / 'test' / 'link_probe.exe')
    parser.add_argument('--baseline')
    parser.add_argument('--candidate')
    parser.add_argument('--out', default=Path('C:/hil/state') / f'm14-bench-{datetime.date.today():%Y%m%d}')
    parser.add_argument('--confirm-pins', action='store_true')
    args = parser.parse_args(argv)
    try:
        steps = select_steps(args.steps)
        args.inventory = inventory_path(args.inventory)
        table, tx, rx = uart_wiring(args.inventory)
    except ValueError as error:
        print(f'h723_uart_bench: {error}', file=sys.stderr)
        return 2
    if not args.confirm_pins:
        print('h723_uart_bench: --confirm-pins: the jumpers are fitted and the H723 may drive PD8', file=sys.stderr)
        return 2
    from bench import BenchLock, PortSpec, ResetAction, open_fixture_for_reset
    from bench.lock import board_lock_path
    bench_file = read_bench(args.inventory)
    refresh(bench_file)
    h723, main_inventory = bench_file.inventory('h723'), bench_file.inventory()
    uart_spec = PortSpec(role='h723-uart', usb_serial=table.get('usb_serial'), port=table.get('port'))
    Path(args.out).mkdir(parents=True, exist_ok=True)
    bench = Bench(args, h723.main.protocol.resolve, uart_spec.resolve, tx, rx)
    verdict = 0

    def failed(failure):
        nonlocal verdict
        print(f'FAIL {failure!r}', file=sys.stderr)
        bench.report.setdefault('failure', repr(failure))
        verdict = 1

    with ExitStack() as stack:
        h723_lock = stack.enter_context(BenchLock(board_lock_path('h723'), command='h723_uart_bench'))
        fixture = stack.enter_context(open_fixture_for_reset(main_inventory, 'main'))
        bench.env = child_lock_env(h723_lock)
        try:
            held = fixture.reset_target(fixture._reset_target_id, ResetAction.HOLD_RESET)
            expect(held.en_low, 'the fixture holds the S3 EN low')
            if 'b2' not in steps and any(step in UART_STEPS for step in steps):
                to_uart(bench)
            for step in steps:
                RUNS[step](bench)
        except Exception as failure:  # any failure still ends in park() and a report
            failed(failure)
        finally:
            # Leaving the stack releases EN, so first make PD8 safe for it.
            if not park(bench):
                failed(Fail('the H723 did not return to USB', {}))
        if verdict == 0 and 'b8' in steps:
            # EN released with the locks still held: the S3 boots and answers
            # on its CH343 port again.
            try:
                fixture.reset_target(fixture._reset_target_id, ResetAction.RELEASE)
                s3 = s3_after_release(bench, as_endpoint(uart_spec.resolve()), main_inventory.main.device_id)
                bench.report['steps']['b8']['s3'] = s3
            except Exception as failure:
                failed(failure)
        bench.env = None
    (Path(args.out) / 'h723-uart-bench.json').write_text(json.dumps(bench.report, indent=2), encoding='utf-8')
    print(('PASS' if verdict == 0 else 'FAIL') + f' report {Path(args.out) / "h723-uart-bench.json"}', flush=True)
    return verdict


if __name__ == '__main__':
    sys.exit(main())
