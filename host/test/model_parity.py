"""The same expected values for vdev's models and for the bare boards (simulation SIM7), so that a model that
repeats a mistake of ours shows. The HIL suite runs it (hil/test_model_parity.py).

Each value is worked out from the driver's rule named beside it, never copied from vdev's output. Where a board
disagrees, the board is right: correct the model and this table."""
from bench import is_vdev, preflight, preserve_layout, wait_until
from imu_smoke import DEFAULT_ADDRESS, IMU, I2C, INIT_FAILED, boot_records
from aux_bus_bench import SPI
from aux_smoke import assignments, wiring
from motor_smoke import QUAD, VDEV_LOOP_HZ, set_rates

ACTUAL_CLOCK = 256  # bus.spi signal
GLITCH_CAPPED = 3  # feedback.quadrature diag code
GLITCH_NS = 10_000
BOOTS = 3  # to see the records of a boot, which can leave before the link is up
EXPECTED = {
    'esp32s3': dict(
        # ESP-IDF v5.5.2 divides 80 MHz by a whole number, here 80, 27, 11 and 8, takes the nearest rate
        # (spi_ll_master_cal_clock) and reports whole kHz (spi_device_get_actual_freq).
        spi_clock={1_000_000: 1_000_000, 3_000_000: 2_962_000, 7_000_000: 7_272_000, 10_000_000: 10_000_000},
        # A PCNT glitch filter reaches 1023 cycles of 80 MHz, 12.8 us: longer than asked.
        glitch_applied_ns=None,
        # i2c_master_transmit_receive() gives ESP_ERR_INVALID_STATE for an address that nobody answers.
        no_answer=0x103),
    'h723': dict(
        # 80 MHz over a power of two, not above the asked rate: 128, 32, 16 and 8 (stm32_spi::spiDivider).
        spi_clock={1_000_000: 625_000, 3_000_000: 2_500_000, 7_000_000: 5_000_000, 10_000_000: 10_000_000},
        # 8 samples at a 32nd of the clock divided by 4 always reject (8 - 1) * 32 * 4 counts of 240 MHz (RM0468,
        # TIMx_CCMR1 IC1F and TIMx_CR1 CKD; stm32_tim::inputFilterFor).
        glitch_applied_ns=3_733,
        # stm32_i2c's kErrIo, which it gives for a NACK.
        no_answer=-5),
}
# InitFailed's stage where each model reads the sensor's identity, its first transfer (docs/protocol/imu.md).
STAGE = {'bno055': 3, 'mpu6050': 5}


def expected_values(board):
    """What `measure` finds on `board`."""
    row = EXPECTED[board.kind]
    applied = row['glitch_applied_ns']
    return {'spi_clock': row['spi_clock'], 'glitch_capped': applied is not None,
            'glitch': applied and {'asked': GLITCH_NS, 'applied': applied},
            **{model: {'stage': stage, 'error': row['no_answer']} for model, stage in STAGE.items()}}


def measure(cli, board, pins, *, unplug=None):
    """The values of a bare `board`. `pins` by role. `unplug(unit, address)` takes a simulated sensor away. None for
    what only a record of the boot shows, if it didn't reach the host."""
    capped, records = failed_starts(cli, board, pins, unplug)
    return {'spi_clock': spi_clocks(cli, board, pins, EXPECTED[board.kind]['spi_clock']), 'glitch_capped': capped, **records}


def spi_clocks(cli, board, pins, rates):
    """bus.spi's actual_clock_hz for each clock_hz, with one chip select and nothing on it."""
    lines = {name: pins[f'aux_{name}'] for name in ('sclk', 'mosi', 'miso', 'cs0')}
    lines['unit'] = board.module_units('bus.spi', lines)['unit']
    info, snapshot = preflight(cli)
    snapshot.temporary = [(SPI, 'parity_spi')]
    measured = {}
    with preserve_layout(cli, info, snapshot):
        bus = cli('add', SPI, 'parity_spi', 0)['instance']
        cli('set', *assignments(cli, SPI, bus, **lines))
        set_rates(cli, info, VDEV_LOOP_HZ if is_vdev(info) else 1000)
        for rate in rates:
            cli('set', *assignments(cli, SPI, bus, clock_hz=rate))
            cli.reboot()
            started = {(row['type'], row['instance']): row['state'] for row in cli('instances')}
            assert started[SPI, bus] == 0, (rate, started)
            cli('sub-config', 0, 0, 1, f'{SPI}:{bus}:{ACTUAL_CLOCK}')
            measured[rate] = cli('sub-stream', 0)['typed_values'][0]
    return measured


def failed_starts(cli, board, pins, unplug):
    """An encoder with a filter longer than a timer has, and both IMU models with no sensor. Returns whether the
    filter was capped, and what the records of the boot say of each, None for one that never reached the host."""
    lines = {name: pins[f'aux_{name}'] for name in ('sda', 'scl')}
    unit = board.module_units('bus.i2c', lines)['unit']
    encoder = {'pin_a': pins['enc_a'], 'pin_b': pins['enc_b']}
    info, snapshot = preflight(cli)
    sensor_loop = next(loop['id'] for loop in info['loops'] if not loop['realtime'])
    snapshot.temporary = [(QUAD, 'parity_enc'), (I2C, 'parity_i2c'), *((IMU, f'parity_{model}') for model in STAGE)]
    with preserve_layout(cli, info, snapshot):
        quad, bus, *imus = [cli('add', type_, label, 0 if type_ == QUAD else sensor_loop)['instance']
                            for type_, label in snapshot.temporary]
        cli('set', *assignments(cli, QUAD, quad, **encoder, glitch_ns=GLITCH_NS,
                                unit=board.module_units('feedback.quadrature', encoder)['unit']),
            *assignments(cli, I2C, bus, **lines, unit=unit))
        for model, imu in zip(STAGE, imus, strict=True):
            address = DEFAULT_ADDRESS[model]
            cli('set', *assignments(cli, IMU, imu, bus=wiring(I2C, bus), model=model, address=address))
            if unplug:
                unplug(unit, address)
        set_rates(cli, info, VDEV_LOOP_HZ if is_vdev(info) else 1000)
        cli('save')
        baud = cli.link_baud()
        subjects = {(IMU, imu, INIT_FAILED): model for model, imu in zip(STAGE, imus, strict=True)}
        subjects[QUAD, quad, GLITCH_CAPPED] = 'glitch'
        records = dict.fromkeys((*STAGE, 'glitch'))

        def failures():
            found = {(row['source'], row['instance'], row['code']) for row in cli('diag-entries')}
            return found if all((IMU, imu, INIT_FAILED) in found for imu in imus) else None

        for _ in range(BOOTS):
            cli('reboot')
            for record in boot_records(cli, baud=baud):
                subject = subjects.get((record['source'], record['instance'], record['code']))
                if subject == 'glitch':
                    records[subject] = {'asked': record['arg0'], 'applied': record['arg1']}
                elif subject:
                    records[subject] = {'stage': record['arg0'], 'error': record['error']}
            cli.connect()
            entries = wait_until(failures, 'InitFailed of both IMU models')
            capped = (QUAD, quad, GLITCH_CAPPED) in entries
            if all(value is not None for subject, value in records.items() if capped or subject != 'glitch'):
                break
    return capped, records
