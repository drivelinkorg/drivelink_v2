"""Tests for bench.swd: which board a probe reaches, what may be written, and the locks."""
import io
from pathlib import Path
import re
import unittest
from unittest import mock

from bench import swd
from bench.lock import BenchLock, BenchLockError, board_lock_path
from bench.tests.fake_swd import F411_UID, H723_UID, FakeProgrammer, FakeTarget, private_bench
from bench.tests.fakes import held_locks

ROOT = Path(__file__).resolve().parents[4]
EXAMPLE_TOML = ROOT / 'docs' / 'bench.example.toml'


class SwdTest(unittest.TestCase):
    def setUp(self):
        self.root = private_bench(self)
        self.inventory = self.root / 'bench.local.toml'
        self.inventory.write_text(EXAMPLE_TOML.read_text(encoding='utf-8'), encoding='utf-8')
        self.h723, self.f411 = FakeTarget('h723', H723_UID), FakeTarget('f411', F411_UID)
        self.image = self.root / 'app.bin'
        self.image.write_bytes(b'\x01' * 64)

    def open(self, kind, programmer, **options):
        return swd.open_probe(kind, inventory=self.inventory, run=programmer, sleep=mock.Mock(), **options)

    def test_finds_each_board_by_its_chip_though_both_probes_have_one_serial(self):
        for order in ((self.h723, self.f411), (self.f411, self.h723)):
            programmer = FakeProgrammer(*order)
            for kind, target in (('h723', self.h723), ('f411', self.f411)):
                with self.subTest(kind=kind, first=order[0].chip.kind), self.open(kind, programmer) as probe:
                    self.assertEqual(probe.info.index, order.index(target))
                    self.assertEqual(probe.board.device_id, target.uid)
            self.assertFalse(any('sn=' in argument for call in programmer.calls for argument in call))

    def test_no_match_names_what_each_probe_reaches_and_writes_nothing(self):
        other = FakeTarget('f411', 'ff' * 12)
        for targets, message in (((), 'no probe is connected'), ((self.h723,), 'reaches STM32H723'),
                                 ((None,), 'No STM32 target found'), ((other,), 'another STM32F411'),
                                 ((other, self.h723), 'another STM32F411.*reaches STM32H723')):
            programmer = FakeProgrammer(*targets)
            with self.subTest(message=message), self.assertRaisesRegex(swd.ProbeNotFound, message):
                with self.open('f411', programmer):
                    self.fail('found a board')
            self.assertFalse(any(set(call) & {'-w', '-w32', '-e', '-rst'} for call in programmer.calls))
        self.assertEqual(held_locks(self.root), set())

    def test_a_shifted_read_is_not_an_identity(self):
        programmer = FakeProgrammer(self.f411)
        programmer.shift = 1
        with self.open('f411', programmer) as probe:
            self.assertEqual(probe.info.index, 0)
        self.assertEqual(len(programmer.commands('-r32')), 3)  # the shifted sample and two that agree

        changing = iter(range(100))
        programmer.on_call = lambda _arguments: self.f411.memory.update({swd.CHIPS['f411'].uid_address: next(changing)})
        with self.assertRaisesRegex(swd.ProbeNotFound, 'never agreed'), self.open('f411', programmer):
            pass

    def test_a_search_holds_both_locks_and_then_only_the_boards_own(self):
        programmer = FakeProgrammer(self.h723, self.f411)
        during = []
        programmer.on_call = lambda _arguments: during.append(held_locks(self.root))
        with self.open('f411', programmer):
            self.assertEqual(held_locks(self.root), {'bench-f411.lock'})
        self.assertEqual(held_locks(self.root), set())
        self.assertTrue(during)
        self.assertTrue(all(locks == {'bench-h723.lock', 'bench-f411.lock'} for locks in during))

    def test_a_locked_board_refuses_the_search_for_either(self):
        for busy, wanted in (('h723', 'f411'), ('f411', 'h723')):
            programmer = FakeProgrammer(self.h723, self.f411)
            path = board_lock_path(busy)
            path.write_text('{"pid": 1, "host": "elsewhere", "command": "a run", "started": "now"}', encoding='utf-8')
            with self.subTest(busy=busy), self.assertRaisesRegex(BenchLockError, 'held by pid 1'):
                with self.open(wanted, programmer):
                    pass
            self.assertEqual(programmer.calls, [])
            path.unlink()
        self.assertEqual(held_locks(self.root), set())

    def test_a_lock_that_the_caller_holds_is_used_and_kept(self):
        with BenchLock(board_lock_path('h723')):
            with self.open('h723', FakeProgrammer(self.h723)):
                self.assertEqual(held_locks(self.root), {'bench-h723.lock'})
            with self.open('f411', FakeProgrammer(self.f411)):
                self.assertEqual(held_locks(self.root), {'bench-h723.lock', 'bench-f411.lock'})
            self.assertEqual(held_locks(self.root), {'bench-h723.lock'})

    def test_a_declared_supply_on_any_board_refuses_reads_too(self):
        text = EXAMPLE_TOML.read_text(encoding='utf-8')
        h723, s3 = text.index('[boards.h723.equipment]'), text.index('[boards.main.equipment]')
        for start, name in ((h723, 'h723'), (s3, 'main')):
            for key in ('driver_supply', 'motor'):
                changed = text[:start] + text[start:].replace(f'\n{key} = false', f'\n{key} = true', 1)
                self.inventory.write_text(changed, encoding='utf-8')
                programmer = FakeProgrammer(self.f411)
                with self.subTest(board=name, key=key):
                    with self.assertRaisesRegex(swd.SwdRefused, f'supply on {name}:.*--allow-powered'):
                        with self.open('f411', programmer):
                            pass
                    self.assertEqual(programmer.calls, [])
                    with self.open('f411', programmer, allow_powered=True) as probe:
                        self.assertEqual(probe.info.index, 0)

    def test_needs_the_boards_inventory_entry(self):
        text = EXAMPLE_TOML.read_text(encoding='utf-8')
        for first, after in (('[boards.f411]', '# The S3 aux devkit'),
                             ('[harness.a.h723.aux.f411.roles]', '[harness.a.h723.aux.s3-aux.roles]')):
            text = text[:text.index(first)] + text[text.index(after):]
        self.inventory.write_text(text, encoding='utf-8')
        with self.assertRaisesRegex(swd.SwdRefused, 'no f411 entry'), self.open('f411', FakeProgrammer(self.f411)):
            pass
        self.inventory.unlink()
        with self.assertRaisesRegex(swd.SwdRefused, 'does not exist'), self.open('f411', FakeProgrammer(self.f411)):
            pass

    def test_program_writes_verifies_and_resets_in_one_halted_connection(self):
        programmer = FakeProgrammer(self.h723)
        log = io.StringIO()
        with self.open('h723', programmer, log=log) as probe:
            probe.program([(self.image, 0x08020000), (self.image, '0x08000000')], retained=[(0x38000000, 0)])
        self.assertEqual(programmer.calls[-1], [
            '-c', 'port=SWD', 'freq=4000', 'index=0', 'mode=NORMAL', '-w', str(self.image), '0x08020000', '-v',
            '-w', str(self.image), '0x08000000', '-v', '-w32', '0x38000000', '0x00000000', '-rst'])
        self.assertEqual((sorted(self.h723.flash), self.h723.resets), ([0x08000000, 0x08020000], 1))
        self.assertIn('-rst', log.getvalue())

    def test_a_probe_that_moved_to_another_board_writes_nothing(self):
        programmer = FakeProgrammer(self.f411)
        with self.open('f411', programmer) as probe:
            for target in (self.h723, FakeTarget('f411', 'ff' * 12)):
                programmer.targets = [target]
                with self.assertRaisesRegex(swd.SwdRefused, 'no longer reaches.*nothing was written'):
                    probe.program([(self.image, 0x08000000)])
                self.assertEqual((target.flash, target.resets), ({}, 0))
            programmer.targets = []
            with self.assertRaises(swd.SwdError):
                probe.erase_sectors(0, 1)
        self.assertEqual(self.f411.erased, [])

    def test_writes_stay_inside_the_flash_and_the_boot_record_page(self):
        programmer = FakeProgrammer(self.h723, self.f411)
        empty = self.root / 'empty.bin'
        empty.write_bytes(b'')
        with self.open('h723', programmer) as h723:
            before = len(programmer.calls)
            for writes, retained in (([(self.image, 0x07FFFFFF)], ()), ([(self.image, 0x080FFFC1)], ()),
                                     ([(self.image, 0x5200201C)], ()),  # FLASH_OPTSR_PRG
                                     ([(empty, 0x08000000)], ()), ([], ()),
                                     ([(self.image, 0x08000000)], [(0x5200201C, 0)]),
                                     ([(self.image, 0x08000000)], [(0x38001000, 0)])):
                with self.subTest(writes=writes, retained=retained), self.assertRaises(swd.SwdRefused):
                    h723.program(writes, retained=retained)
            with self.assertRaises(swd.SwdRefused):
                h723.erase_sectors(0, 7)  # all of them
            self.assertEqual(len(programmer.calls), before)
        with self.open('f411', programmer) as f411:
            for address in (0x1FFFC000, 0x08080000):  # the option bytes, past the flash
                with self.subTest(address=hex(address)), self.assertRaises(swd.SwdRefused):
                    f411.program([(self.image, address)])
            with self.assertRaises(swd.SwdRefused):  # the F411 has no boot record page
                f411.program([(self.image, 0x08000000)], retained=[(0x38000000, 0)])
            f411.erase_sectors(0, 1)
            f411.erase_sectors(2, 2)
        self.assertEqual(self.f411.erased, ['[0 1]', '2'])

    def test_only_bin_files_are_written_because_the_others_bring_their_own_addresses(self):
        with self.open('f411', FakeProgrammer(self.f411)) as probe:
            for name in ('app.hex', 'app.HEX', 'app.elf', 'app.axf', 'app.s19', 'app.srec', 'app', 'app.bin.hex'):
                path = self.root / name
                path.write_bytes(b':020000041FFFDC\n')  # in a .hex: the F411's option bytes
                with self.subTest(name=name), self.assertRaises(swd.SwdRefused):
                    probe.program([(path, 0x08000000)])
        self.assertEqual((self.f411.flash, self.f411.resets), ({}, 0))

    def test_a_failed_register_read_lets_the_core_run_again(self):
        programmer = FakeProgrammer(self.h723)
        with self.open('h723', programmer) as probe:
            programmer.fail_at = lambda command, _values: 'unknown command' if command == '-coreReg' else None
            with self.assertRaisesRegex(swd.SwdError, 'unknown command'):
                probe.core_registers()
            self.assertFalse(self.h723.halted)
            self.assertEqual(programmer.calls[-1][-1], '-run')

    def test_option_bytes_protection_and_mass_erase_never_reach_the_programmer(self):
        chip = swd.CHIPS['h723']
        for actions in (['-ob', 'displ'], ['-ob', 'RDP=0xBB'], ['--optionbytes', 'nWRP0=0'], ['-rdu'],
                        ['--readunprotect'], ['-lockRDP1', '1', '2'], ['-lockRDP2', '1', '2'], ['-unlockRDP1', '1', '2'],
                        ['-tzenreg'], ['-w32dbgmcu', '1'], ['-fillmemory', '0x08000000'], ['-e', 'all'], ['-e'],
                        ['-e', '[0', '7]'], ['-e', '[1', '0]'], ['-e', '8'], ['-e', '0', 'all'], ['all'],
                        ['-coreReg', 'PC=0'], ['-coreReg'], ['-rst', 'x'], ['-halt', '-ob', 'RDP=0xCC'],
                        ['-w32', '0x5200201C', '0x0'], ['-hardRst'], ['-r32', 'x', '4']):
            with self.subTest(actions=actions), self.assertRaises(swd.SwdRefused):
                swd._check_actions(chip, actions)
        for actions in (['-rst'], ['-halt', '-coreReg', 'PC', 'LR', '-run'], ['-e', '3'], ['-e', '[1', '7]'],
                        ['-r32', '0x1FF1E800', '12']):
            with self.subTest(actions=actions):
                swd._check_actions(chip, actions)

    def test_parses_the_programmers_output(self):
        listed = swd.parse_probes('ST-Link Probe 0 :\r\n   ST-LINK SN  : 000000000001\r\n   ST-LINK FW  : V2J38S7\r\n'
                                  'ST-Link Probe 1 :\r\n   ST-LINK SN  : 000000000001\r\n   ST-LINK FW  : V2J37S7\r\n')
        self.assertEqual([(info.index, info.serial, info.firmware) for info in listed],
                         [(0, '000000000001', 'V2J38S7'), (1, '000000000001', 'V2J37S7')])
        self.assertEqual(swd.parse_device_id('SWD freq    : 4000 KHz\nDevice ID   : 0x483\nRevision ID : Rev Z\n'), 0x483)
        self.assertIsNone(swd.parse_device_id('Device name : STM32H72x/STM32H73x\n'))
        self.assertEqual(swd.parse_words('Reading 32-bit memory content\n  Size          : 20 Bytes\n'
                                         '  Address:      : 0x38000000\n\n'
                                         '0x38000000 : 444C4837 00000005 000000B4 00000001 \r\n0x38000010 : 0000002A \n'),
                         {0x38000000: 0x444C4837, 0x38000004: 5, 0x38000008: 0xB4, 0x3800000C: 1, 0x38000010: 42})
        self.assertEqual(swd.parse_registers('PC   : 0x08020100\nLR = 0xFFFFFFFD\nMSP: 24001000\n'),
                         {'PC': 0x08020100, 'LR': 0xFFFFFFFD, 'MSP': 0x24001000})
        self.assertEqual(swd.uid_text([0x67452301, 0xEFCDAB89, 0x67452301]), H723_UID)

    def test_a_failed_call_reports_the_programmers_error(self):
        programmer = FakeProgrammer(self.f411)
        with self.open('f411', programmer) as probe:
            programmer.fail = lambda arguments: 'Data mismatch at 0x08000000' if '-w' in arguments else None
            with self.assertRaisesRegex(swd.SwdError, 'exited 1: Error: Data mismatch'):
                probe.program([(self.image, 0x08000000)])

    def test_chip_addresses_match_the_vendored_headers(self):
        for kind, header in (('h723', 'cmsis_device_h7/Include/stm32h723xx.h'),
                             ('f411', 'cmsis_device_f4/Include/stm32f411xe.h')):
            text = (ROOT / 'vendor' / header).read_text(encoding='utf-8')
            uid = re.search(r'#define UID_BASE\s+\(?(0x[0-9A-Fa-f]+)UL', text)
            self.assertEqual(int(uid[1], 16), swd.CHIPS[kind].uid_address)


if __name__ == '__main__':
    unittest.main()
