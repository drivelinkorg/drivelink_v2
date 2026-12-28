"""Bare-board smoke for the aux masters, with no aux connected: the ESP32-S3 main, or the H723 (M11)."""

import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import sys

from aux_smoke import BLOCKS_ARM, LINK, LINK_DOWN, SERVO, diag_active, wiring
from bench import (Device, confirm, h723_pins, inventory_path, is_serial, is_vdev, main_board_lock, read_bench,
                   wait_until)
from bench.cli import CdcDevice
from bench import layout as saved


SPI, I2C = 0x40, 0x41
OVERLOADED, BUS_FAULT = 2, 3
DIAG_ACTIVE = 2
ARM_INTERLOCK_FLAGS = 2 | 4
LAYOUTS = (
    (SPI, 'spi', True, 500, 0, dict(sclk=12, mosi=11, miso=13, cs0=10, boot0=14, unit=2, clock_hz=1_000_000)),
    (I2C, 'i2c', False, 100, 0x08, dict(sda=4, scl=5, boot0=15, unit=0, clock_hz=400_000)),
)


# The H723 bare case (M11): imu.i2c (model bno055) on the I2C harness pins with no sensor fitted.
IMU = 0x30
INIT_FAILED = 1
BNO055_ADDRESS = 0x28
IMU_MISSING = ((I2C, 'ab_imu_bus'), (IMU, 'ab_imu_missing'))
H723_BARE_PINS = {role: h723_pins.code(pin) for role, pin in h723_pins.AUX_HARNESS.items()}


def h723_layouts(pins):
    """The S3's two layouts on the H723's aux harness pins (multi_controller/D-166, `hwcaps` codes by role): SPI2 and
    I2C1, units from the pins, the node's reset line on `aux_nrst`, no BOOT0."""
    spi_unit = h723_pins.bus_unit('spi', sclk=pins['aux_sclk'], mosi=pins['aux_mosi'], miso=pins['aux_miso'])
    i2c_unit = h723_pins.bus_unit('i2c', sda=pins['aux_sda'], scl=pins['aux_scl'])
    spi = {key: pins[f'aux_{key}'] for key in ('sclk', 'mosi', 'miso', 'cs0')}
    i2c = {key: pins[f'aux_{key}'] for key in ('sda', 'scl')}
    return tuple((type_id, name, realtime, rate, node, dict(params, nrst=pins['aux_nrst']))
                 for type_id, name, realtime, rate, node, params in (
                     (SPI, 'spi', True, 500, 0, dict(spi, unit=spi_unit, clock_hz=1_000_000)),
                     (I2C, 'i2c', False, 100, 0x08, dict(i2c, unit=i2c_unit, clock_hz=400_000))))


def devices(layout):
    type_id, name = layout[:2]
    return ((type_id, f'ab_{name}_bus'), (LINK, f'ab_{name}_node'), (SERVO, f'ab_{name}_servo'))


def assignments(cli, type_id, instance, **params):
    ids = {item['name']: item['id'] for item in cli('items', type_id)}
    return [f'{type_id}:{instance}:{ids[name]}={value}' for name, value in params.items()]


def configure(cli, layout, loop):
    type_id, _, _, rate, node_id, params = layout
    params = dict(params)
    servo_pin = params.pop('servo_pin', 1)
    reset = {'nrst': params.pop('nrst')} if 'nrst' in params else {}
    instances = [(module, cli('add', module, label, loop)['instance']) for module, label in devices(layout)]
    bus, node, servo = (instance for _, instance in instances)
    config = [*assignments(cli, type_id, bus, **params),
              *assignments(cli, LINK, node, bus=wiring(type_id, bus), node_id=node_id, **reset),
              *assignments(cli, SERVO, servo, node=wiring(LINK, node), pwm_pin=servo_pin, unit=0, ledc_timer=0)]
    cli('set', *config)
    # SET batches cannot mix pending module parameters and live loop settings.
    rate_config = f'5:{loop}:1={rate}'
    cli('set', rate_config)
    return instances, bus, node, [*config, rate_config]


