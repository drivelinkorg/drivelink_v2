"""Hardware-free checks of the ESP32-S3 app descriptor stamper (format 2)."""
import hashlib
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import stamp_app_descriptor as stamper  # noqa: E402

VERSION = b'0.6.0+gabc1234'
ELF = bytes(range(1, 33))


def unstamped(image_name=b'esp32s3-r8-xip', fmt=2, data_bytes=1024):
    """An unsigned one-segment ESP image with the build's placeholder in place."""
    end = (32 + data_bytes + 16) & ~15
    data = bytearray(end + 32)
    data[0], data[1], data[12], data[23] = 0xe9, 1, 9, 1
    struct.pack_into('<II', data, 24, 0x3c000020, data_bytes)
    struct.pack_into('<I', data, 32, 0xabcd5432)
    data[48:48 + len(VERSION)] = VERSION
    data[176:208] = ELF
    data[288:298] = stamper.MAGIC + bytes((fmt, 1))
    struct.pack_into('<HI', data, 298, 1, 0xBAD5DBE9)
    data[376:392] = image_name.ljust(16, b'\0')[:16]
    checksum = 0xef
    for byte in data[32:32 + data_bytes]:
        checksum ^= byte
    data[end - 1] = checksum
    data[end:] = hashlib.sha256(data[:end]).digest()
    return bytes(data)


class StampTest(unittest.TestCase):
    def test_fills_version_and_elf_fields_and_keeps_the_image_name(self):
        image = unstamped()
        stamped = stamper.stamp(image)
        desc = stamped[288:288 + stamper.SIZE]
        self.assertEqual(stamper.SIZE, 104)
        self.assertEqual(desc[16:48], VERSION.ljust(32, b'\0'))
        self.assertEqual(desc[48:56], ELF[:8])
        self.assertEqual(desc[56:88], ELF)
        self.assertEqual(desc[88:104], b'esp32s3-r8-xip\0\0')
        self.assertEqual(stamper.image_name(desc[stamper.IMAGE]), 'esp32s3-r8-xip')
        end = len(stamped) - 32
        self.assertEqual(hashlib.sha256(stamped[:end]).digest(), stamped[end:])
        self.assertEqual(stamper.stamp(stamped), stamped)

    def test_refuses_a_placeholder_without_a_valid_image_name_or_in_format_1(self):
        for name, data in {'format 1': unstamped(fmt=1), 'no name': unstamped(image_name=b''),
                           'space': unstamped(image_name=b'esp32s3 xip'),
                           'gap': unstamped(image_name=b'ab\0cd')}.items():
            with self.subTest(name), self.assertRaisesRegex(ValueError, 'placeholder'):
                stamper.stamp(data)

    def test_image_name_reads_the_padded_field(self):
        self.assertEqual(stamper.image_name(b'stm32h723'.ljust(16, b'\0')), 'stm32h723')
        self.assertEqual(stamper.image_name(b'0123456789abcdef'), '0123456789abcdef')
        self.assertIsNone(stamper.image_name(bytes(16)))


if __name__ == '__main__':
    unittest.main()
