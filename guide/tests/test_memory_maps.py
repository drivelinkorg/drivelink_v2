"""The handbook's memory maps against the tables the firmware builds use."""
import csv
import json
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
UNITS = {'KiB': 1024, 'MiB': 1024 * 1024}


def drawn(diagram):
    """`{region: (offset, bytes)}` of every region in a map."""
    source = (ROOT / f'guide/src/components/diagrams/{diagram}.astro').read_text(encoding='utf-8')
    rows = re.findall(r'^(\w+) (0x\w+) (\d+)([KM]iB) ', source, re.MULTILINE)
    return {name: (int(offset, 16), int(size) * UNITS[unit]) for name, offset, size, unit in rows}


class MemoryMapTest(unittest.TestCase):
    def test_the_s3_flash_map_is_the_partition_table(self):
        text = (ROOT / 'firmware/targets/esp32s3/partitions.csv').read_text(encoding='utf-8')
        rows = csv.reader(line for line in text.splitlines() if not line.startswith('#'))
        want = {row[0]: (int(row[3], 16), int(row[4], 16)) for row in rows}
        self.assertEqual(drawn('Esp32s3FlashMap'), want)

    def test_the_h723_map_is_the_memory_map(self):
        memory = json.loads((ROOT / 'firmware/targets/stm32h723/memory_map.json').read_text(encoding='utf-8'))
        want = {}
        for regions, base in ((memory['flash'], 'origin'), (memory['ram'], 'origin'), (memory['nor']['regions'], 'offset')):
            want |= {name: (int(region[base], 16), region['size_bytes']) for name, region in regions.items()}
        self.assertEqual(drawn('Stm32h723MemoryMap'), want)


if __name__ == '__main__':
    unittest.main()
