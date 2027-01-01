"""What an STM32 board still tells over SWD once it has stopped answering (hw_tests/D-24).

`take_dump` first reads what needs no halt: the reset flags, the fault registers, the debug freeze bits and, on the
H723, the boot record that the loader and the app keep in SRAM4 (`stm32_boot/handoff.hpp`), with its crash record.
Then it halts the core for PC, LR, the stack pointers and PSR and lets it run again. A part that can't be read is named
in `problems`; the rest stands.
"""
from __future__ import annotations

from collections.abc import Sequence
import zlib

from .swd import Probe, SwdError

# System control block, the same on the Cortex-M4 and the Cortex-M7 (ARMv7-M).
SCB = {'icsr': 0xE000ED04, 'vtor': 0xE000ED08, 'shcsr': 0xE000ED24, 'cfsr': 0xE000ED28, 'hfsr': 0xE000ED2C,
       'dfsr': 0xE000ED30, 'mmfar': 0xE000ED34, 'bfar': 0xE000ED38, 'dhcsr': 0xE000EDF0}
# RCC_RSR or RCC_CSR, and the DBGMCU registers that stop the watchdog in a halt: vendored CMSIS headers.
REGISTERS = {
    'h723': {'reset_flags': 0x580244D0, 'dbgmcu_cr': 0x5C001004, 'dbgmcu_freeze': 0x5C001054, **SCB},
    'f411': {'reset_flags': 0x40023874, 'dbgmcu_cr': 0xE0042004, 'dbgmcu_freeze': 0xE0042008, **SCB},
}
WATCHDOG_FREEZE = {'h723': 1 << 18, 'f411': 1 << 12}  # DBG_IWDG1 in APB4FZ1, DBG_IWDG_STOP in APB1_FZ
RESET_FLAGS = {
    'h723': {21: 'BOR', 22: 'PIN', 23: 'POR', 24: 'SOFTWARE', 26: 'IWDG1', 28: 'WWDG1', 30: 'LOW_POWER'},
    'f411': {25: 'BOR', 26: 'PIN', 27: 'POR', 28: 'SOFTWARE', 29: 'IWDG', 30: 'WWDG', 31: 'LOW_POWER'},
}
S_LOCKUP = 1 << 19  # DHCSR: the core is locked up

# The H723's boot record (HandoffBlock): 64 words, then the backup's marker and, 32 bytes after that, the backup.
BOOT_RECORD = 0x38000000
BOOT_RECORD_WORDS = 64
BACKUP_MARKER = BOOT_RECORD + 256
BACKUP = BACKUP_MARKER + 32
MAGIC, BACKUP_MAGIC = 0x444C4837, 0x424B4837
FIELDS = ('magic', 'version', 'size', 'crc32', 'dfu_request', 'reset_flags', 'crash_valid', 'crash_reason', 'crash_pc',
          'crash_lr', 'crash_psr', 'crash_cfsr', 'crash_hfsr', 'crash_mmfar', 'crash_bfar', 'crash_sp', 'crash_extra',
          'flags', 'early_pending', 'early_failures', 'boot_seq', 'crash_boot_seq', 'reset_intent', 'boot_flags',
          ('crash_task', 4), 'bench_starve', ('app_elf', 8), ('crash_elf', 8), ('reserved', 19))
CRASH_REASONS = ('None', 'HardFault', 'MemManage', 'BusFault', 'UsageFault', 'Watchdog', 'ClockInitFail', 'Assert',
                 'UnexpectedException')
# Makes the loader start from an empty record: neither the record nor its backup is valid any more. The third word is
# the one the firmware writes last too, so that the ECC RAM commits the two before it.
DISCARD_BOOT_RECORD = ((BOOT_RECORD, 0), (BACKUP_MARKER, 0), (BACKUP_MARKER + 4, 0x5A5AA5A5))


LOADER_ENGINE = 1 << 2  # boot_flags: the loader is copying an app, for an install or a rollback


def reset_causes(kind: str, flags: int) -> list[str]:
    return [name for bit, name in RESET_FLAGS[kind].items() if flags & 1 << bit]


