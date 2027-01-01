"""Unit tests for host/test/pin_drive_bench.py register decoding and bench flows."""

from contextlib import contextmanager, redirect_stdout
from functools import partial
import io
import json
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import pin_drive_bench as pdb
from bench import h723_pins, load_inventory
from bench.swd import open_probe
from bench.tests.fake_swd import FakeProgrammer, FakeTarget
from bench.tests.fakes import bench_text, harness_moved, private_bench, private_locks
from test_aux_bus_bench import bench_file


def setUpModule():
    unittest.enterModuleContext(private_bench())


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

    def test_compensation_and_rcc_decoders_and_assertions(self):
        cccsr = pdb.decode_h723_cccsr(0x00000101)
        self.assertEqual((cccsr['en'], cccsr['cs'], cccsr['ready'], cccsr['hslv']), (1, 0, 1, 0))
        rcc = pdb.decode_h723_rcc_cr((1 << 7) | (1 << 8) | (1 << 0) | (1 << 2))
        self.assertEqual((rcc['csion'], rcc['csirdy'], rcc['hsion'], rcc['hsirdy']), (1, 1, 1, 1))
        pdb.assert_h723_compensation({'cccsr': cccsr, 'rcc_cr': rcc})
        with self.assertRaises(AssertionError):
            pdb.assert_h723_compensation({'cccsr': pdb.decode_h723_cccsr(0x00000001), 'rcc_cr': rcc})
        with self.assertRaises(AssertionError):
            pdb.assert_h723_compensation({'cccsr': cccsr, 'rcc_cr': pdb.decode_h723_rcc_cr(0)})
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

    def test_reads_drive_registers_over_the_boards_own_probe(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict('os.environ', private_locks(tmp)):
            h723 = FakeTarget('h723', '0123456789abcdef01234567', {
                0x58020408: 1 << 24 | 1 << 26, pdb.H723_SYSCFG_CCCSR: 0x101, pdb.H723_RCC_CR: 0x180})
            f411 = FakeTarget('f411', '0123456789abcdef89abcdef', {0x40020008: 2 << 12, pdb.F411_SYSCFG_CMPCR: 0x101})
            programmer = FakeProgrammer(f411, h723)
            args = ['--inventory', str(bench_file(tmp))]
            with patch.object(pdb, 'open_probe', partial(open_probe, run=programmer, sleep=Mock())), \
                    redirect_stdout(io.StringIO()) as printed:
                pdb.main(['read-regs', '--mcu', 'h723', '--pins', 'PB12', 'PB13', *args])
                found = json.loads(printed.getvalue())
                self.assertEqual(found['pins'], {'PB12': 1, 'PB13': 1})
                pdb.assert_h723_compensation(found['compensation'])
                printed.truncate(0)
                printed.seek(0)
                pdb.main(['read-regs', '--mcu', 'f411', '--pins', 'PA6', *args])
                found = json.loads(printed.getvalue())
                self.assertEqual((found['pins'], found['compensation']['cmpcr']['cmp_pd']), ({'PA6': 2}, 1))
            self.assertFalse(any('-halt' in call for call in programmer.calls))

    def test_jtag_values(self):
        gdb_out = '$1 = 0x00002800\n$2 = 0x00002400\n'
        jtag = pdb.Esp32JtagReader(runner=Mock(return_value=subprocess.CompletedProcess(['jtag'], 0, gdb_out, '')))
        self.assertEqual(jtag.read_pins({'sclk': 12, 'io17': 17}), {'sclk': 2, 'io17': 2})

    def test_expect_regs_reports_mismatch(self):
        pdb.expect_regs({'a': 1, 'b': 0}, {'a': 1, 'b': 0}, 'ok')
        with self.assertRaisesRegex(AssertionError, 'b: got 2'):
            pdb.expect_regs({'a': 1, 'b': 2}, {'a': 1, 'b': 0}, 'mismatch')


class BenchFlowAndSafeguardTest(unittest.TestCase):
    def test_confirm_pins_required(self):
        with self.assertRaises(SystemExit):
            pdb.require_confirm_pins(SimpleNamespace(confirm_pins=False))
        pdb.require_confirm_pins(SimpleNamespace(confirm_pins=True))

    def test_f411_boot_rejects_occurred_drive_not_applied_and_writes_fail_report_with_restore(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            restored = {'called': False}
            locks = []

            class FakeCli:
                def __call__(self, *argv, **kwargs):
                    cmd = argv[0]
                    if cmd == 'add':
                        return {'instance': 0}
                    if cmd == 'items':
                        return [
                            {'id': 1, 'name': 'bus'}, {'id': 2, 'name': 'node_id'}, {'id': 3, 'name': 'nrst'},
                            {'id': 6, 'name': 'miso.drive'}, {'id': 7, 'name': 'sda.drive'}, {'id': 8, 'name': 'scl.drive'},
                            {'id': 1, 'name': 'unit'}, {'id': 2, 'name': 'sda'}, {'id': 3, 'name': 'scl'},
                            {'id': 5, 'name': 'clock_hz'},
                        ]
                    if cmd == 'aux-update':
                        return {'state': 'done'}
                    if cmd == 'diag-entries':
                        # DriveNotApplied occurred against the bootloader (state=1) then cleared when app booted.
                        return [{'source': pdb.LINK, 'code': pdb.DRIVE_NOT_APPLIED, 'instance': 0, 'state': pdb.DIAG_OCCURRED}]
                    return {}

                def reboot(self):
                    return None

            @contextmanager
            def fake_lock(path, **_kwargs):
                locks.append(Path(path).name)
                yield

            @contextmanager
            def fake_preserve(_cli, _info, _snap):
                try:
                    yield
                finally:
                    restored['called'] = True

            args = SimpleNamespace(
                confirm_pins=True, transport='i2c', level='low', pre_pin_drive=False,
                image=out / 'app.bin', out=out, inventory=out / 'inv.toml', cli='cli',
            )
            setup = (out / 'bench-h723.lock', FakeCli(), False, pdb.I2C, 1, 100, 0x30, 58,
                     {'sda': 25, 'scl': 24, 'unit': 1, 'clock_hz': 400_000}, {'sda': 25, 'scl': 24})
            with (patch.object(pdb, 'h723_aux_setup', return_value=setup),
                  patch.object(pdb, 'resource_lock_path', return_value=out / 'bench-aux-peer.lock'),
                  patch.object(pdb, 'BenchLock', side_effect=fake_lock),
                  patch.object(pdb, 'preflight', return_value=({}, SimpleNamespace(temporary=[]))),
                  patch.object(pdb, 'preserve_layout', side_effect=fake_preserve),
                  patch.object(pdb, 'wait_cyclic', return_value={'state': 3, 'good_cycles': 10, 'resets': 0})):
                with self.assertRaises(AssertionError):
                    pdb.run_f411_boot(args)

            self.assertTrue(restored['called'])
            self.assertEqual(locks, ['bench-h723.lock', 'bench-aux-peer.lock'])
            saved = json.loads((out / 'report.json').read_text(encoding='utf-8'))
            self.assertEqual(saved['verdict'], 'fail')
            self.assertIn('error', saved)
            self.assertEqual(saved['checks']['drive_not_applied_state'], pdb.DIAG_OCCURRED)

    def test_main_bare_is_refused_on_the_pins_of_a_wired_harness(self):
        roles = 'unconnected = ["PD14", "PC0", "PA10"]\n[boards.h723.harness.roles]\npwm = "PD14"\ndir = "PC0"\nservo = "PA10"\n'
        text = bench_text().replace('unconnected = []\n', roles)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'bench.toml'
            for wired, pins in ((), None), (('fixture',), 'PD14'), (('a',), 'PB8, PB9, PB12, PB13, PB14, PB15, PD10, PD14'):
                path.write_text(bench_text(*wired, text=text), encoding='utf-8')
                inventory = load_inventory(path, 'h723')
                layout = pdb.main_bare_layout('h723', inventory)
                self.assertEqual(layout['nrst'], h723_pins.code('PD10'))
                with self.subTest(wired=wired):
                    if pins is None:
                        pdb.refuse_wired_pins(layout, inventory)
                        continue
                    with self.assertRaisesRegex(SystemExit, f'wired-pin: {pins} of h723'):
                        pdb.refuse_wired_pins(layout, inventory)
                    with patch.object(pdb, 'CdcDevice') as device, self.assertRaisesRegex(SystemExit, 'needs its pins free'):
                        pdb.main(['main-bare', '--board', 'h723', '--skip-regs', '--cli', 'cli', '--inventory', str(path),
                                  '--out', str(Path(tmp) / 'out'), '--confirm-pins'])
                    device.assert_not_called()

    def test_a_run_ends_the_confirmation_of_a_harness_that_was_moved(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = bench_file(tmp)
            with harness_moved(path), patch.object(pdb, 'CdcDevice', side_effect=RuntimeError('stop')), \
                    self.assertRaisesRegex(RuntimeError, 'stop'):
                pdb.main(['aux-drive', '--aux', 'f411', '--transport', 'spi', '--inventory', str(path), '--cli', 'cli',
                          '--out', str(Path(tmp) / 'out'), '--confirm-pins'])

    def test_a_case_with_an_aux_needs_its_harness_wired(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(pdb, 'CdcDevice') as device:
            for wired in ((), ('fixture',)):
                with self.subTest(wired=wired), self.assertRaisesRegex(SystemExit, 'no wired harness of the H723 has lines to the f411 aux'):
                    pdb.main(['f411-boot', '--transport', 'spi', '--image', 'app.bin', '--cli', 'cli', '--confirm-pins',
                              '--inventory', str(bench_file(tmp, *wired)), '--out', str(Path(tmp) / 'out')])
            device.assert_not_called()
    def test_the_s3_layout_drives_only_unconnected_pins(self):
        roles = dict(aux_sclk=12, aux_mosi=11, aux_miso=13, aux_cs0=10, aux_sda=4, aux_scl=5, aux_boot0=14, aux_nrst=15,
                     pwm=39, dir=40, servo=16)
        for missing in (None, 15, 14, 21):
            harness = Mock(roles=roles, unconnected=[pin for pin in (*roles.values(), 21) if pin != missing])
            with self.subTest(missing=missing):
                if missing is None:
                    self.assertEqual(pdb.main_bare_layout('s3', Mock(harness=harness))['nrst'], 15)
                else:
                    with self.assertRaisesRegex(AssertionError, f'pin {missing} not in unconnected'):
                        pdb.main_bare_layout('s3', Mock(harness=harness))

    def test_the_configured_inventory_is_the_default(self):
        with tempfile.TemporaryDirectory() as tmp:
            path, out = bench_file(tmp, 'a'), str(Path(tmp) / 'out')
            for argv in (['main-bare', '--board', 'h723', '--skip-regs'],
                         ['aux-drive', '--aux', 'f411', '--transport', 'spi'],
                         ['f411-boot', '--transport', 'spi', '--image', 'app.bin']):
                # The first device the command opens: its inventory is also the one the recovery hint names.
                with self.subTest(argv=argv), patch.dict('os.environ', {
                        'DRIVELINK_BENCH_INVENTORY': str(path), **private_locks(tmp)}), \
                        patch.object(pdb, 'main_bare_layout'), patch.object(pdb, 'refuse_wired_pins'), \
                        patch.object(pdb, 'CdcDevice', side_effect=RuntimeError('stop')) as device, \
                        self.assertRaisesRegex(RuntimeError, 'stop'):
                    pdb.main([*argv, '--cli', 'cli', '--out', out, '--confirm-pins'])
                self.assertEqual(device.call_args.kwargs['inventory'].path, path)


if __name__ == '__main__':
    unittest.main()