def arm_blockers(cli):
    interlocks = {(code['source'], code['code']) for code in cli('codes')
                  if code['flags'] & ARM_INTERLOCK_FLAGS}
    return {(entry['source'], entry['code'], entry['instance']) for entry in cli('diag-entries')
            if entry['state'] & DIAG_ACTIVE and (entry['source'], entry['code']) in interlocks}


def check(cli, layout, loop, group, bus, node):
    type_id, name, _, rate, _, _ = layout
    def budget(active):
        return diag_active(cli, type_id, OVERLOADED, bus) == active
    wait_until(lambda: diag_active(cli, LINK, LINK_DOWN, node), f'{name} LinkDown')
    wait_until(lambda: budget(False), f'{name} initial budget')
    assert not diag_active(cli, type_id, BUS_FAULT, bus), f'{name} BusFault on bare board'

    # The deliberately slow SPI clock and the packed I2C exchange both
    # exceed half of a 500 us period, even before module execution time.
    cli('set', f'5:{loop}:1=2000')
    wait_until(lambda: budget(True), f'{name} BusOverloaded')
    cli('set', f'5:{loop}:1={rate}')
    wait_until(lambda: budget(False), f'{name} BusOverloaded to clear')
    blockers = arm_blockers(cli)
    assert blockers == {(LINK, LINK_DOWN, node)}, (name, 'expected LinkDown as sole ARM blocker', blockers)
    assert cli('arm', code=5)['detail'] == BLOCKS_ARM
    assert cli('status')['arm_state'] == 0

    cli('sub-config', group, loop, max(1, rate // 20), *(f'5:{loop}:{key}' for key in (256, 257, 258, 259)))
    first = cli('sub-stream', group)['typed_values']
    last = cli('sub-stream', group)['typed_values']
    assert last[0] > first[0], (name, first, last)
    print(f'PASS {name}: starts, LinkDown blocks ARM, overload raises and clears', flush=True)
    print(f'{name} loop stats (ticks, overruns, last/max us): {last}', flush=True)
    return last


def imu_missing(cli, loop, i2c):
    """On the bare H723, bus.i2c starts and the IMU fails with no sensor."""
    bus = cli('add', I2C, IMU_MISSING[0][1], loop)['instance']
    instance = cli('add', IMU, IMU_MISSING[1][1], loop)['instance']
    config = [*assignments(cli, I2C, bus, sda=i2c['sda'], scl=i2c['scl'], unit=i2c['unit'], clock_hz=400_000),
              *assignments(cli, IMU, instance, bus=wiring(I2C, bus), address=BNO055_ADDRESS)]
    cli('set', *config)
    cli.reboot()
    states = {(row['type'], row['instance']): row['state'] for row in cli('instances')}
    assert states.get((I2C, bus)) == 0, ('bus.i2c did not start', states)
    assert states.get((IMU, instance)) not in (None, 0), ('imu.i2c started with no sensor', states)
    entry = next((row for row in cli('diag-entries')
                  if (row['source'], row['code'], row['instance']) == (IMU, INIT_FAILED, instance)), None)
    assert entry is not None and entry['count'] > 0, ('expected InitFailed', cli('diag-entries'))
    assert cli('arm', code=5)['detail'] != 0
    assert cli('status')['arm_state'] == 0
    print('PASS bus.i2c running, imu.i2c missing sensor: InitFailed, ARM refused', flush=True)
    return {'bus': bus, 'instance': instance, 'state': states[(IMU, instance)], 'init_failed': entry}


@contextmanager
def isolated(cli, snapshot, recovery_file):
    """Restore the saved layout after one step; keep the recovery record only if restoring fails."""
    try:
        yield
    finally:
        failure = sys.exception()
        try:
            saved.restore(cli, snapshot)
        except Exception as cleanup:
            print(saved.recovery_instruction(saved.RECOVERY_SCRIPT, cli, recovery_file), file=sys.stderr, flush=True)
            if failure is None:
                raise
            saved.note_cleanup(failure, cleanup)
        else:
            if failure is not None:
                recovery_file.unlink()


def run(cli, report, recovery_file, *, observe_stacks=None, pins=None, main='s3'):
    """`pins`: the S3's GPIOs by role, or the H723's pin codes by role (`h723_pins.AUX_ROLES`; the pins of the aux
    harness of multi_controller/D-166 when omitted)."""
    h723 = main == 'h723'
    layouts = LAYOUTS
    if h723:
        layouts = h723_layouts(pins or H723_BARE_PINS)
    elif pins is not None:
        layouts = []
        for type_id, name, realtime, rate, node, defaults in LAYOUTS:
            params = dict(defaults, servo_pin=pins['aux_servo'])
            for key in defaults.keys() & {'sclk', 'mosi', 'miso', 'cs0', 'sda', 'scl', 'boot0'}:
                role = f'aux_{name}_boot0' if key == 'boot0' else f'aux_{key}'
                params[key] = pins[role]
            layouts.append((type_id, name, realtime, rate, node, params))
    info, snapshot = saved.preflight(cli)
    assert not is_vdev(info), 'requires device firmware'
    assert cli('status')['arm_state'] == 0, 'requires an initially disarmed board'
    types = {item['type']: item['name'] for item in cli('types')}
    required = [(SPI, 'bus.spi'), (I2C, 'bus.i2c'), (LINK, 'link.aux'), (SERVO, 'actuator.aux_servo_pwm')]
    if h723:
        required.append((IMU, 'imu.i2c'))
    assert all(types.get(type_id) == name for type_id, name in required), types
    loops = {realtime: next((loop['id'] for loop in info['loops'] if loop['realtime'] == realtime), None)
             for realtime in (True, False)}
    assert None not in loops.values(), 'requires a real-time loop and a non-real-time loop'
    snapshot.temporary = [device for layout in layouts for device in devices(layout)]
    if h723:
        snapshot.temporary += IMU_MISSING
    try:
        saved.save_recovery(recovery_file, snapshot)
    except FileExistsError:
        print(saved.recovery_instruction(saved.RECOVERY_SCRIPT, cli, recovery_file), file=sys.stderr, flush=True)
        raise
    evidence, stacks = {}, {}
    for layout in layouts:
        loop = loops[layout[2]]
        with isolated(cli, snapshot, recovery_file):
            created, bus, node, config = configure(cli, layout, loop)
            expected_refs = [item.split('=', 1)[0] for item in config]
            expected_values = cli('get-pending', *expected_refs)['typed_values']
            cli.reboot()
            states = {(row['type'], row['instance']): row['state'] for row in cli('instances')}
            assert all(states.get(key) == 0 for key in created), states
            assert cli('get', *expected_refs)['typed_values'] == expected_values
            evidence[layout[1]] = check(cli, layout, loop, 0, bus, node)
            if observe_stacks:
                stacks[layout[1]] = observe_stacks(layout[1], [f'core_loop_{i}' for i in loops.values()])
    imu = {}
    if h723:
        i2c = next(params for type_id, *_, params in layouts if type_id == I2C)
        with isolated(cli, snapshot, recovery_file):
            imu['missing_sensor'] = imu_missing(cli, loops[False], i2c)
    recovery_file.unlink()
    if report:
        result = {'firmware': info, 'loop_stats': evidence, 'pass': True}
        if h723:
            result['imu'] = imu
        if observe_stacks:
            result['stacks'] = stacks
        report.write_text(json.dumps(result, indent=2))


def h723_inventory_arg(parser, args):
    """The inventory of --main h723, from --inventory and --board; a usage error unless it names an H723."""
    try:
        bench = read_bench(args.inventory)
        inventory = bench.inventory(args.board)
        if not args.restore:  # part of a recovery, which waits for nothing
            confirm.refresh(bench)
    except (OSError, ValueError) as error:
        parser.error(f'bench inventory: {error}')
    if inventory.main.kind != 'h723':
        parser.error(f'{args.board} is not an H723 board in {inventory.path}')
    return inventory


def s3_inventory(parser, path):
    """The S3's inventory from the bench file at `path`, or from the configured one. None without a file or without an S3
    in it: these scripts take nothing else from it, and no harness is declared then."""
    try:
        if path is None and not inventory_path().exists():
            return None
        bench = read_bench(path)
        confirm.refresh(bench)
        return bench.inventory() if any(board.kind == 'esp32s3' for board in bench.mains.values()) else None
    except (OSError, ValueError) as error:
        parser.error(f'bench inventory: {error}')


def refuse_wired_pins(parser, main, inventory):
    """A usage error while a wired harness has a pin that the bare case drives, whatever was confirmed (hw_tests/D-53)."""
    layouts = h723_layouts(H723_BARE_PINS) if main == 'h723' else LAYOUTS
    pins = {pin for *_, params in layouts for name, pin in params.items() if name not in ('unit', 'clock_hz')}
    if inventory and (reasons := inventory.wired_pin_reasons(pins)):
        parser.error(f'the bare case needs its pins free: {"; ".join(reasons)}')


def main_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cli', type=Path, required=True)
    parser.add_argument('--main', choices=('s3', 'h723'), default='s3',
                        help='the main board; h723 takes its port from the bench inventory')
    parser.add_argument('--inventory', type=Path,
                        help='bench inventory (default: the configured one)')
    parser.add_argument('--board', default='h723', help='the inventory entry of the H723 main')
    parser.add_argument('--endpoint')
    parser.add_argument('--confirm-bare-board', action='store_true',
                        help='Confirm nothing is attached to the aux harness pins (S3: GPIO4–5 and GPIO10–15).')
    parser.add_argument('--report', type=Path)
    parser.add_argument('--recovery-file', type=Path, default=Path('build/aux-bus-bench-recovery.json'),
                        help='New file for the preflight layout and recovery settings.')
    parser.add_argument('--restore', type=Path, help='Restore from a retained recovery record, including in safe mode.')
    args = parser.parse_args(argv)
    if not (args.confirm_bare_board or args.restore):
        parser.error('requires either --confirm-bare-board or --restore')
    if args.main == 'h723':
        if args.endpoint:
            parser.error('--main h723 takes its port from the inventory')
        args.inventory = h723_inventory_arg(parser, args)
    else:
        args.endpoint = args.endpoint or 'serial://COM3'
        if not is_serial(args.endpoint):
            parser.error('requires a serial endpoint')
    if not args.restore:
        refuse_wired_pins(parser, args.main, args.inventory if args.main == 'h723' else s3_inventory(parser, args.inventory))
    return args


def main(argv=None):
    args = main_args(argv)
    h723 = args.main == 'h723'
    cli = (CdcDevice(args.cli, args.inventory.main.protocol, inventory=args.inventory) if h723
           else Device(args.cli, args.endpoint))
    # --restore is part of a recovery by hand (docs/bench.md), so a pending runner record doesn't refuse it.
    with main_board_lock('h723' if h723 else 'esp32s3', allow_pending_recovery=bool(args.restore)):
        if not args.restore:
            run(cli, args.report, args.recovery_file, main=args.main)
            return
        try:
            saved.restore(cli, saved.Snapshot.from_json(json.loads(args.restore.read_text(encoding='utf-8'))),
                          allow_safe_mode=True)
        except Exception:
            print(saved.recovery_instruction(saved.RECOVERY_SCRIPT, cli, args.restore), file=sys.stderr, flush=True)
            raise
        args.restore.unlink()


if __name__ == '__main__':
    main()