def decode_boot_record(words: Sequence[int]) -> dict | None:
    """The boot record's fields that say how the board got here, or None when its magic, size or CRC is wrong."""
    size = words[2] // 4
    if words[0] != MAGIC or words[2] % 4 or not 18 <= size <= BOOT_RECORD_WORDS:
        return None
    covered = b''.join(word.to_bytes(4, 'little') for index, word in enumerate(words[:size]) if index != 3)
    if zlib.crc32(covered) != words[3]:
        return None
    raw: dict = {}
    position = 0
    for field in FIELDS:
        name, count = field if isinstance(field, tuple) else (field, 1)
        # A shorter, older record has none of the later fields.
        values = [word if position + index < size else 0 for index, word in enumerate(words[position:position + count])]
        raw[name] = values if count > 1 else values[0]
        position += count

    def text(values):
        return b''.join(word.to_bytes(4, 'little') for word in values)

    record = {name: raw[name] for name in ('version', 'boot_seq', 'early_pending', 'early_failures', 'reset_intent',
                                          'boot_flags')}
    record['reset_causes'] = reset_causes('h723', raw['reset_flags'])
    record['app_elf'] = text(raw['app_elf']).hex()
    if raw['crash_valid'] == 1:
        reason = raw['crash_reason']
        record['crash'] = {
            'reason': CRASH_REASONS[reason] if reason < len(CRASH_REASONS) else str(reason),
            'boot_seq': raw['crash_boot_seq'],
            'task': text(raw['crash_task']).split(b'\0', 1)[0].decode('ascii', 'replace'),
            'elf': text(raw['crash_elf']).hex(),
            **{name: f"0x{raw[f'crash_{name}']:08x}" for name in ('pc', 'lr', 'psr', 'sp', 'cfsr', 'hfsr', 'mmfar',
                                                                 'bfar')}}
    return record


def read_boot_record(probe: Probe) -> dict:
    """The boot record, or its backup when an interrupted update left the record itself invalid."""
    found = probe.read_blocks([(BOOT_RECORD, BOOT_RECORD_WORDS + 1)])
    words = [found[BOOT_RECORD + 4 * index] for index in range(BOOT_RECORD_WORDS)]
    record, source = decode_boot_record(words), 'primary'
    if record is None and found[BACKUP_MARKER] == BACKUP_MAGIC:
        backup = probe.read_blocks([(BACKUP, BOOT_RECORD_WORDS)])
        record = decode_boot_record([backup[BACKUP + 4 * index] for index in range(BOOT_RECORD_WORDS)])
        source = 'backup'
    if record is None:
        return {'source': 'invalid', 'words': [f'0x{word:08x}' for word in words]}
    return {'source': source, **record}


def loader_copying(record: dict) -> bool:
    """Whether the loader was copying an app when the record was read: then it has no USB, and shouldn't be stopped."""
    return bool(record.get('boot_flags', 0) & LOADER_ENGINE)


def take_dump(probe: Probe) -> dict:
    """Everything above as JSON-ready data. Halts the core at the end and lets it run again."""
    kind, problems = probe.chip.kind, []
    dump: dict = {'board': probe.board.name, 'kind': kind, 'probe': str(probe.info), 'problems': problems}
    try:
        addresses = REGISTERS[kind]
        words = probe.read_words(addresses.values())
        dump['registers'] = {name: f'0x{words[address]:08x}' for name, address in addresses.items()}
        dump['reset_causes'] = reset_causes(kind, words[addresses['reset_flags']])
        dump['lockup'] = bool(words[SCB['dhcsr']] & S_LOCKUP)
        dump['watchdog_stops_in_halt'] = bool(words[addresses['dbgmcu_freeze']] & WATCHDOG_FREEZE[kind])
    except SwdError as error:
        problems.append(f'registers: {error}')
    if kind == 'h723':
        try:
            dump['boot_record'] = read_boot_record(probe)
        except SwdError as error:
            problems.append(f'boot record: {error}')
    if loader_copying(dump.get('boot_record', {})):
        problems.append('core registers: the loader is copying an app, so the core was not halted')
        return dump
    try:
        registers, text = probe.core_registers()
        dump['core'] = {name.lower(): f'0x{value:08x}' for name, value in registers.items()}
        if 'PC' not in registers:
            problems.append('core registers: no PC in the programmer\'s output')
            dump['core_output'] = text[-2000:]
    except SwdError as error:
        problems.append(f'core registers: {error}')
    return dump


def summarize(dump: dict) -> str:
    """One line for the run's log."""
    parts = []
    if 'core' in dump and 'pc' in dump['core']:
        parts.append(f"PC {dump['core']['pc']}" + (', locked up' if dump.get('lockup') else ''))
    if 'registers' in dump:
        parts.append(f"CFSR {dump['registers']['cfsr']}")
        parts.append('reset flags ' + ('+'.join(dump['reset_causes']) or 'cleared'))
    record = dump.get('boot_record', {})
    if record.get('source') == 'invalid':
        parts.append('no valid boot record')
    elif record:
        crash = record.get('crash')
        parts.append(f"boot {record['boot_seq']}, {record['early_failures']} failed starts, "
                     + (f"last crash {crash['reason']} at {crash['pc']} in boot {crash['boot_seq']}" if crash
                        else 'no crash record'))
    return '; '.join([*parts, *(f'not read: {problem}' for problem in dump['problems'])])
