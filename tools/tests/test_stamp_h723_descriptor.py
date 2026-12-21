"""Hardware-free checks of the STM32 app descriptor stamper (multi_controller/D-116, aux_controller/D-30)."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import stamp_h723_descriptor as stamper

ROOT = Path(__file__).resolve().parents[2]
ELF = b'\x7fELF' + bytes(range(60))


def placeholder(version=b'0.5.0+gabc1234', mcu=3, board=4, fmt=2, image_name=b'stm32h723'):
    desc = stamper.MAGIC + bytes([fmt, mcu]) + struct.pack('<HI', board, 0x12345678)
    return desc + version.ljust(32, b'\0') + bytes(40) + image_name.ljust(16, b'\0')


def image(desc=None, at=0x2CC):
    vectors = bytes(range(256)) * 3
    return vectors[:at] + (desc if desc is not None else placeholder()) + b'\xAA' * 64


class StampTest(unittest.TestCase):
    def test_fills_build_id_and_elf_sha(self):
        stamped = stamper.stamp(image(), ELF)
        digest = hashlib.sha256(ELF).digest()
        desc = stamped[0x2CC:0x2CC + 104]
        self.assertEqual(desc[48:56], digest[:8])
        self.assertEqual(desc[56:88], digest)
        self.assertEqual(desc[88:104], b'stm32h723'.ljust(16, b'\0'))
        self.assertEqual(stamped[:0x2CC + 48], image()[:0x2CC + 48])
        self.assertEqual(stamped[0x2CC + 88:], image()[0x2CC + 88:])

    def test_restamping_the_same_elf_is_idempotent(self):
        once = stamper.stamp(image(), ELF)
        self.assertEqual(stamper.stamp(once, ELF), once)

    def test_a_different_elf_is_refused(self):
        once = stamper.stamp(image(), ELF)
        with self.assertRaisesRegex(ValueError, 'different ELF'):
            stamper.stamp(once, ELF + b'x')

    def test_descriptor_must_fit_in_the_scan_window(self):
        last_offset = stamper.SCAN - stamper.SIZE
        stamper.stamp(bytes(last_offset) + placeholder(), ELF)
        with self.assertRaisesRegex(ValueError, 'first 4 KB'):
            stamper.stamp(bytes(last_offset + 1) + placeholder(), ELF)

    def test_refuses_bad_images(self):
        cases = {
            'missing': image(desc=b''),
            'duplicate': image() + placeholder(),
            'past 4 KB': bytes(4096) + placeholder(),
            'wrong MCU': image(placeholder(mcu=2)),
            'no board': image(placeholder(board=0)),
            'no version': image(placeholder(version=b'')),
            'unterminated version': image(placeholder(version=b'x' * 32)),
            'format 1': image(placeholder(fmt=1)[:88]),
            'no image name': image(placeholder(image_name=b'')),
            'other image name': image(placeholder(image_name=b'esp32s3')),
            'truncated': image()[:0x2CC + 60],
        }
        for name, data in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                stamper.stamp(data, ELF)
        with self.assertRaisesRegex(ValueError, 'ELF'):
            stamper.stamp(image(), b'not an elf')

    def test_command_line_rewrites_the_binary(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_path, elf_path = Path(tmp, 'app.bin'), Path(tmp, 'app.elf')
            bin_path.write_bytes(image())
            elf_path.write_bytes(ELF)
            subprocess.run([sys.executable, str(ROOT / 'tools/stamp_h723_descriptor.py'), str(bin_path),
                            str(elf_path)], check=True)
            self.assertEqual(bin_path.read_bytes(), stamper.stamp(image(), ELF))
            result = subprocess.run([sys.executable, str(ROOT / 'tools/stamp_h723_descriptor.py'), str(bin_path)],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('stamp_h723_descriptor', result.stderr)

    def test_an_aux_f411_image_names_its_mcu_and_image(self):
        f411 = image(placeholder(mcu=2, image_name=b'f411_i2c'))
        stamped = stamper.stamp(f411, ELF, stamper.STM32F411, b'f411_i2c')
        self.assertEqual(stamped[0x2CC + 56:0x2CC + 88], hashlib.sha256(ELF).digest())
        with self.assertRaisesRegex(ValueError, 'MCU kind 2'):
            stamper.stamp(image(), ELF, stamper.STM32F411, b'stm32h723')
        with self.assertRaisesRegex(ValueError, 'f411_spi image name'):
            stamper.stamp(f411, ELF, stamper.STM32F411, b'f411_spi')
        with tempfile.TemporaryDirectory() as tmp:
            bin_path, elf_path = Path(tmp, 'app.bin'), Path(tmp, 'app.elf')
            bin_path.write_bytes(f411)
            elf_path.write_bytes(ELF)
            tool = str(ROOT / 'tools/stamp_h723_descriptor.py')
            subprocess.run([sys.executable, tool, '--mcu', 'stm32f411', '--image', 'f411_i2c', str(bin_path),
                            str(elf_path)], check=True)
            self.assertEqual(bin_path.read_bytes(), stamped)
            missing = subprocess.run([sys.executable, tool, '--mcu', 'stm32f411', str(bin_path), str(elf_path)],
                                     capture_output=True, text=True)
            self.assertNotEqual(missing.returncode, 0)
            self.assertIn('--image', missing.stderr)


if __name__ == '__main__':
    unittest.main()
