"""The F411 as an aux of the runner: what its boot line has to say, and how its console is read (bench.auxes)."""
import unittest
from unittest.mock import Mock, patch

from bench import auxes
from bench.aux_boot import NoBootLine, parse_boot_line, parse_handoff
from bench.inventory import PortUnavailable

LINE = ('aux boot board=blackpill-i2c transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000 session=0x1a2b version=0.3.2 '
        'build_id=01234567 link=started boot_csr=0x14000000 window=0 requested=0 installed=0 sha_us=31000 '
        'image_bytes=79084 bootloader=0.3.2\n')
IMAGE = auxes.AuxImage(name='i2c', transport='i2c', i2c_hz=400_000, version='0.3.2', build_id='01234567', elf_sha='ab' * 32,
                       app_bytes=79084, files=(('app.bin', '0x0800C000', 'cd' * 32),))


class F411Tests(unittest.TestCase):
    def setUp(self):
        self.aux, self.console = auxes.F411Aux(), Mock()
        self.console.resolve.return_value = 'COM98'

    def read(self, *captures):
        with patch.object(auxes, 'capture', side_effect=captures) as self.capture:
            return self.aux.read_boot(self.console, sleep=Mock())

    def test_the_line_of_the_image_passes(self):
        boot = self.read(LINE)
        self.aux.check_boot(IMAGE, boot)
        self.assertEqual((boot['session'], boot['handoff']['sha_us']), (0x1a2b, 31000))

    def test_each_wrong_field_is_refused_by_name(self):
        for right, wrong, field in (
                ('transport=i2c', 'transport=spi', 'transport'), ('i2c_hz=400000', 'i2c_hz=100000', 'i2c_hz'),
                ('version=0.3.2 build', 'version=0.3.1 build', 'version'), ('01234567', '01234568', 'build_id'),
                ('link=started', 'link=failed', 'link'), ('image_bytes=79084', 'image_bytes=79080', 'image_bytes'),
                ('bootloader=0.3.2', 'bootloader=0.3.1', 'bootloader'),
                (LINE[LINE.index(' boot_csr'):], ' bootloader=none\n', 'bootloader')):
            with self.subTest(wrong), self.assertRaisesRegex(RuntimeError, rf'i2c image.*\b{field} '):
                self.assertIn(right, LINE)
                self.aux.check_boot(IMAGE, self.read(LINE.replace(right, wrong)))

    def test_the_console_is_read_again_until_the_line_comes(self):
        """A reset drops the port, and the line may come after the first capture."""
        for first in ('aux link: cyc_good=0\n', LINE[:60], PortUnavailable('gone'), OSError('busy')):
            with self.subTest(first):
                self.assertEqual(self.read(first, LINE)['build_id'], '01234567')
                self.assertEqual(self.capture.call_count, 2)
        # DTR makes the board send the line again.
        self.assertTrue(all(call.kwargs['dtr'] for call in self.capture.call_args_list))

    def test_a_console_that_stays_silent_is_an_error(self):
        with patch.object(auxes.F411Aux, 'boot_wait_s', 0), self.assertRaisesRegex(RuntimeError, 'F411 says nothing of its boot'):
            self.read('')

    def test_the_last_line_counts(self):
        both = LINE.replace('1a2b', '0001') + LINE
        self.assertEqual(parse_boot_line(both)['session'], 0x1a2b)
        with self.assertRaises(NoBootLine):
            parse_handoff(LINE[:LINE.index(' boot_csr')])

    def test_an_image_survives_its_record(self):
        self.assertEqual(auxes.AuxImage.from_record(IMAGE.to_record()), IMAGE)

    def test_an_unknown_aux_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'cannot flash an aux'):
            auxes.aux_adapter('s3-aux')


if __name__ == '__main__':
    unittest.main()
