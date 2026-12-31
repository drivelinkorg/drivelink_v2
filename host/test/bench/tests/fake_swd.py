"""A stand-in for STM32_Programmer_CLI with ST-Link probes, for every offline test of SWD access."""
import os
from pathlib import Path
import subprocess
import tempfile
from unittest import mock

from bench.swd import CHIPS
from bench.tests.fakes import private_locks

H723_UID, F411_UID = '0123456789abcdef01234567', '0123456789abcdef89abcdef'  # the example inventory's


def private_bench(case):
    """A folder for one test, with the bench locks in it."""
    folder = tempfile.TemporaryDirectory()
    case.addCleanup(folder.cleanup)
    root = Path(folder.name).resolve()
    case.enterContext(mock.patch.dict(os.environ, private_locks(root)))
    return root


class FakeTarget:
    """An STM32 behind a probe: its unique ID, readable words and the bytes written to its flash."""

    def __init__(self, kind, uid, memory=None):
        self.chip, self.uid = CHIPS[kind], uid
        self.memory = dict(memory or {})
        for index in range(3):
            word = bytes.fromhex(uid)[4 * index:4 * index + 4]
            self.memory[self.chip.uid_address + 4 * index] = int.from_bytes(word, 'little')
        self.flash = {}  # address -> bytes, by write
        self.erased = []
        self.resets = 0
        self.halted = False
        self.reset_in_halt = False  # its watchdog resets it, and the core runs on, during the long read of a held halt


class FakeProgrammer:
    """Call it like `subprocess.run`. `targets` has one entry for each probe; None is a probe with no board."""

    def __init__(self, *targets, serial='000000000001'):
        self.targets, self.serial = list(targets), serial
        self.calls = []  # the arguments after the program, for every call
        self.shift = 0  # this many of the next reads come back shifted by four words
        self.fail = None  # a function (arguments) -> error text or None
        self.fail_at = None  # a function (command, values) -> error text; what came before it has taken effect
        self.on_call = None  # a function (arguments), before a call takes effect

    def commands(self, flag):
        return [call for call in self.calls if flag in call]

    def __call__(self, argv, **_kwargs):
        arguments = [str(argument) for argument in argv[1:]]
        self.calls.append(arguments)
        if self.on_call:
            self.on_call(arguments)
        error = self.fail(arguments) if self.fail else None
        if error:
            return subprocess.CompletedProcess(argv, 1, f'Error: {error}\n', '')
        if arguments[0] == '-l':
            assert arguments == ['-l', 'st-link-only'], arguments  # the only listing that touches no board
            return subprocess.CompletedProcess(argv, 0, self.listing(), '')
        options = dict(option.split('=', 1) for option in arguments[1:6] if '=' in option)
        assert arguments[0] == '-c' and options['port'] == 'SWD' and 'sn' not in options, arguments
        index = int(options['index'])
        target = self.targets[index] if index < len(self.targets) else None
        if target is None:
            return subprocess.CompletedProcess(argv, 1, 'Error: Unable to get core ID\nError: No STM32 target found!\n', '')
        out = (f'ST-LINK SN  : {self.serial}\nST-LINK FW  : V2J38S7\nVoltage     : 3.27V\n'
               f'Connect mode: {options["mode"]}\nDevice ID   : 0x{target.chip.device_id:X}\n')
        actions = arguments[5:]
        assert options['mode'] == ('NORMAL' if {'-w', '-w32', '-e'} & set(actions) else 'HOTPLUG'), arguments
        printed, error = self.run(target, actions)
        return subprocess.CompletedProcess(argv, 1 if error else 0, out + printed, '')

    def listing(self):
        if not self.targets:
            return '===== STLink Interface =====\n\nError: No ST-Link detected!\n'
        return '-------- Connected ST-LINK Probes List --------\n\n' + ''.join(
            f'ST-Link Probe {index} :\n   ST-LINK SN  : {self.serial}\n   ST-LINK FW  : V2J38S7\n'
            '   Access Port Number  : -\n   Board Name  : \n' for index in range(len(self.targets)))

    def run(self, target, actions):
        out, position = [], 0
        shift, reading = 16 if self.shift else 0, False
        while position < len(actions):
            command, position, values = actions[position], position + 1, []
            while position < len(actions) and not actions[position].startswith('-'):
                values.append(actions[position])
                position += 1
            error = self.fail_at(command, values) if self.fail_at else None
            if error:
                return '\n'.join([*out, f'Error: {error}']) + '\n', True
            if command == '-r32':
                reading = True
                start, size = int(values[0], 0), int(values[1])
                words = [target.memory.get(start + shift + offset, 0) for offset in range(0, size, 4)]
                if target.halted and target.reset_in_halt and size > 1024:
                    target.halted = False
                    target.memory[0xE000EDF0] = target.memory[0xE000EDF0] & ~(1 << 17) | 1 << 25
                for row in range(0, len(words), 4):
                    out.append(f'0x{start + 4 * row:08X} : ' + ' '.join(f'{word:08X}' for word in words[row:row + 4]))
            elif command == '-w':
                assert values[0].endswith('.bin'), values  # the real one takes other formats' own addresses
                target.flash[int(values[1], 0)] = Path(values[0]).read_bytes()
            elif command == '-w32':
                target.memory[int(values[0], 0)] = int(values[1], 0)
            elif command == '-e':
                target.erased.append(' '.join(values))
            elif command == '-rst':
                target.resets += 1
                target.halted = False
            elif command in ('-halt', '-run'):
                target.halted = command == '-halt'
                dhcsr = target.memory.get(0xE000EDF0, 0)
                target.memory[0xE000EDF0] = dhcsr | 1 << 17 if target.halted else dhcsr & ~(1 << 17)
            elif command == '-coreReg':
                assert target.halted
                out += ['Core halted', *(f'{name:<9}= 0x{0x08020100 + index:08X}' for index, name in enumerate(values))]
        if reading and self.shift:
            self.shift -= 1
        return '\n'.join(out) + '\n', False
