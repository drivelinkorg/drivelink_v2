"""The 4 MB flash layout every ESP32-S3 image uses: NVS kept, two aligned app slots."""
import csv
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]


def partitions():
    rows = [row for row in csv.reader((ROOT / 'firmware/targets/esp32s3/partitions.csv').read_text().splitlines())
            if row and not row[0].startswith('#')]
    return {r[0].strip(): (r[1].strip(), r[2].strip(), int(r[3], 0), int(r[4], 0)) for r in rows}


class PartitionTest(unittest.TestCase):
    def test_4mb_layout_preserves_nvs_and_fits_flash(self):
        parts = partitions()
        self.assertEqual(parts, {
            'nvs': ('data', 'nvs', 0x9000, 0x6000),
            'otadata': ('data', 'ota', 0xf000, 0x2000),
            'phy_init': ('data', 'phy', 0x11000, 0x1000),
            'ota_0': ('app', 'ota_0', 0x20000, 0x1f0000),
            'ota_1': ('app', 'ota_1', 0x210000, 0x1f0000),
        })
        end = 0x9000
        for name, (_, _, offset, size) in sorted(parts.items(), key=lambda x: x[1][2]):
            self.assertGreaterEqual(offset, end, name)
            self.assertEqual(offset % (0x10000 if name.startswith('ota_') else 0x1000), 0)
            self.assertEqual(size % (0x10000 if name.startswith('ota_') else 0x1000), 0)
            end = offset + size
        self.assertEqual(end, 4 * 1024 * 1024)

    def test_the_flash_setting_matches_the_table(self):
        defaults = (ROOT / 'firmware/targets/esp32s3/sdkconfig.defaults').read_text().splitlines()
        self.assertIn('CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y', defaults)
        self.assertIn('CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"', defaults)
