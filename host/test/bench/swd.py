"""ST-Link access to the STM32 boards of the bench inventory, through `STM32_Programmer_CLI`.

A probe is chosen by the chip behind it, never by its serial number (hw_tests/D-27): the clones share one.
`open_probe` goes through the connected probes, reads each chip's device ID and 96-bit unique ID, and yields the
`Probe` whose chip is the inventory's board.

- **Locks.** Looking at a probe touches whichever board hangs on it, so the search holds the locks of every STM32
  board of the inventory. The locks of the others are released once the probe is found.
- **Refused always** (hw_tests/D-13): option bytes, read protection, mass erase. No method builds such a command, and
  `_check_actions` refuses every command that isn't listed.
- **A declared motor or driver supply** on any board refuses every connection, reads too, without `allow_powered`
  (hw_tests/D-51, hw_tests/D-63).
- **Before a write** the unique ID is read again over the same probe index.

A halted core says nothing about a watchdog, a stall or timing: no test takes such a verdict from here (hw_tests/D-24).
"""
from __future__ import annotations

from collections.abc import Callable, Iterable, Sequence
from contextlib import ExitStack, contextmanager, suppress
from dataclasses import dataclass
from pathlib import Path
import re
import subprocess
import time

from .inventory import MainBoard, inventory_path, list_boards, load_inventory
from .lock import OWNER_ENV, BenchLock, _require_resource_access, board_lock_path, workspace

# Measured with `swd_bench.py` in Part 2 of T3 on an ST-Link V2 clone: no wrong or failed read from 25 to 4000 kHz, and
# 20 flash and verify cycles of the loader and app at 4000 kHz without an error. A write at 25 kHz of a whole app would
# pass `WRITE_TIMEOUT_S`.
READ_KHZ = 950
WRITE_KHZ = 4000
# The clones shifted some reads by four words, so a read counts once two samples in a row agree.
AGREEING_READS = 2
READ_ATTEMPTS = 6
CONNECT_TIMEOUT_S = 40
WRITE_TIMEOUT_S = 180
# The programmer has no command that waits, and it lets the core run again when it disconnects. So a halt is held by a
# long read at a slow speed: 32 KB took 10.9 s on an H723, the connection included.
HOLD_KHZ = 25
HOLD_WORDS_PER_S = 780
DHCSR = 0xE000EDF0
S_HALT = 1 << 17
S_RESET_ST = 1 << 25  # the core was reset since DHCSR was last read

HOTPLUG = 'HOTPLUG'  # attaches without a reset or a halt
NORMAL = 'NORMAL'  # resets by software and halts, so the watchdog that the firmware starts isn't running


class SwdError(RuntimeError):
    """A probe or the programmer failed."""


class SwdRefused(SwdError):
    """The connection or the command isn't allowed; nothing was sent to a board."""


class ProbeNotFound(SwdError):
    """No connected probe reaches the board."""


@dataclass(frozen=True)
class Chip:
    kind: str
    name: str
    device_id: int  # DBGMCU_IDCODE DEV_ID, printed on connect
    uid_address: int  # UID_BASE in the vendored device headers
    flash_origin: int
    flash_bytes: int
    sectors: int
    retained: range = range(0)  # RAM that `Probe.program` may change: the H723's boot record page


CHIPS = {
    'h723': Chip('h723', 'STM32H723', 0x483, 0x1FF1E800, 0x08000000, 0x100000, 8, range(0x38000000, 0x38001000)),
    'f411': Chip('f411', 'STM32F411', 0x431, 0x1FFF7A10, 0x08000000, 0x80000, 8),
}

CORE_REGISTERS = ('PC', 'LR', 'MSP', 'PSP', 'XPSR')

# The programmer's commands that this module sends, with the arguments each may have. Everything else, option bytes
# and read protection first of all, is refused before the programmer starts.
_HEX = re.compile(r'0x[0-9a-fA-F]{1,8}')
_COUNT = re.compile(r'[0-9]{1,7}')
_ALLOWED = frozenset({'-r32', '-w', '-v', '-w32', '-e', '-rst', '-halt', '-run', '-coreReg'})

