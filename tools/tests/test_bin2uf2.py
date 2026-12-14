"""Unit tests for tools/bin2uf2.py."""
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bin2uf2  # noqa: E402


IMAGE_DEF = struct.pack('<5I', 0xFFFFDED3, 0x10210142, 0x000001FF, 0, 0xAB123579)


class Bin2Uf2Test(unittest.TestCase):
    def test_encodes_blocks_with_rp2350_family_and_padding(self):
        payload = bytes(range(256)) + b'\xAA\xBB\xCC'
        uf2 = bin2uf2.bin_to_uf2(payload)
        self.assertEqual(len(uf2), 2 * 512)

        for idx in range(2):
            block = uf2[idx * 512:(idx + 1) * 512]
            m0, m1, flags, addr, psize, bno, total, fam, data, mend = struct.unpack('<8I476sI', block)
            self.assertEqual(m0, bin2uf2.UF2_MAGIC_START0)
            self.assertEqual(m1, bin2uf2.UF2_MAGIC_START1)
            self.assertEqual(flags, bin2uf2.UF2_FLAG_FAMILY_ID_PRESENT)
            self.assertEqual(addr, bin2uf2.DEFAULT_FLASH_BASE + idx * 256)
            self.assertEqual(psize, 256)
            self.assertEqual(bno, idx)
            self.assertEqual(total, 2)
            self.assertEqual(fam, bin2uf2.RP2350_ARM_S_FAMILY_ID)
            self.assertEqual(mend, bin2uf2.UF2_MAGIC_END)
            if idx == 0:
                self.assertEqual(data[:256], payload[:256])
                self.assertEqual(data[256:], b'\x00' * (476 - 256))
            else:
                self.assertEqual(data[:3], b'\xAA\xBB\xCC')
                self.assertEqual(data[3:], b'\x00' * (476 - 3))

    def test_rejects_empty_unaligned_and_missing_image_def(self):
        with self.assertRaises(bin2uf2.Uf2Error):
            bin2uf2.bin_to_uf2(b'')
        with self.assertRaises(bin2uf2.Uf2Error):
            bin2uf2.bin_to_uf2(b'\x00' * 16, base_addr=0x10000004)
        with self.assertRaises(bin2uf2.Uf2Error):
            bin2uf2.bin_to_uf2(b'\x00' * 256, require_rp2350_image_def=True)

        with self.assertRaises(bin2uf2.Uf2Error):
            bin2uf2.bin_to_uf2(IMAGE_DEF[:4] + b'\x00' * 128, require_rp2350_image_def=True)
        with self.assertRaisesRegex(bin2uf2.Uf2Error, 'flash region'):
            bin2uf2.bin_to_uf2(IMAGE_DEF, base_addr=0x10400000, require_rp2350_image_def=True)
        valid = b'\x00' * 64 + IMAGE_DEF + b'\x00' * 128
        uf2 = bin2uf2.bin_to_uf2(valid, require_rp2350_image_def=True)
        self.assertEqual(len(uf2), 512)

    def test_cli_round_trip_and_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            src = root / 'app.bin'
            dst = root / 'out' / 'app.uf2'
            src.write_bytes(IMAGE_DEF + b'\x11' * 60)
            rc = bin2uf2.main([
                '--input', str(src),
                '--output', str(dst),
                '--require-rp2350-image-def',
            ])
            self.assertEqual(rc, 0)
            self.assertTrue(dst.is_file())
            self.assertEqual(dst.stat().st_size, 512)
            bin2uf2.validate_fixture_uf2(dst)
            bad_block = bytearray(dst.read_bytes())
            struct.pack_into('<I', bad_block, 12, 0x10400000)
            dst.write_bytes(bad_block)
            with self.assertRaisesRegex(bin2uf2.Uf2Error, 'block 0'):
                bin2uf2.validate_fixture_uf2(dst)

            src.write_bytes(b'')
            with mock.patch.object(sys, 'stderr', io.StringIO()) as err:
                rc_err = bin2uf2.main(['--input', str(src), '--output', str(dst)])
            self.assertEqual(rc_err, 1)
            self.assertIn('empty', err.getvalue())


if __name__ == '__main__':
    unittest.main()
