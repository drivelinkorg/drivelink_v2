"""The handbook's pin maps against the boards' generated hwcaps tables."""
import re
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
DIAGRAMS = ROOT / 'guide/src/components/diagrams'

# diagram -> the board in docs/boards/ (generated from hwcaps/defs/boards/)
MAPS = {
    'Esp32s3PinMap': 'esp32s3_devkit',
    'Stm32h723PinMap': 'weact_mini_stm32h723',
    'F411AuxPinMap': 'weact_blackpill_f411_aux_spi',
}


def pin_use(module_use, flags):
    """A pin's use in a map, from its "Module use" and "Flags" columns."""
    if module_use.startswith('while '):
        return 'psram'
    if module_use != 'yes':
        return {'no': 'reserved', 'link only': 'link'}[module_use]
    if 'unsafe_at_reset' in flags:
        return 'input'
    return 'board' if 'board_used' in flags else 'free'


class PinMapTest(unittest.TestCase):
    def test_every_pin_matches_its_board(self):
        for diagram, board in MAPS.items():
            with self.subTest(diagram):
                table = (ROOT / f'docs/boards/{board}.md').read_text(encoding='utf-8')
                rows = re.findall(r'^\| (\w+) \| 0x\w{2} \| (.*?) \| (.*?) \| (.*?) \|$', table, re.MULTILINE)
                self.assertTrue(rows)
                want = [' '.join(filter(None, (pin, pin_use(use, flags), label))) for pin, use, flags, label in rows]
                source = (DIAGRAMS / f'{diagram}.astro').read_text(encoding='utf-8')
                pins = re.search(r'const pins = `\n(.*?)\n`;', source, re.DOTALL).group(1)
                self.assertEqual(pins.splitlines(), want)


if __name__ == '__main__':
    unittest.main()