_DEVICE_ID = re.compile(r'^\s*Device ID\s*:\s*0x([0-9a-fA-F]+)', re.MULTILINE)
_WORDS = re.compile(r'^\s*0x([0-9a-fA-F]{8})\s*:\s*((?:(?:0x)?[0-9a-fA-F]{8}[ \t]*)+)\r?$', re.MULTILINE)
_PROBE = re.compile(r'^\s*ST-Link Probe (\d+)', re.MULTILINE)
_REGISTER = re.compile(r'^\s*(' + '|'.join(CORE_REGISTERS) + r')\s*[:=]\s*(?:0x)?([0-9a-fA-F]{1,8})\b',
                       re.MULTILINE | re.IGNORECASE)


@dataclass(frozen=True)
class ProbeInfo:
    index: int
    serial: str
    firmware: str

    def __str__(self):
        return f'probe {self.index} (serial {self.serial or "unknown"}, {self.firmware or "unknown firmware"})'


def parse_probes(text: str) -> list[ProbeInfo]:
    """The probes that `-l st-link-only` lists."""
    starts = list(_PROBE.finditer(text))
    found = []
    for position, start in enumerate(starts):
        end = starts[position + 1].start() if position + 1 < len(starts) else len(text)
        fields = {}
        for line in text[start.end():end].splitlines():
            key, separator, value = line.partition(':')
            if separator:
                fields[key.strip().upper()] = value.strip()
        found.append(ProbeInfo(int(start[1]), fields.get('ST-LINK SN', ''), fields.get('ST-LINK FW', '')))
    return found


def parse_device_id(text: str) -> int | None:
    match = _DEVICE_ID.search(text)
    return int(match[1], 16) if match else None


def parse_words(text: str) -> dict[int, int]:
    """Address to value of every 32-bit word that `-r32` printed; a line holds up to four."""
    found = {}
    for address, values in _WORDS.findall(text):
        for offset, value in enumerate(values.split()):
            found[int(address, 16) + 4 * offset] = int(value, 16)
    return found


def parse_registers(text: str) -> dict[str, int]:
    return {name.upper(): int(value, 16) for name, value in _REGISTER.findall(text)}


def uid_text(words: Sequence[int]) -> str:
    """The unique ID as the firmware and the inventory write it: its bytes in memory order."""
    return b''.join(word.to_bytes(4, 'little') for word in words).hex()


def resolve_programmer(override: str | None = None) -> str:
    try:
        return str(workspace.require('stm32.programmer', override=override))
    except (workspace.WorkspaceError, RuntimeError) as error:
        raise SwdError(f'STM32_Programmer_CLI not found: {error}') from error


def _check_actions(chip: Chip, actions: Sequence[str]) -> None:
    """Refuse a command line with anything but the listed commands, aimed at the allowed memory."""
    groups: list[list[str]] = []
    for token in actions:
        if token.startswith('-'):
            groups.append([token])
        elif not groups:
            raise SwdRefused(f'SWD command starts with an argument: {token}')
        else:
            groups[-1].append(token)
    for command, *arguments in groups:
        if command not in _ALLOWED:
            raise SwdRefused(f'SWD command {command} is not allowed (option bytes, read protection and mass erase '
                             'never are, hw_tests/D-13)')
        ok = {
            '-r32': lambda a: len(a) == 2 and _HEX.fullmatch(a[0]) and _COUNT.fullmatch(a[1]),
            # Only a .bin goes to the address given here; a .hex, .elf or .s19 brings its own.
            '-w': lambda a: len(a) == 2 and a[0].lower().endswith('.bin') and _in_flash(chip, a[1], Path(a[0]).stat().st_size),
            '-w32': lambda a: len(a) == 2 and _HEX.fullmatch(a[0]) and int(a[0], 0) in chip.retained
            and int(a[0], 0) % 4 == 0 and _HEX.fullmatch(a[1]),
            '-e': lambda a: _some_sectors(chip, a),
            '-coreReg': lambda a: a and set(a) <= set(CORE_REGISTERS),  # a name reads; NAME=value would write
        }.get(command, lambda a: not a)(arguments)
        if not ok:
            raise SwdRefused(f'SWD command {command} {" ".join(arguments)} is outside what a {chip.name} allows')


