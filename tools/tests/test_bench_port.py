"""`auto` ports from a fake bench inventory and fake serial ports (tools/bench_port.py)."""
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench_port
from validation import config

INVENTORY = '''
[bench]
name = "desk-test"

[boards.main]
kind = "esp32s3"
device_id = "02444c010203"
protocol = {{ {protocol} }}

[harness]
revision = "none"

[equipment]
tags = ["bare"]
driver_supply = false
motor = false
'''


def fake_ports(*ports):
    """A serial.tools.list_ports stand-in listing (device, serial_number) pairs."""
    listed = [types.SimpleNamespace(device=device, serial_number=serial, vid=0x303A, pid=0x1001)
              for device, serial in ports]
    list_ports = types.ModuleType('serial.tools.list_ports')
    list_ports.comports = lambda: listed
    tools = types.ModuleType('serial.tools')
    tools.list_ports = list_ports
    serial = types.ModuleType('serial')
    serial.tools = tools
    return mock.patch.dict(sys.modules, {'serial': serial, 'serial.tools': tools,
                                         'serial.tools.list_ports': list_ports})


class AutoPortTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.path = Path(temporary.name) / 'bench.local.toml'

    def inventory(self, protocol='usb_serial = "5A7B000001", role = "main"'):
        self.path.write_text(INVENTORY.format(protocol=protocol), encoding='utf-8')

    def test_anything_but_auto_is_used_as_given(self):
        for value in ('COM7', '/dev/ttyUSB0', None):
            self.assertEqual(bench_port.resolve(value, path=self.path), value)
        self.assertEqual(bench_port.resolve_endpoint('tcp://127.0.0.1:8765', path=self.path), 'tcp://127.0.0.1:8765')
        self.assertEqual(bench_port.resolve_endpoint('serial://COM4', path=self.path), 'serial://COM4')
        self.assertIsNone(bench_port.resolve_endpoint(None, path=self.path))

    def test_one_match_is_the_port(self):
        self.inventory()
        with fake_ports(('COM9', '5A7B000001'), ('COM4', 'OTHER')):
            self.assertEqual(bench_port.resolve('auto', path=self.path), 'COM9')
            self.assertEqual(bench_port.resolve('AUTO', path=self.path), 'COM9')
            self.assertEqual(bench_port.resolve_endpoint('serial://auto', path=self.path), 'serial://COM9')
            self.assertEqual(bench_port.resolve_endpoint('auto', path=self.path), 'serial://COM9')

    def test_no_match_names_both_ways(self):
        self.inventory()
        with fake_ports(('COM4', 'OTHER')), self.assertRaises(config.Unavailable) as caught:
            bench_port.resolve('auto', path=self.path)
        message = str(caught.exception)
        self.assertIn("board 'main' is not connected", message)
        self.assertIn('bench.local.toml', message)
        self.assertIn('--port COM3', message)

    def test_two_matches_are_refused(self):
        self.inventory()
        with fake_ports(('COM9', '5A7B000001'), ('COM10', '5A7B000001')), \
                self.assertRaisesRegex(config.Unavailable, 'matches several ports'):
            bench_port.resolve('auto', path=self.path)

    def test_no_inventory_names_both_ways(self):
        with self.assertRaises(config.Unavailable) as caught:
            bench_port.resolve('auto', path=self.path)
        self.assertIn('does not exist', str(caught.exception))
        self.assertIn('docs/bench.example.toml', str(caught.exception))
        self.assertIn('pass the port itself', str(caught.exception))

    def test_an_inventory_port_needs_no_usb_serial(self):
        self.inventory('port = "COM5"')
        self.assertEqual(bench_port.resolve('auto', path=self.path), 'COM5')

    def test_a_broken_inventory_says_what_is_wrong(self):
        self.inventory('role = "main"')
        with self.assertRaisesRegex(config.Unavailable, 'supply usb_serial or port'):
            bench_port.resolve('auto', path=self.path)

    def test_default_inventory_is_at_the_repository_root(self):
        self.assertEqual(bench_port.inventory_path(), config.ROOT / 'bench.local.toml')


if __name__ == '__main__':
    unittest.main()
