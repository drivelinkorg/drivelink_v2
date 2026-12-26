"""Unit tests for host/test/pin_drive_bench.py register decoding and bench helpers."""

import subprocess
import unittest
from unittest.mock import Mock

import pin_drive_bench as pdb


class RegisterDecodeTest(unittest.TestCase):
    def test_stm32_ospeedr_addresses_and_decoding(self):
        self.assertEqual(pdb.pin_code('PB13'), 0x1D)
        self.assertEqual(pdb.pin_code(0x1D), 0x1D)
        self.assertEqual(pdb.stm32_ospeedr_addr('h723', 'PB13'), (0x58020408, 26))
        self.assertEqual(pdb.stm32_ospeedr_addr('h723', 0x1D), (0x58020408, 26))
        self.assertEqual(pdb.stm32_ospeedr_addr('h723', 'PD10'), (0x58020C08, 20))
        self.assertEqual(pdb.stm32_ospeedr_addr('f411', 'PA6'), (0x40020008, 12))
        self.assertEqual(pdb.stm32_ospeedr_addr('f411', 'PB14'), (0x40020408, 28))
        word = (2 << 26) | (3 << 28) | (1 << 24)
        self.assertEqual(pdb.decode_stm32_speed(word, 24), 1)
        self.assertEqual(pdb.decode_stm32_speed(word, 26), 2)
        self.assertEqual(pdb.decode_stm32_speed(word, 28), 3)

    def test_compensation_and_rcc_decoders(self):
        cccsr = pdb.decode_h723_cccsr(0x00000101)
        self.assertEqual((cccsr['en'], cccsr['cs'], cccsr['ready'], cccsr['hslv']), (1, 0, 1, 0))
        rcc = pdb.decode_h723_rcc_cr((1 << 7) | (1 << 8) | (1 << 0) | (1 << 2))
        self.assertEqual((rcc['csion'], rcc['csirdy'], rcc['hsion'], rcc['hsirdy']), (1, 1, 1, 1))
        cmpcr = pdb.decode_f411_cmpcr(0x00000101)
        self.assertEqual((cmpcr['cmp_pd'], cmpcr['ready']), (1, 1))

    def test_s3_iomux_address_and_gpio17_18_swap(self):
        self.assertEqual(pdb.s3_iomux_addr(0), 0x60009004)
        self.assertEqual(pdb.s3_iomux_addr(12), 0x60009034)
        self.assertEqual(pdb.decode_s3_drive(12, 2 << 10), 2)
        self.assertEqual(pdb.decode_s3_drive(12, 1 << 10), 1)
        # GPIO17/18 have bit 0 and bit 1 swapped in FUN_DRV (IDF hal/gpio_ll.h).
        self.assertEqual(pdb.decode_s3_drive(17, 2 << 10), 1)
        self.assertEqual(pdb.decode_s3_drive(17, 1 << 10), 2)
        self.assertEqual(pdb.decode_s3_drive(18, 0 << 10), 0)
        self.assertEqual(pdb.decode_s3_drive(18, 3 << 10), 3)
        self.assertEqual((pdb.s3_default_reg(12), pdb.s3_default_reg(17), pdb.s3_default_reg(19)), (2, 1, 3))

    def test_parsers_and_readers(self):
        sample = 'Reading 32-bit memory content\n  Size          : 4 Bytes\n  Address:      : 0x58020408\n\n0x58020408 : 01050000 \n0x58020C08 : 00000000 \n'
        self.assertEqual(pdb.parse_r32(sample), 0x01050000)
        self.assertEqual(pdb.parse_r32_map(sample), {0x58020408: 0x01050000, 0x58020C08: 0x00000000})
        with self.assertRaises(RuntimeError):
            pdb.parse_r32('no register here')

        runner = Mock(return_value=subprocess.CompletedProcess(['cli'], 0, '0x58020408 : 05000000\n', ''))
        swd = pdb.Stm32SwdReader('h723', 'prog', runner=runner)
        # PB12 (bits 25:24) = 1, PB13 (bits 27:26) = 1 -> single read32 for same port.
        self.assertEqual(swd.read_pins({'cs0': 'PB12', 'sclk': 'PB13'}), {'cs0': 1, 'sclk': 1})
        self.assertEqual(runner.call_count, 1)

        gdb_out = '$1 = 0x00002800\n$2 = 0x00002400\n'
        jtag = pdb.Esp32JtagReader(runner=Mock(return_value=subprocess.CompletedProcess(['jtag'], 0, gdb_out, '')))
        self.assertEqual(jtag.read_pins({'sclk': 12, 'io17': 17}), {'sclk': 2, 'io17': 2})

    def test_expect_regs_reports_mismatch(self):
        pdb.expect_regs({'a': 1, 'b': 0}, {'a': 1, 'b': 0}, 'ok')
        with self.assertRaisesRegex(AssertionError, 'b: got 2'):
            pdb.expect_regs({'a': 1, 'b': 2}, {'a': 1, 'b': 0}, 'mismatch')


if __name__ == '__main__':
    unittest.main()