def _some_sectors(chip: Chip, arguments: Sequence[str]) -> bool:
    """One sector (`3`) or a range (`[0 1]`), never all of them."""
    span = re.fullmatch(r'\[(\d) (\d)\]', ' '.join(arguments))
    if span:
        first, last = int(span[1]), int(span[2])
        return first < last < chip.sectors and last - first + 1 < chip.sectors
    return len(arguments) == 1 and re.fullmatch(r'\d', arguments[0]) is not None and int(arguments[0]) < chip.sectors


def _in_flash(chip: Chip, address: str, size: int) -> bool:
    if not _HEX.fullmatch(address):
        return False
    start = int(address, 0)
    return size > 0 and chip.flash_origin <= start and start + size <= chip.flash_origin + chip.flash_bytes


class _Link:
    """The programmer on one probe index, before it is known which board hangs there."""

    def __init__(self, info: ProbeInfo, programmer: str, run: Callable, log, sleep: Callable):
        self.info, self.programmer, self._run, self._log, self._sleep = info, programmer, run, log, sleep

    def call(self, chip: Chip | None, mode: str, freq_khz: int, actions: Sequence[str] = (), *,
             timeout: float = CONNECT_TIMEOUT_S) -> str:
        if actions:
            assert chip is not None
            _check_actions(chip, actions)
        return _invoke(self._run, [self.programmer, '-c', 'port=SWD', f'freq={freq_khz}', f'index={self.info.index}',
                                   f'mode={mode}', *actions], self._log, timeout)

    def read(self, chip: Chip, blocks: Sequence[tuple[int, int]], freq_khz: int) -> dict[int, int]:
        """The words of each (address, word count) block, once two samples in a row agree."""
        wanted = [address + 4 * index for address, count in blocks for index in range(count)]
        actions = [token for address, count in blocks for token in ('-r32', f'0x{address:08x}', str(4 * count))]
        previous, matches, problem = None, 0, 'the samples never agreed'
        for attempt in range(READ_ATTEMPTS):
            try:
                found = parse_words(self.call(chip, HOTPLUG, freq_khz, actions))
                if not all(address in found for address in wanted):
                    raise SwdError('the programmer printed no value for some addresses')
            except SwdRefused:
                raise
            except SwdError as error:
                problem = str(error)
                if attempt + 1 < READ_ATTEMPTS:
                    self._sleep(0.5)
                continue
            sample = {address: found[address] for address in wanted}
            matches = matches + 1 if sample == previous else 1
            previous = sample
            if matches >= AGREEING_READS:
                return sample
        raise SwdError(f'SWD read of {", ".join(f"0x{address:08x}" for address, _ in blocks)} failed over '
                       f'{self.info}: {problem}')

    def uid(self, chip: Chip, freq_khz: int = READ_KHZ) -> str:
        words = self.read(chip, [(chip.uid_address, 3)], freq_khz)
        return uid_text([words[chip.uid_address + 4 * index] for index in range(3)])


