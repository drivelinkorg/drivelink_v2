"""Tests for bench.swd_dump: the registers and the boot record of a board that stopped answering."""
from pathlib import Path
import re
from types import SimpleNamespace
import unittest
from unittest import mock
import zlib

from bench import swd, swd_dump
from bench.tests.fake_swd import FakeProgrammer, FakeTarget

ROOT = Path(__file__).resolve().parents[4]
UID = '0123456789abcdef01234567'


def boot_record(size=180, **fields):
    """The words of a valid boot record with `fields` set (a list for an array field)."""
    values = dict(magic=swd_dump.MAGIC, version=5, size=size) | fields
    words = []
    for field in swd_dump.FIELDS:
        name, count = field if isinstance(field, tuple) else (field, 1)
        value = values.get(name, [0] * count if count > 1 else 0)
        words += value if count > 1 else [value]
    covered = b''.join(word.to_bytes(4, 'little') for index, word in enumerate(words[:size // 4]) if index != 3)
    words[3] = zlib.crc32(covered)
    return words


def memory(words, address=swd_dump.BOOT_RECORD):
    return {address + 4 * index: word for index, word in enumerate(words)}


class DumpTest(unittest.TestCase):
    def probe(self, kind='h723', **contents):
        self.target = FakeTarget(kind, UID, contents.get('memory'))
        self.programmer = FakeProgrammer(self.target)
        board = SimpleNamespace(name=kind, kind=kind, device_id=UID)
        return swd.Probe(board, swd._Link(swd.ProbeInfo(0, '1', 'V2'), 'cli', self.programmer, None, mock.Mock()))

    CRASHED = dict(boot_seq=7, early_failures=3, crash_valid=1, crash_reason=4, crash_pc=0x08021234, crash_boot_seq=7,
                   crash_cfsr=0x10000, reset_flags=1 << 24 | 1 << 22, crash_task=[0x6B6E696C, 0x0078725F, 0, 0],
                   crash_elf=[0xDDCCBBAA] * 8)

    def test_a_dump_names_the_crash_and_halts_only_for_the_core_registers(self):
        registers = swd_dump.REGISTERS['h723']
        contents = memory(boot_record(**self.CRASHED))
        contents |= {registers['reset_flags']: 1 << 26, registers['cfsr']: 0x10000,
                     registers['dhcsr']: swd_dump.S_LOCKUP, registers['dbgmcu_freeze']: 1 << 18}
        dump = swd_dump.take_dump(self.probe(memory=contents))
        self.assertEqual(dump['problems'], [])
        self.assertEqual((dump['reset_causes'], dump['lockup'], dump['watchdog_stops_in_halt']), (['IWDG1'], True, True))
        record = dump['boot_record']
        self.assertEqual((record['source'], record['boot_seq'], record['early_failures'], record['reset_causes']),
                         ('primary', 7, 3, ['PIN', 'SOFTWARE']))
        self.assertEqual((record['crash']['reason'], record['crash']['pc'], record['crash']['task']),
                         ('UsageFault', '0x08021234', 'link_rx'))
        self.assertEqual(record['crash']['elf'], 'aabbccdd' * 8)
        self.assertEqual(dump['core']['pc'], '0x08020100')
        halts = [index for index, call in enumerate(self.programmer.calls) if '-halt' in call]
        self.assertEqual(halts, [len(self.programmer.calls) - 1])  # the last connection, after all the reads
        self.assertEqual(self.programmer.calls[-1][-1], '-run')
        self.assertEqual((self.target.flash, self.target.resets), ({}, 0))
        self.assertIn('PC 0x08020100, locked up; CFSR 0x00010000; reset flags IWDG1; boot 7, 3 failed starts, '
                      'last crash UsageFault at 0x08021234 in boot 7', swd_dump.summarize(dump))

    def test_a_torn_record_falls_back_to_its_backup(self):
        good = boot_record(boot_seq=3)
        torn = [0, *good[1:]]
        contents = memory(torn) | memory(good, swd_dump.BACKUP)
        self.assertEqual(swd_dump.read_boot_record(self.probe(memory=contents))['source'], 'invalid')
        contents[swd_dump.BACKUP_MARKER] = swd_dump.BACKUP_MAGIC
        record = swd_dump.read_boot_record(self.probe(memory=contents))
        self.assertEqual((record['source'], record['boot_seq'], 'crash' in record), ('backup', 3, False))

    def test_decode_refuses_a_wrong_crc_and_reads_an_older_record(self):
        words = boot_record(boot_seq=9)
        self.assertEqual(swd_dump.decode_boot_record(words)['boot_seq'], 9)
        for index in (0, 3, 20):
            broken = list(words)
            broken[index] ^= 1
            self.assertIsNone(swd_dump.decode_boot_record(broken))
        self.assertIsNone(swd_dump.decode_boot_record([swd_dump.MAGIC, 1, 0xFFFF, *[0] * 61]))
        old = boot_record(size=72, version=1, early_failures=2)  # the word after a v1 record isn't part of it
        self.assertEqual(swd_dump.decode_boot_record(old)['early_failures'], 0)

    def test_what_fails_is_named_and_the_rest_stands(self):
        probe = self.probe(memory=memory(boot_record()))
        self.programmer.fail = lambda arguments: 'core is asleep' if '-halt' in arguments else None
        dump = swd_dump.take_dump(probe)
        self.assertEqual(dump['boot_record']['source'], 'primary')
        self.assertIn('core registers: STM32_Programmer_CLI exited 1: Error: core is asleep', dump['problems'][0])
        self.assertIn('not read: core registers', swd_dump.summarize(dump))
        self.programmer.fail = lambda _arguments: 'no target'
        dump = swd_dump.take_dump(probe)
        self.assertEqual(len(dump['problems']), 3)

    def test_a_loader_that_copies_an_app_is_not_halted(self):
        dump = swd_dump.take_dump(self.probe(memory=memory(boot_record(boot_flags=swd_dump.LOADER_ENGINE))))
        self.assertFalse(self.programmer.commands('-halt'))
        self.assertIn('the loader is copying an app', swd_dump.summarize(dump))
        self.assertNotIn('core', dump)

    def test_unknown_register_output_is_kept(self):
        probe = self.probe(memory=memory(boot_record()))
        with mock.patch.object(probe, 'core_registers', return_value=({}, 'a new format')):
            dump = swd_dump.take_dump(probe)
        self.assertEqual(dump['core_output'], 'a new format')

    def test_the_f411_has_no_boot_record(self):
        dump = swd_dump.take_dump(self.probe('f411', memory={0x40023874: 1 << 29, 0xE0042008: 1 << 12}))
        self.assertNotIn('boot_record', dump)
        self.assertEqual((dump['reset_causes'], dump['watchdog_stops_in_halt']), (['IWDG'], True))

    def test_the_layout_matches_the_firmware(self):
        text = (ROOT / 'firmware/platforms/stm32/boot/include/stm32_boot/handoff.hpp').read_text(encoding='utf-8')
        body = text[text.index('struct alignas(4) HandoffBlock {'):]
        body = re.sub(r'//.*', '', body[:body.index('};')])
        fields = [(name, int(count)) if count else name
                  for name, count in re.findall(r'uint32_t (\w+)(?:\[(\d+)\])?;', body)]
        self.assertEqual(tuple(fields), swd_dump.FIELDS)
        self.assertEqual(sum(field[1] if isinstance(field, tuple) else 1 for field in fields), swd_dump.BOOT_RECORD_WORDS)
        engine = int(re.search(r'kBootFlagLoaderEngine = 1u << (\d+)', text)[1])
        self.assertEqual(1 << engine, swd_dump.LOADER_ENGINE)
        for name, value in (('kHandoffMagic', swd_dump.MAGIC), ('kHandoffBackupMarker', swd_dump.BACKUP_MAGIC)):
            self.assertEqual(int(re.search(rf'{name} = (0x[0-9A-Fa-f]+)u', text)[1], 16), value)
        offset = int(re.search(r'kHandoffBackupOffset = (\d+)u', text)[1])
        self.assertEqual(swd_dump.BACKUP - swd_dump.BACKUP_MARKER, offset)
        reasons = text[text.index('enum class CrashReason'):]
        self.assertEqual(tuple(re.findall(r'^\s+(\w+) = \d+u,', reasons[:reasons.index('};')], re.MULTILINE)),
                         swd_dump.CRASH_REASONS)
        memory_map = (ROOT / 'firmware/targets/stm32h723/memory_map.json').read_text(encoding='utf-8')
        self.assertIn(f'"origin": "0x{swd_dump.BOOT_RECORD:08x}"', memory_map)
        self.assertIn('"handoff_offset": 0', memory_map)
        self.assertIn(f'"ecc_flush_offset": {swd_dump.BACKUP_MARKER - swd_dump.BOOT_RECORD}', memory_map)

    def test_register_addresses_and_bits_match_the_vendored_headers(self):
        headers = {'h723': ('cmsis_device_h7/Include/stm32h723xx.h', 'RCC_RSR', 'DBGMCU_APB4FZ1_DBG_IWDG1'),
                   'f411': ('cmsis_device_f4/Include/stm32f411xe.h', 'RCC_CSR', 'DBGMCU_APB1_FZ_DBG_IWDG_STOP')}
        short = {'BOR': 'BORRSTF', 'PIN': 'PINRSTF', 'POR': 'PORRSTF', 'SOFTWARE': 'SFTRSTF', 'LOW_POWER': 'LPWRRSTF'}
        for kind, (header, register, freeze) in headers.items():
            text = (ROOT / 'vendor' / header).read_text(encoding='utf-8')
            for bit, name in swd_dump.RESET_FLAGS[kind].items():
                flag = short.get(name, f'{name}RSTF')
                with self.subTest(kind=kind, flag=flag):
                    self.assertEqual(int(re.search(rf'{register}_{flag}_Pos\s+\((\d+)U\)', text)[1]), bit)
            self.assertEqual(1 << int(re.search(rf'{freeze}_Pos\s+\((\d+)U\)', text)[1]),
                             swd_dump.WATCHDOG_FREEZE[kind])
            base = int(re.search(r'DBGMCU_BASE\s+\(?(0x[0-9A-Fa-f]+)UL', text)[1], 16)
            self.assertEqual(swd_dump.REGISTERS[kind]['dbgmcu_cr'] - base, 4)


if __name__ == '__main__':
    unittest.main()
