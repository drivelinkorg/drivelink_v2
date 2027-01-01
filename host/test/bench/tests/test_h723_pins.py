"""Tests for bench.h723_pins: pin codes, timer lookups, and the WeAct table against the vendor data."""
from pathlib import Path
import re
import sys
import unittest

from bench import h723_pins

ROOT = Path(__file__).resolve().parents[4]


def vendor_mcu():
    """The H723's definition as text (the bench library needs no PyYAML) and vendor_pins(encoder_timers)."""
    sys.path.insert(0, str(ROOT / 'tools'))
    try:
        from hwcaps.stm32_xml import parse_stm32_mcu
    finally:
        sys.path.pop(0)
    mcu = (ROOT / 'hwcaps/defs/mcus/stm32h723vgtx.yaml').read_text(encoding='utf-8')
    mcu_xml = re.search(r'^mcu_xml: (\S+)$', mcu, re.M)[1]
    return mcu, lambda encoder_timers: parse_stm32_mcu(ROOT / 'vendor', mcu_xml, encoder_timers)


class H723PinsTest(unittest.TestCase):
    def test_codes(self):
        self.assertEqual(h723_pins.code('PA0'), 0x00)
        self.assertEqual(h723_pins.code('PE9'), 0x49)
        self.assertEqual(h723_pins.code('PB15'), 0x1F)
        self.assertEqual(h723_pins.name(0x49), 'PE9')
        for bad in ('PA16', 'PZ1', 'GPIO4', 'pa0'):
            with self.assertRaises(ValueError):
                h723_pins.code(bad)

    def test_timer_lookups(self):
        self.assertEqual(h723_pins.pwm_timer('PB0'), 3)
        self.assertEqual(h723_pins.pwm_timer(h723_pins.code('PE9')), 1)
        # PA0 reaches TIM2 and the reserved TIM5: only TIM2 counts.
        self.assertEqual(h723_pins.pwm_timer('PA0'), 2)
        self.assertEqual(h723_pins.timer_for('PA3', preferred=15), 15)
        self.assertEqual(h723_pins.timer_for('PD14'), 4)
        self.assertEqual(h723_pins.encoder_timer('PE9', 'PA9'), 1)
        with self.assertRaises(ValueError):
            h723_pins.timer_for('PA3', preferred=3)
        self.assertIn((5, 3), h723_pins.timers('PA2', reserved=True))
        self.assertEqual(h723_pins.encoder_timer('PA0', 'PA1'), 2)
        self.assertEqual(h723_pins.encoder_timer('PA1', 'PA0'), 2)
        with self.assertRaises(ValueError):
            h723_pins.pwm_timer('PA2')  # TIM2 and TIM15
        with self.assertRaises(ValueError):
            h723_pins.pwm_timer('PC0')  # no timer
        with self.assertRaises(ValueError):
            h723_pins.encoder_timer('PB0', 'PB1')  # TIM3 CH3/CH4 are no encoder channels

    def test_table_matches_vendor_pin_data(self):
        mcu, vendor_pins = vendor_mcu()
        board = (ROOT / 'hwcaps/defs/boards/weact_mini_stm32h723.yaml').read_text(encoding='utf-8')
        encoder_timers = {int(n) for n in re.search(r'^encoder_timers: \[([^\]]*)\]', mcu, re.M)[1].split(',')}
        self.assertEqual(encoder_timers, h723_pins.ENCODER_TIMERS)
        reserved = {int(n) for n in re.findall(r'\{peripheral: timer, unit: (\d+)', board)}
        self.assertEqual(reserved, set(h723_pins.RESERVED_TIMERS))
        pins_block = board[board.index('\npins:\n'):]
        used = set(re.findall(r'^  (P[A-K]\d+):', pins_block, re.M))
        wired = set(re.findall(r'^  (P[A-K]\d+): \{flags: \[(?:reserved|board_used)\]', pins_block, re.M))
        self.assertEqual(wired, set(h723_pins.BOARD_PINS))
        for flash_pins in re.findall(r'^external_flash:\n(?:  - .*\n)+', board, re.M):
            used |= set(re.findall(r'P[A-K]\d+', flash_pins))
        self.assertIn('PE3', used)   # the LED
        self.assertIn('PD11', used)  # the OCTOSPI flash
        expected = {}
        for pin in vendor_pins(encoder_timers):
            if pin['name'] in used:
                continue
            channels = sorted({(af['unit'], af['channel']) for af in pin['alt_funcs'] if af['peripheral'] == 'timer'})
            if channels:
                expected[pin['name']] = tuple(channels)
        self.assertEqual({k: tuple(sorted(v)) for k, v in h723_pins.TIMER_PINS.items()}, expected)

    def test_bus_pins_match_vendor_pin_data(self):
        mcu, vendor_pins = vendor_mcu()
        vendor = {pin['name']: tuple(sorted((af['peripheral'], af['unit'], af['fn']) for af in pin['alt_funcs']
                                            if af['peripheral'] in ('spi', 'i2c')))
                  for pin in vendor_pins(h723_pins.ENCODER_TIMERS)}
        for pin, functions in h723_pins.BUS_PINS.items():
            self.assertEqual(tuple(sorted(functions)), vendor[pin], pin)
        # The harness pins: CS0 and NRST are GPIO, none of them the board's own but the camera pair.
        harness = set(h723_pins.AUX_HARNESS.values())
        self.assertEqual(set(h723_pins.AUX_HARNESS), set(h723_pins.AUX_ROLES) - {'aux_boot0'})
        self.assertEqual(harness & h723_pins.BOARD_PINS, h723_pins.CAMERA_I2C_PINS)
        self.assertLessEqual(h723_pins.CAMERA_I2C_PINS, h723_pins.BOARD_PINS)
        self.assertLessEqual(h723_pins.TFT_SPI_PINS, h723_pins.BOARD_PINS)
        # hw_tests/D-80: outside the board's pins and the aux harness, only the measured harness's `dir`
        # reaches an SPI MISO.
        free = {pin for pin, functions in vendor.items() if any(fn == 'spi_miso' and unit != 6 for _, unit, fn in functions)
                and re.fullmatch('P[A-E][0-9]+', pin)} - h723_pins.BOARD_PINS - harness
        self.assertEqual(free, {'PC2'})

    def test_bus_units(self):
        pins = h723_pins.AUX_HARNESS
        self.assertEqual(h723_pins.bus_unit('spi', sclk=pins['aux_sclk'], mosi=pins['aux_mosi'],
                                            miso=pins['aux_miso']), 2)
        # PB8/PB9 reach I2C1 and I2C4: the lowest, I2C1 (multi_controller/D-166).
        self.assertEqual(h723_pins.bus_unit('i2c', sda='PB9', scl=h723_pins.code('PB8')), 1)
        # The bare bus cases (hw_tests/D-80).
        self.assertEqual(h723_pins.bus_unit('spi', sclk='PE12', miso='PE13', mosi='PE14'), 4)
        self.assertEqual(h723_pins.bus_unit('i2c', sda='PB11', scl='PB10'), 2)
        with self.assertRaises(ValueError):
            h723_pins.bus_unit('i2c', sda='PB8', scl='PB9')  # swapped
        with self.assertRaises(ValueError):
            h723_pins.bus_unit('spi', sclk='PA0')  # not a harness bus pin

    def test_module_pins_reach_one_unit_whatever_their_order(self):
        def named(type_name, params, *free):
            pins = h723_pins.module_pins(type_name, params, [h723_pins.code(pin) for pin in free])
            return pins and ({param: h723_pins.name(pin) for param, pin in pins.items()},
                             h723_pins.module_unit(type_name, pins))

        spi = ('sclk', 'mosi', 'miso', 'cs0', 'cs1')
        self.assertEqual(named('bus.spi', spi, 'PC3', 'PE14', 'PE13', 'PE12'),
                         (dict(sclk='PE12', mosi='PE14', miso='PE13', cs0='PC3'), 4))
        self.assertIsNone(named('bus.spi', spi, 'PC3', 'PE14', 'PE13', 'PB10'))  # SPI4 without its clock
        self.assertEqual(named('bus.i2c', ('sda', 'scl', 'boot0'), 'PB10', 'PB11'), (dict(sda='PB11', scl='PB10'), 2))
        # PA2 reaches two free timers, so its unit would be a guess; PC0 reaches none.
        self.assertEqual(named('actuator.pwm_dir', ('pwm_pin', 'dir_pin'), 'PC0', 'PA2', 'PB0'),
                         (dict(pwm_pin='PB0', dir_pin='PC0'), 3))
        self.assertEqual(named('actuator.servo_pwm', ('pwm_pin',), 'PA10'), (dict(pwm_pin='PA10'), 1))
        self.assertEqual(named('feedback.quadrature', ('pin_a', 'pin_b'), 'PB0', 'PA0', 'PB1', 'PA1'),
                         (dict(pin_a='PA0', pin_b='PA1'), 2))
        self.assertIsNone(named('feedback.quadrature', ('pin_a', 'pin_b'), 'PA0', 'PA5'))  # both are CH1
        self.assertIsNone(named('actuator.servo_pwm', ('pwm_pin',)))


if __name__ == '__main__':
    unittest.main()