def _invoke(run: Callable, argv: list[str], log, timeout: float) -> str:
    if log is not None:
        log.write(f'$ {subprocess.list2cmdline(argv)}\n')
    try:
        done = run(argv, capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise SwdError(f'STM32_Programmer_CLI: {error}') from error
    if log is not None:
        log.write(done.stdout + done.stderr)
        log.flush()
    if done.returncode != 0:
        lines = [line.strip() for line in (done.stdout + '\n' + done.stderr).splitlines()]
        errors = [line for line in lines if line.lower().startswith('error')]
        raise SwdError(f'STM32_Programmer_CLI exited {done.returncode}: '
                       + ('; '.join(errors[-3:]) or ' '.join(line for line in lines if line)[-300:]))
    return done.stdout


class Probe:
    """The probe of one inventory board. Made by `open_probe`, valid while its context is open."""

    def __init__(self, board: MainBoard, link: _Link):
        self.board, self.chip, self._link = board, CHIPS[board.kind], link
        self.info = link.info

    def read_blocks(self, blocks: Sequence[tuple[int, int]], *, freq_khz: int | None = None) -> dict[int, int]:
        """Words by address, from (address, word count) blocks. The core keeps running."""
        return self._link.read(self.chip, blocks, freq_khz or READ_KHZ)

    def read_words(self, addresses: Iterable[int], *, freq_khz: int | None = None) -> dict[int, int]:
        return self.read_blocks([(address, 1) for address in dict.fromkeys(addresses)], freq_khz=freq_khz)

    def sample(self, address: int, count: int, freq_khz: int) -> dict[int, int]:
        """One read that nothing confirms, to measure how often such a read is wrong."""
        return parse_words(self._link.call(self.chip, HOTPLUG, freq_khz, ['-r32', f'0x{address:08x}', str(4 * count)]))

    def verify_board(self) -> None:
        """Refuse unless the inventory's board is still behind this probe: a cable may have moved."""
        found = parse_device_id(self._link.call(None, HOTPLUG, READ_KHZ))
        uid = self._link.uid(self.chip) if found == self.chip.device_id else None
        if uid != self.board.device_id:
            raise SwdRefused(f'{self.info} no longer reaches board {self.board.name!r} '
                             f'({f"unique ID {uid}" if uid else _device_text(found)}); nothing was written')

    def program(self, writes: Sequence[tuple[Path, str | int]], *, retained: Sequence[tuple[int, int]] = (),
                freq_khz: int | None = None) -> None:
        """Write and verify each (.bin file, address) in order, set the `retained` (address, word) pairs, then reset.

        The programmer erases the sectors that a write touches, and no others. The core stays halted from the first
        write to the reset, so the boot loader sees all of it or, after a cut, the sectors as they were left.
        """
        actions = []
        for path, address in writes:
            actions += ['-w', str(path), address if isinstance(address, str) else f'0x{address:08x}', '-v']
        for address, word in retained:
            actions += ['-w32', f'0x{address:08x}', f'0x{word:08x}']
        if not writes:
            raise SwdRefused('nothing to write')
        self._write([*actions, '-rst'], freq_khz)

    def erase_sectors(self, first: int, last: int, *, freq_khz: int | None = None) -> None:
        """Erase the sectors `first` to `last` and nothing else, then reset."""
        span = [str(first)] if first == last else [f'[{first}', f'{last}]']
        self._write(['-e', *span, '-rst'], freq_khz)

    def _write(self, actions: Sequence[str], freq_khz: int | None) -> None:
        _check_actions(self.chip, actions)  # before the board is touched
        self.verify_board()
        self._link.call(self.chip, NORMAL, freq_khz or WRITE_KHZ, actions, timeout=WRITE_TIMEOUT_S)

    def core_registers(self) -> tuple[dict[str, int], str]:
        """PC, LR, the stack pointers and PSR with the programmer's output. **Halts the core** and lets it run again."""
        try:
            text = self._link.call(self.chip, HOTPLUG, READ_KHZ, ['-halt', '-coreReg', *CORE_REGISTERS, '-run'])
        except SwdError:
            # The programmer may have stopped between the halt and the run.
            with suppress(SwdError):
                self.resume()
            raise
        return parse_registers(text), text

    def held_halt(self, seconds: float, addresses: Iterable[int] = ()) -> tuple[list[int], dict[int, int]]:
        """**Halt the core** for about `seconds` in one session, then let it run again. For measurements only.

        Returns DHCSR as read before and after the wait, and the words at `addresses` as read in the halt.
        """
        words = max(1, min(round(seconds * HOLD_WORDS_PER_S), self.chip.flash_bytes // 4))
        read = lambda address, count=1: ['-r32', f'0x{address:08x}', str(4 * count)]
        wanted = list(addresses)
        actions = ['-halt', *read(DHCSR), *(token for address in wanted for token in read(address)),
                   *read(self.chip.flash_origin, words), *read(DHCSR), '-run']
        try:
            text = self._link.call(self.chip, HOTPLUG, HOLD_KHZ, actions, timeout=seconds * 2 + CONNECT_TIMEOUT_S)
        except SwdError:
            with suppress(SwdError):
                self.resume()
            raise
        dhcsr = [int(values.split()[0], 16) for address, values in _WORDS.findall(text) if int(address, 16) == DHCSR]
        found = parse_words(text)
        if len(dhcsr) != 2 or not all(address in found for address in wanted):
            raise SwdError('the programmer printed no value for some addresses')
        return dhcsr, {address: found[address] for address in wanted}

    def resume(self) -> None:
        self._link.call(self.chip, HOTPLUG, READ_KHZ, ['-run'])

    def reset(self) -> None:
        """A reset by software: no real reset pin, watchdog or power-up (hw_tests/D-10)."""
        self._link.call(self.chip, HOTPLUG, READ_KHZ, ['-rst'])


def _device_text(device_id: int | None) -> str:
    if device_id is None:
        return 'no device ID'
    chip = next((chip for chip in CHIPS.values() if chip.device_id == device_id), None)
    return chip.name if chip else f'device ID 0x{device_id:03x}'


def stm32_boards(path: Path) -> dict[str, MainBoard]:
    """The inventory's STM32 boards by kind; the inventory allows one of each."""
    return {entry.kind: entry.main for entry in list_boards(path) if entry.main is not None and entry.kind in CHIPS}


def powered_boards(path: Path) -> list[str]:
    """The boards whose inventory entry declares a motor or a driver supply."""
    return [entry.name for entry in list_boards(path)
            if entry.main is not None and load_inventory(path, entry.name).is_powered()]


def list_probes(programmer: str, *, run: Callable = subprocess.run, log=None) -> list[ProbeInfo]:
    """The connected probes. `st-link-only` touches no board, so this needs no lock."""
    return parse_probes(_invoke(run, [programmer, '-l', 'st-link-only'], log, CONNECT_TIMEOUT_S))


def _find(board: MainBoard, programmer: str, run: Callable, log, sleep: Callable) -> Probe:
    chip, seen = CHIPS[board.kind], []
    for info in list_probes(programmer, run=run, log=log):
        link = _Link(info, programmer, run, log, sleep)
        try:
            device_id = parse_device_id(link.call(None, HOTPLUG, READ_KHZ))
            if device_id != chip.device_id:
                seen.append(f'{info} reaches {_device_text(device_id)}')
                continue
            uid = link.uid(chip)
        except SwdError as error:
            seen.append(f'{info}: {error}')
            continue
        if uid == board.device_id:
            return Probe(board, link)
        seen.append(f'{info} reaches another {chip.name} (unique ID {uid})')
    raise ProbeNotFound(f'no ST-Link reaches board {board.name!r} ({chip.name}, {board.device_id}): '
                        + ('; '.join(seen) or 'no probe is connected')
                        + f'. Wire a probe\'s SWDIO, SWCLK and GND to {board.name!r} (docs/bench.md, "ST-Link")')


@contextmanager
def open_probe(kind: str, *, inventory: Path | str | None = None, programmer: str | None = None,
               allow_powered: bool = False, command: str = 'swd', log=None, run: Callable = subprocess.run,
               sleep: Callable = time.sleep):
    """Find the probe of the inventory's `kind` board and hold that board's lock while it is used.

    Locks that this process, or the runner that started it, already holds are used and kept.
    """
    if kind not in CHIPS:
        raise SwdRefused(f'no SWD access to a {kind} board')
    path = inventory_path(inventory)
    if not path.is_file():
        raise SwdRefused(f'ST-Link finds a board by the unique ID in the inventory, and {path} does not exist')
    boards = stm32_boards(path)
    if kind not in boards:
        raise SwdRefused(f'{path} has no {kind} entry; its device_id is what identifies the board behind a probe')
    powered = powered_boards(path)
    if powered and not allow_powered:
        raise SwdRefused(f'the inventory declares a motor or driver supply on {", ".join(powered)}: a halt keeps the '
                         'motor outputs at their last value. Turn it off and say so in the inventory; or, with the '
                         'user\'s yes, pass --allow-powered to a command that has it (hw_tests/D-51)')
    programmer = resolve_programmer(programmer) if run is subprocess.run else programmer or 'programmer'
    with ExitStack() as target:
        with ExitStack() as others:
            for other in sorted(boards, reverse=True):  # the H723 is a main: its lock comes before an aux's
                lock_path = board_lock_path(other)
                if _require_resource_access(lock_path, OWNER_ENV) is None:
                    (target if other == kind else others).enter_context(BenchLock(lock_path, command=command))
            probe = _find(boards[kind], programmer, run, log, sleep)
        yield probe
