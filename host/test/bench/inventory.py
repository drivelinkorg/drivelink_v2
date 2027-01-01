"""Parse and validate the bench file (bench.local.toml): the boards, and the harnesses that wire them.

A main's entry holds its loose pins and equipment. `[harness.<name>]` holds the lines of one harness and whether it
is wired now (hw_tests/D-87). `docs/bench.example.toml` is the template.
"""
from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass, field, replace
import hashlib
import json
from pathlib import Path
import re
import tomllib

from . import h723_pins
from .endpoints import find_port
from .lock import workspace

KNOWN_TAGS = frozenset({'bare', 'aux-pair', 'fixture', 'imu', 'motor', 'servo'})
HARNESS_TAGS = frozenset({'aux-pair', 'fixture'})  # follow from the lines of the wired harness
# Fixture `RESET_TARGET` ids per bound board (Fixture Protocol v4): the S3 main and aux EN lines and the
# WeAct H723 NRST (M9c, multi_controller/D-149).
FIXTURE_RESET_TARGETS = {'main': 0, 'aux': 1, 'h723': 2}
RESET_BOARDS = {'esp32s3': 'main', 'h723': 'h723'}  # the name of a main in that table, by its kind
H723_FIXTURE_LED_PIN = 26
_DEVICE_ID_RE = re.compile(r'^[0-9a-fA-F]{12}$')
_H723_UID_RE = re.compile(r'^[0-9a-fA-F]{24}$')
_BOARD_ID_RE = re.compile(r'^[0-9a-fA-F]{16}$')
FLASH_METHODS = {'esp32s3': 'esptool', 'h723': 'dfu', 'f411': 'dfu'}
H723_USB_ID = (0x1209, 0x0010)
# The F411 aux skeleton (aux_controller/targets/stm32f411, phase 9a): a pid.codes test PID of its own.
F411_USB_ID = (0x1209, 0x000F)
_STM32_USB_IDS = {'h723': H723_USB_ID, 'f411': F411_USB_ID}
_DFU_SERIAL_RE = re.compile(r'^[0-9a-fA-F]{12}$')
_H723_PIN_RE = re.compile(r'P[A-E](?:[0-9]|1[0-5])')
_MAX_GPIO = 48
# Mirrors the S3 devkit's board table (hwcaps/defs/boards/esp32s3_devkit.yaml,
# docs/boards/esp32s3_devkit.md): pins no module may claim (nonexistent 22-25,
# USB 19-20, flash/PSRAM 26-37, UART0 43-44). A unit test keeps the two in step.
RESERVED_GPIOS = frozenset({19, 20, *range(22, 38), 43, 44})
# The signal maps that the measured cases know, by the kind of main: harness v1 of the S3, and the H723's of M10b.
FIXTURE_ROLE_PINS = {
    'esp32s3': {'pwm': 39, 'dir': 40, 'servo': 16, 'enc_a': 17, 'enc_b': 18},
    'h723': {'pwm': 'PD14', 'dir': 'PC2', 'pwm_b': 'PD15', 'servo': 'PA3', 'enc_a': 'PE9', 'enc_b': 'PA9'},
}
HARNESS_NAME_RE = re.compile(r'[a-z0-9-]+')
_HARNESS_KEYS = frozenset({'wired', 'note'})
_LINE_KEYS = ('fixture_roles', 'reset_target', 'led', 'aux')  # of a board in a harness

# The aux boards (hw_tests/D-96). An F411 is an entry like a main's, with its CDC port as the console. The S3 aux has an
# entry of its own kind. Its I2C address is one of two (its strap); the F411 has four, 0x30 plus its straps PB0 (+1) and
# PB1 (+2) (aux_controller/D-14), clear of the S3's and of the F411's ROM bootloader at 0x39 (AN2606).
S3_AUX = 's3-aux'
AUX_KINDS = ('f411', S3_AUX)
S3_I2C_NODES = (0x28, 0x29)
F411_I2C_NODES = range(0x30, 0x34)
_S3_AUX_KEYS = frozenset({'kind', 'console', 'device_id', 'node', 'note'})


class PortUnavailable(RuntimeError):
    """The USB endpoint is absent and may be re-enumerating."""


@dataclass(frozen=True)
class PortSpec:
    role: str
    usb_serial: str | None = None
    port: str | None = None
    usb_id: tuple[int, int] | None = None

    def resolve(self) -> str:
        """Resolve the serial port name via USB serial number or explicit port."""
        if self.usb_serial is not None:
            resolved = find_port(self.usb_serial, self.usb_id) if self.usb_id else find_port(self.usb_serial)
            if resolved is None:
                raise PortUnavailable(
                    f'serial port for {self.role!r} (usb_serial={self.usb_serial!r}) not found'
                )
            return resolved
        assert self.port is not None
        return self.port


@dataclass(frozen=True)
class MainBoard:
    device_id: str
    protocol: PortSpec
    kind: str = 'esp32s3'
    flash: str = 'esptool'
    name: str = 'main'
    dfu_serial: str | None = None  # the F411's ROM DFU serial as `STM32_Programmer_CLI -l usb` lists it


@dataclass(frozen=True)
class AuxBoard:
    name: str  # its entry in `[boards]`
    kind: str  # one of AUX_KINDS
    console: PortSpec
    device_id: str | None = None
    node: int | None = None  # the S3 aux's I2C address; the F411 says its own on its boot line


@dataclass(frozen=True)
class AuxLines:
    """The lines from a main to one aux, by role. The pins are the main's."""
    roles: dict[str, int]  # of h723_pins.AUX_ROLES: a bus is there with all of its lines or not at all
    # Pins wired to the aux's motor and encoder pins (aux_controller/D-10); the main never drives them.
    motor_roles: dict[str, int] = field(default_factory=dict)


@dataclass(frozen=True)
class BoardLines:
    """What a harness wires on one main. Pins are as the device takes them: GPIOs, or `hwcaps` codes of an STM32."""
    fixture_roles: dict[str, int] = field(default_factory=dict)
    reset_target: int | None = None
    led: int | None = None  # the Pico GPIO that reads the H723 loader LED (PE3), Fixture Protocol v3
    aux: dict[str, AuxLines] = field(default_factory=dict)  # by the aux's entry

    @property
    def uses_fixture(self) -> bool:
        return bool(self.fixture_roles) or self.reset_target is not None or self.led is not None

    @property
    def pins(self) -> frozenset[int]:
        return frozenset({*self.fixture_roles.values(),
                          *(pin for lines in self.aux.values() for pin in (*lines.roles.values(), *lines.motor_roles.values()))})


@dataclass(frozen=True)
class WiredHarness:
    """One `[harness.<name>]` of the bench file, wired or not."""
    name: str
    wired: bool
    boards: dict[str, BoardLines]
    note: str | None = None

    @property
    def uses_fixture(self) -> bool:
        return any(lines.uses_fixture for lines in self.boards.values())

    def holds(self) -> frozenset[str]:
        """Every board on it. The fixture isn't a board."""
        return frozenset({*self.boards, *(aux for lines in self.boards.values() for aux in lines.aux)})

    def shares(self, boards: Iterable[str], fixture: bool) -> list[str]:
        """What it has in common with a harness of these boards: names, `the fixture` last."""
        return [*sorted(self.holds().intersection(boards)), *(['the fixture'] if fixture and self.uses_fixture else [])]


@dataclass(frozen=True)
class Harness:
    """The pins of one main as they are now: its loose ones, and those of the wired harness that holds it."""
    unconnected: tuple[int, ...] = ()  # declared unconnected, without the pins of the wired harness (hw_tests/D-87)
    roles: dict[str, int] = field(default_factory=dict)
    fixture_roles: dict[str, int] = field(default_factory=dict)
    stm32_unconnected: tuple[str, ...] = ()  # the H723: pin names (`unconnected` and `roles` hold codes)
    aux: dict[str, AuxLines] = field(default_factory=dict)  # by the aux's entry
    name: str | None = None  # the wired harness that holds the board
    wired_pins: frozenset[int] = frozenset()  # every pin of the board on it


@dataclass(frozen=True)
class Equipment:
    tags: tuple[str, ...]
    driver_supply: bool = False
    motor: bool = False


@dataclass(frozen=True)
class FixtureSpec:
    usb_serial: str | None = None
    port: str | None = None
    board_id: str | None = None
    picoboot_serial: str | None = None
    reset_targets: dict[str, int] = field(default_factory=dict)
    led_pin: int | None = None  # `BoardLines.led`

    def reset_target_for(self, board: str) -> int:
        target = self.reset_targets.get(board)
        if target is None or FIXTURE_RESET_TARGETS.get(board) != target:
            raise ValueError(f'fixture has no supported reset binding for {board!r}')
        return target

    def resolve_port(self) -> str:
        """Resolve the fixture CDC port via USB serial number or explicit port."""
        return PortSpec(role='fixture', usb_serial=self.usb_serial, port=self.port).resolve()


@dataclass(frozen=True)
class Inventory:
    name: str
    path: Path
    sha256: str
    main: MainBoard
    auxes: dict[str, AuxBoard]  # every aux of the bench file, by its entry; `harness.aux` has the lines to the wired ones
    harness: Harness
    equipment: Equipment
    fixture: FixtureSpec | None = None

    def has_tag(self, tag: str) -> bool:
        return tag in self.equipment.tags

    def missing_tags(self, needs: Iterable[str]) -> list[str]:
        return [tag for tag in needs if tag not in self.equipment.tags]

    def missing_drive_roles(self, drives: Iterable[str]) -> list[str]:
        return [role for role in drives if role not in self.harness.roles]

    def pin_for(self, role: str) -> int:
        if role not in self.harness.roles:
            raise KeyError(f'harness role {role!r} is not declared in {self.path}')
        return self.harness.roles[role]

    def aux_of(self, kind: str) -> AuxBoard | None:
        """The aux of this kind; the file names one at most."""
        return next((aux for aux in self.auxes.values() if aux.kind == kind), None)

    def wired_auxes(self) -> list[AuxBoard]:
        """The auxes on the lines of the wired harness that holds this main."""
        return [self.auxes[name] for name in self.harness.aux]

    def fixture_pin_for(self, role: str) -> int:
        if role not in self.harness.fixture_roles:
            raise KeyError(f'no wired harness in {self.path} has the fixture role {role!r}')
        return self.harness.fixture_roles[role]

    def fixture_qualification_reasons(self, *, signals: bool = True) -> list[str]:
        reasons = self.unattended_pin_reasons(('dir_b',) if self.main.kind == 'h723' and signals else ())
        if self.fixture is None or self.fixture.board_id is None:
            reasons.append('missing [fixture] board identity in inventory')
        if self.main.kind == 'h723' and self.fixture is not None and (
                'h723' not in self.fixture.reset_targets or self.fixture.led_pin is None):
            reasons.append(f'missing reset_target and led of {self.main.name} in the wired harness')
        # Recovery needs only NRST and the LED (M9c), the measured cases the signals too.
        if signals and not self.harness.fixture_roles:
            reasons.append(f'missing fixture_roles of {self.main.name} in the wired harness')
        return reasons

    def pool_pins(self, eligible):
        return tuple(pin for pin in eligible if pin in self.harness.unconnected)

    def unattended_pin_reasons(self, roles):
        reasons = []
        missing = self.missing_drive_roles(roles)
        if missing:
            reasons.append('missing-harness-role: ' + ', '.join(missing))
        declared = [role for role in roles if role not in missing]
        reasons += self.wired_pin_reasons(self.pin_for(role) for role in declared)
        loose = [role for role in declared
                 if self.pin_for(role) not in (*self.harness.unconnected, *self.harness.wired_pins)]
        if loose:
            reasons.append('gpio-not-declared-unconnected: ' + ', '.join(loose))
        if self.is_powered() or {'motor', 'servo', 'imu'}.intersection(self.equipment.tags):
            reasons.append('inventory must declare an unpowered, unloaded bench')
        return reasons

    def wired_pin_reasons(self, pins: Iterable[int]) -> list[str]:
        """Why a case may not drive these pins as unconnected ones: the wired harness has them (hw_tests/D-53)."""
        taken = sorted(self.harness.wired_pins.intersection(pins))
        if not taken:
            return []
        names = ', '.join(f'GPIO{pin}' if self.main.kind == 'esp32s3' else h723_pins.name(pin) for pin in taken)
        return [f'wired-pin: {names} of {self.main.name} on the wired harness {self.harness.name!r}']

    def pool_reasons(self, eligible: Iterable[int], count: int) -> list[str]:
        """Why a case can't draw `count` pins from the pool `eligible`."""
        eligible = tuple(eligible)
        if len(self.pool_pins(eligible)) >= count:
            return []
        return [f'needs {count} eligible unconnected GPIOs for pool check', *self.wired_pin_reasons(eligible)]

    def is_powered(self) -> bool:
        return self.equipment.driver_supply or self.equipment.motor


def _require_table(parent: dict, key: str, ctx: str) -> dict:
    value = parent.get(key)
    if not isinstance(value, dict):
        raise ValueError(f'{ctx}: expected [{key}] table')
    return value


def _require_nonempty_str(value: object, ctx: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f'{ctx}: expected non-empty string')
    return value.strip()


def _require_bool(value: object, ctx: str) -> bool:
    if not isinstance(value, bool):
        raise ValueError(f'{ctx}: expected boolean')
    return value


def _require_gpio(value: object, ctx: str) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or not 0 <= value <= _MAX_GPIO:
        raise ValueError(f'{ctx}: expected GPIO integer 0..{_MAX_GPIO}')
    if value in RESERVED_GPIOS:
        raise ValueError(f'{ctx}: GPIO {value} is not a module pin of the S3 devkit (docs/boards/esp32s3_devkit.md)')
    return value


def _parse_port_spec(raw: object, default_role: str, ctx: str) -> PortSpec:
    if not isinstance(raw, dict):
        raise ValueError(f'{ctx}: expected port table')
    role = _require_nonempty_str(raw.get('role', default_role), f'{ctx}.role')
    usb_serial = raw.get('usb_serial')
    port = raw.get('port')
    if usb_serial is not None:
        usb_serial = _require_nonempty_str(usb_serial, f'{ctx}.usb_serial')
    if port is not None:
        port = _require_nonempty_str(port, f'{ctx}.port')
    if usb_serial is None and port is None:
        raise ValueError(f'{ctx}: supply usb_serial or port')
    return PortSpec(role=role, usb_serial=usb_serial, port=port)


@dataclass(frozen=True)
class BoardEntry:
    """One board that the inventory names, and where it is found."""
    name: str
    kind: str
    port: PortSpec
    note: str | None = None  # what the board can't report itself: its wiring, and what a run left on it
    main: MainBoard | None = None


def inventory_path(override: Path | str | None = None) -> Path:
    """The inventory to use: `override`, else the configured one, else bench.local.toml at the repository root."""
    try:
        return workspace.inventory_path(override)
    except workspace.WorkspaceError as exc:
        raise ValueError(str(exc)) from exc


def load_inventory(path: Path | str | None = None, board: str | None = None, *, of_kind: str = 'esp32s3') -> Inventory:
    """The bench as one main board has it: the entry named `board`, or without a name the one of the kind `of_kind`."""
    return read_bench(path).inventory(board, of_kind=of_kind)


def list_boards(path: Path | str) -> list[BoardEntry]:
    """Every board the bench file names, the aux and the fixture included, each from its own table."""
    bench = read_bench(path)
    boards = bench.data['boards']

    def note(table, ctx):
        return _require_nonempty_str(table['note'], f'{ctx}.note') if 'note' in table else None

    found = []
    for name, table in boards.items():
        main = bench.mains.get(name)
        if main is None:
            found.append(BoardEntry(name, bench.auxes[name].kind, bench.auxes[name].console, note(table, name)))
        else:
            bench.inventory(name)  # refuses an entry with bad pins or equipment
            found.append(BoardEntry(name, main.kind, main.protocol, note(table, name), main))
    if bench.fixture is not None:
        port = PortSpec('fixture', bench.fixture.usb_serial, bench.fixture.port)
        found.append(BoardEntry('fixture', 'fixture', port, note(bench.data['fixture'], 'fixture')))
    return found


def read_bench(path: Path | str | None = None) -> BenchFile:
    """Load the bench file (`inventory_path` when `path` is None) and check its boards, fixture and harnesses."""
    inv_path = inventory_path(path)
    raw_bytes = inv_path.read_bytes()
    try:
        data = tomllib.loads(raw_bytes.decode('utf-8'))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as exc:
        raise ValueError(f'{inv_path}: invalid TOML: {exc}') from exc
    name = _require_nonempty_str(_require_table(data, 'bench', str(inv_path)).get('name'), 'bench.name')
    _require_table(data, 'boards', str(inv_path))
    mains = _parse_mains(data)
    _refuse_old_layout(data, mains, inv_path)
    auxes = _parse_auxes(data, mains)
    fixture = _parse_fixture(data, inv_path) if 'fixture' in data else None
    return BenchFile(name, inv_path.resolve(), data, mains, auxes, fixture, _parse_harnesses(data, mains, auxes, fixture))


@dataclass(frozen=True)
class BenchFile:
    """The whole bench file, checked. `inventory` gives one main's view of it."""
    name: str
    path: Path
    data: dict  # as TOML gave it
    mains: dict[str, MainBoard]  # the F411 included
    auxes: dict[str, AuxBoard]  # the F411 too
    fixture: FixtureSpec | None  # its identity, without the lines of a harness
    harnesses: dict[str, WiredHarness]

    def harness_of(self, board: str) -> WiredHarness | None:
        """The wired harness that holds this board."""
        return next((found for found in self.harnesses.values() if found.wired and board in found.holds()), None)

    def inventory(self, board: str | None = None, *, of_kind: str = 'esp32s3') -> Inventory:
        main = (next((item for item in self.mains.values() if item.kind == of_kind), None) if board is None
                else self.mains.get(board))
        if main is None:
            raise ValueError(f'no bench board {board or of_kind!r}; choose from {", ".join(sorted(self.mains))}')
        held = self.harness_of(main.name)
        lines = held.boards.get(main.name, BoardLines()) if held else BoardLines()
        harness = _parse_loose_pins(self.data['boards'][main.name], main)
        if held:
            loose = tuple(pin for pin in harness.unconnected if pin not in lines.pins)
            harness = replace(
                harness, name=held.name, wired_pins=lines.pins, unconnected=loose,
                stm32_unconnected=tuple(pin for pin in harness.stm32_unconnected if h723_pins.code(pin) in loose),
                fixture_roles=lines.fixture_roles, aux=lines.aux)
        equipment = _parse_equipment(self.data['boards'][main.name], main)
        tags = [*equipment.tags, *(['fixture'] if lines.uses_fixture else []), *(['aux-pair'] if lines.aux else [])]
        fixture = None
        if self.fixture is not None and (main.kind == 'esp32s3' or lines.uses_fixture):
            targets = {} if lines.reset_target is None else {RESET_BOARDS[main.kind]: lines.reset_target}
            fixture = replace(self.fixture, reset_targets=targets, led_pin=lines.led)
        return Inventory(name=self.name, path=self.path, sha256=self._run_digest(main, held), main=main,
                         auxes=self.auxes, harness=harness, equipment=replace(equipment, tags=tuple(tags)), fixture=fixture)

    def _run_digest(self, main: MainBoard, held: WiredHarness | None) -> str:
        """SHA-256 of what a run of this board depends on, so an edit elsewhere leaves it unchanged: `[bench]`, the
        board's entry, the wired harness that holds it with the entries of that harness's other boards, and
        `[fixture]` if that harness uses it. Notes don't count.
        """
        tables, names = {'bench': self.data['bench']}, {main.name}
        if held:
            tables['harness'] = {held.name: self.data['harness'][held.name]}
            names |= held.holds()
            if held.uses_fixture:
                tables['fixture'] = self.data['fixture']
        return digest(dict(tables, boards={name: self.data['boards'][name] for name in names}))


def digest(tables: dict) -> str:
    """SHA-256 of parts of the bench file, whatever their order and format. Notes don't count, at any depth."""
    def strip(value):
        return {key: strip(item) for key, item in value.items() if key != 'note'} if isinstance(value, dict) else value

    canonical = json.dumps(strip(tables), sort_keys=True, separators=(',', ':'), default=str)
    return hashlib.sha256(canonical.encode('utf-8')).hexdigest()


def _parse_mains(data: dict) -> dict[str, MainBoard]:
    boards_tbl = data['boards']
    main_boards: dict[str, MainBoard] = {}
    for key in boards_tbl.keys() - {'aux'}:  # the old table, which `_refuse_old_layout` names
        ctx = f'boards.{key}'
        table = _require_table(boards_tbl, key, 'boards')
        if table.get('kind') == S3_AUX:
            continue
        kind = _require_nonempty_str(table.get('kind', 'esp32s3' if key == 'main' else None), f'{ctx}.kind')
        if kind not in FLASH_METHODS:
            raise ValueError(f'{ctx}.kind: expected {", ".join((*FLASH_METHODS, S3_AUX))}')
        flash = _require_nonempty_str(table.get('flash', FLASH_METHODS[kind]), f'{ctx}.flash')
        if flash != FLASH_METHODS[kind]:
            raise ValueError(f'{ctx}.flash: {kind} requires {FLASH_METHODS[kind]}')
        if any(other.kind == kind for other in main_boards.values()):
            raise ValueError(f'{ctx}: multiple {kind} boards share one bench resource')
        device_id = _require_nonempty_str(table.get('device_id'), f'{ctx}.device_id')
        stm32 = kind in _STM32_USB_IDS
        uid_pattern = _H723_UID_RE if stm32 else _DEVICE_ID_RE
        if not uid_pattern.fullmatch(device_id):
            raise ValueError(f'{ctx}.device_id: expected {24 if stm32 else 12} hex characters')
        protocol = _parse_port_spec(table.get('protocol'), key, f'{ctx}.protocol')
        if stm32:
            if not protocol.usb_serial or protocol.usb_serial.casefold() != device_id.casefold():
                raise ValueError(f'{ctx}.protocol: {kind.upper()} CDC USB serial must match device_id')
            protocol = replace(protocol, usb_id=_STM32_USB_IDS[kind])
        dfu_serial = table.get('dfu_serial')
        if dfu_serial is not None:
            if kind != 'f411' or not isinstance(dfu_serial, str) or not _DFU_SERIAL_RE.fullmatch(dfu_serial):
                raise ValueError(f'{ctx}.dfu_serial: an F411 entry may give its ROM DFU serial as 12 hex characters')
            dfu_serial = dfu_serial.upper()
        main_boards[key] = MainBoard(device_id.lower(), protocol, kind, flash, key, dfu_serial)

    listed = sorted(main_boards.values(), key=lambda item: item.name)
    for index, first in enumerate(listed):
        for second in listed[index + 1:]:
            for attr in ('usb_serial', 'port'):
                first_value, second_value = getattr(first.protocol, attr), getattr(second.protocol, attr)
                if first_value and second_value and first_value.casefold() == second_value.casefold():
                    raise ValueError(f'boards.{first.name} and boards.{second.name}: duplicate protocol {attr}')
    return main_boards


def _refuse_old_layout(data: dict, mains: dict[str, MainBoard], path: Path) -> None:
    """The layouts before hw_tests/D-87 and hw_tests/D-96: name the new place of each table that moved."""
    s3 = next((name for name, main in mains.items() if main.kind == 'esp32s3'), 'main')
    boards, harness = data['boards'], data.get('harness')
    moved = []
    if isinstance(harness, dict):
        moved += [(f'[harness] {key}', new) for key, new in (
            ('revision', 'gone'), ('unconnected', f'[boards.{s3}.harness] unconnected'),
            ('roles', f'[boards.{s3}.harness.roles]'), ('fixture_roles', f'[harness.<name>.{s3}] fixture_roles'))
            if key in harness]
    if 'equipment' in data:
        moved.append(('[equipment]', f'[boards.{s3}.equipment]'))
    if isinstance(data.get('fixture'), dict) and 'reset_targets' in data['fixture']:
        moved.append(('[fixture.reset_targets]', f'[harness.<name>.{s3}] reset_target'))
    for name, table in boards.items():
        if not isinstance(table, dict):
            continue
        if name == 'aux':
            moved.append(('[boards.aux]', f'[boards.{S3_AUX}], and for an F411 its own entry'))
            continue
        if 'fixture' in table:
            moved.append((f'[boards.{name}.fixture]', f'[harness.<name>.{name}] reset_target and led'))
        own = table.get('harness')
        moved += [(f'[boards.{name}.harness] {key}', f'[harness.<name>.{name}{new}')
                  for key, new in (('fixture_roles', '] fixture_roles'), ('aux_roles', '.aux.<aux>] roles'))
                  if isinstance(own, dict) and key in own]
    for name, table in harness.items() if isinstance(harness, dict) else ():
        for board, lines in table.items() if isinstance(table, dict) else ():
            moved += [(f'[harness.{name}.{board}] {key}', f'[harness.{name}.{board}.aux.<aux>] {new}')
                      for key, new in (('aux_roles', 'roles'), ('motor_roles', 'motor_roles'))
                      if isinstance(lines, dict) and key in lines]
    if moved:
        raise ValueError(f'{path}: the old layout of the bench file. Its tables moved (docs/bench.example.toml): '
                         + '; '.join(f'{old} -> {new}' for old, new in moved))


def _parse_auxes(data: dict, mains: dict[str, MainBoard]) -> dict[str, AuxBoard]:
    """Every board that can be an aux, by its entry: the F411's (aux_controller 9c), and the S3 aux's
    `[boards.<name>] kind = "s3-aux"`."""
    found = {}
    for name, table in data['boards'].items():
        if name in mains:
            board = mains[name]
            if board.kind == 'f411':
                found[name] = AuxBoard(name, board.kind, board.protocol, board.device_id)
            continue
        ctx = f'boards.{name}'
        unknown = sorted(set(table) - _S3_AUX_KEYS)
        if unknown:
            raise ValueError(f'{ctx}: unknown {", ".join(unknown)}; expected {", ".join(sorted(_S3_AUX_KEYS))}')
        if any(aux.kind == S3_AUX for aux in found.values()):
            raise ValueError(f'{ctx}: multiple {S3_AUX} boards share one bench resource')
        device_id = table.get('device_id')
        if device_id is not None and not (isinstance(device_id, str) and _DEVICE_ID_RE.fullmatch(device_id)):
            raise ValueError(f'{ctx}.device_id: expected 12 hex characters')
        node = table.get('node')
        if type(node) is not int or node not in S3_I2C_NODES:
            raise ValueError(f'{ctx}.node: expected the S3 aux\'s I2C address, 0x28 or 0x29')
        found[name] = AuxBoard(name, S3_AUX, _parse_port_spec(table.get('console'), name, f'{ctx}.console'),
                               device_id and device_id.lower(), node)
    return found


def _parse_fixture(data: dict, path: Path) -> FixtureSpec:
    table = _require_table(data, 'fixture', str(path))
    usb_serial = table.get('usb_serial')
    port = table.get('port')
    if usb_serial is not None:
        usb_serial = _require_nonempty_str(usb_serial, 'fixture.usb_serial')
    if port is not None:
        port = _require_nonempty_str(port, 'fixture.port')
    if usb_serial is None and port is None:
        raise ValueError('fixture: supply usb_serial or port')
    board_id = table.get('board_id')
    if board_id is not None:
        board_id = _require_nonempty_str(board_id, 'fixture.board_id')
        if not _BOARD_ID_RE.match(board_id):
            raise ValueError('fixture.board_id: expected 16 hex characters')
        board_id = board_id.lower()
    picoboot_serial = table.get('picoboot_serial')
    if picoboot_serial is not None:
        picoboot_serial = _require_nonempty_str(picoboot_serial, 'fixture.picoboot_serial')
    ids = [identity.lower() for identity in (usb_serial, board_id, picoboot_serial) if identity is not None]
    if any(not _BOARD_ID_RE.fullmatch(identity) for identity in ids) or len(set(ids)) > 1:
        raise ValueError('fixture serials and board_id must identify the same 16-hex Pico board')
    return FixtureSpec(usb_serial=usb_serial, port=port, board_id=ids[0] if ids else None,
                       picoboot_serial=picoboot_serial)


def _parse_stm32_pin(pin: object, ctx: str) -> int:
    if not isinstance(pin, str) or not _H723_PIN_RE.fullmatch(pin):
        raise ValueError(f'{ctx}: invalid STM32 pin {pin!r}')
    return h723_pins.code(pin)


def _parse_loose_pins(table: dict, main: MainBoard) -> Harness:
    """`[boards.<main>.harness]`: the pins that nothing but a harness uses, and the roles of the bare cases on them."""
    ctx = f'boards.{main.name}.harness'
    if main.kind == 'f411':
        if 'harness' in table:
            raise ValueError(f'{ctx}: the F411 drives no pin of its own (phase 9a)')
        return Harness()
    raw = _require_table(table, 'harness', f'boards.{main.name}')
    stm32 = main.kind == 'h723'
    parse_pin = _parse_stm32_pin if stm32 else _require_gpio
    if not set(raw) <= {'unconnected', 'roles'}:
        raise ValueError(f'{ctx}: expected only unconnected and roles, found {", ".join(sorted(raw))}')
    listed = raw.get('unconnected')
    if not isinstance(listed, list):
        raise ValueError(f'{ctx}.unconnected: expected a list of pins')
    unconnected = tuple(parse_pin(pin, f'{ctx}.unconnected[{index}]') for index, pin in enumerate(listed))
    if len(set(unconnected)) != len(unconnected):
        raise ValueError(f'{ctx}.unconnected: a pin is listed twice')
    taken = sorted(set(listed) & h723_pins.BOARD_PINS - h723_pins.TFT_SPI_PINS) if stm32 else ()
    if taken:
        raise ValueError(f'{ctx}.unconnected: {", ".join(taken)} are wired on the WeAct board (reserved or '
                         'board-used), not unconnected')
    # h723_uart_bench.py reads this table itself, and no harness holds its pins until hw_tests T13a.
    linked = sorted(set(listed) & set(map(str, dict(table.get('uart_link', {})).values()))) if stm32 else ()
    if linked:
        raise ValueError(f'{ctx}.unconnected: {", ".join(linked)} are wired, see [boards.{main.name}.uart_link]')
    roles = _parse_roles(raw.get('roles', {}), f'{ctx}.roles', parse_pin)
    # Bare roles of the H723 (multi_controller/D-159) are held as hwcaps pin codes, so the drive checks compare
    # them like the S3's GPIOs.
    for role, pin in roles.items() if stm32 else ():
        if pin not in unconnected:
            raise ValueError(f'{ctx}.roles.{role}: {h723_pins.name(pin)!r} is not declared in unconnected')
    return Harness(unconnected=unconnected, roles=roles, stm32_unconnected=tuple(listed) if stm32 else ())


def _parse_roles(raw: object, ctx: str, parse_pin) -> dict[str, int]:
    """A table of role = pin, each pin once."""
    if not isinstance(raw, dict):
        raise ValueError(f'{ctx}: expected a table of role = pin')
    roles: dict[str, int] = {}
    for key, value in raw.items():
        role = _require_nonempty_str(key, f'{ctx} key')
        pin = parse_pin(value, f'{ctx}.{role}')
        other = next((name for name, found in roles.items() if found == pin), None)
        if other:
            raise ValueError(f'{ctx}: {value} assigned to both {other!r} and {role!r}')
        roles[role] = pin
    return roles


def _parse_equipment(table: dict, main: MainBoard) -> Equipment:
    ctx = f'boards.{main.name}.equipment'
    if main.kind == 'f411' and 'equipment' not in table:
        return Equipment(('bare',))
    raw = _require_table(table, 'equipment', f'boards.{main.name}')
    tags_raw = raw.get('tags')
    if not isinstance(tags_raw, list) or not all(isinstance(t, str) and t.strip() for t in tags_raw):
        raise ValueError(f'{ctx}.tags: expected list of tag strings')
    tags = tuple(dict.fromkeys(t.strip() for t in tags_raw))
    unknown = [tag for tag in tags if tag not in KNOWN_TAGS]
    if unknown:
        raise ValueError(f'{ctx}.tags: unknown tag(s): {", ".join(unknown)}')
    given = [tag for tag in tags if tag in HARNESS_TAGS]
    if given:
        raise ValueError(f'{ctx}.tags: {", ".join(given)} follows from the wired [harness.<name>]; leave it out')
    found = Equipment(tags, _require_bool(raw.get('driver_supply'), f'{ctx}.driver_supply'),
                      _require_bool(raw.get('motor'), f'{ctx}.motor'))
    if main.kind != 'esp32s3' and tags != ('bare',):
        raise ValueError(f'{ctx}.tags: the {main.kind.upper()} takes only ["bare"]')
    if main.kind == 'f411' and (found.driver_supply or found.motor):
        raise ValueError(f'{ctx}: the F411 is bare and unpowered')
    return found


def _parse_harnesses(data: dict, mains: dict[str, MainBoard], auxes: dict[str, AuxBoard],
                     fixture: FixtureSpec | None) -> dict[str, WiredHarness]:
    """Every `[harness.<name>]`. The lines of an unwired one are checked too, and then ignored."""
    if 'harness' not in data:
        return {}
    for name in {*mains, *auxes} & _HARNESS_KEYS:
        raise ValueError(f'boards.{name}: no board can have this name, a key of [harness.<name>]')
    found: dict[str, WiredHarness] = {}
    for name, table in _require_table(data, 'harness', 'bench file').items():
        ctx = f'harness.{name}'
        if not HARNESS_NAME_RE.fullmatch(name):
            raise ValueError(f'{ctx}: a harness name is lower case letters, digits and "-"')
        if not isinstance(table, dict):
            raise ValueError(f'{ctx}: expected a table [{ctx}]')
        wired = _require_bool(table.get('wired'), f'{ctx}.wired')
        note = _require_nonempty_str(table['note'], f'{ctx}.note') if 'note' in table else None
        lines = {board: _parse_lines(raw, f'{ctx}.{board}', board, mains, auxes, fixture)
                 for board, raw in table.items() if board not in _HARNESS_KEYS}
        if not lines:
            raise ValueError(f'{ctx}: names no board')
        found[name] = WiredHarness(name, wired, lines, note)
    wired = [harness for harness in found.values() if harness.wired]
    for index, first in enumerate(wired):
        for second in wired[index + 1:]:
            shared = first.shares(second.holds(), second.uses_fixture)
            if shared:
                raise ValueError(f'harness.{first.name} and harness.{second.name} are both wired and share '
                                 f'{", ".join(shared)}; set wired = false for one')
    return found


def _parse_lines(raw: object, ctx: str, board: str, mains: dict[str, MainBoard], auxes: dict[str, AuxBoard],
                 fixture: FixtureSpec | None) -> BoardLines:
    if board in auxes:
        raise ValueError(f'{ctx}: {board} is on a harness as an aux, in the table `aux` of a main')
    if board not in mains:
        raise ValueError(f'{ctx}: the file has no main board {board!r}')
    kind = mains[board].kind
    if not isinstance(raw, dict) or not raw:
        raise ValueError(f'{ctx}: expected a table with lines')
    unknown = sorted(set(raw) - set(_LINE_KEYS))
    if unknown:
        raise ValueError(f'{ctx}: unknown {", ".join(unknown)}; expected {", ".join(_LINE_KEYS)}')
    if kind == 'esp32s3' and 'aux' in raw:
        raise ValueError(f'{ctx}: an aux on the S3 main comes with hw_tests T12')
    parse_pin = _parse_stm32_pin if kind == 'h723' else _require_gpio
    signals = raw.get('fixture_roles')
    if signals is not None and signals != FIXTURE_ROLE_PINS[kind]:
        raise ValueError(f'{ctx}.fixture_roles: the measured cases know only {FIXTURE_ROLE_PINS[kind]}')
    for key, wiring in (('reset_target', FIXTURE_RESET_TARGETS[RESET_BOARDS[kind]]),
                        ('led', H723_FIXTURE_LED_PIN if kind == 'h723' else None)):
        if key in raw and (type(raw[key]) is not int or raw[key] != wiring):
            raise ValueError(f'{ctx}.{key}: the {kind} ' + (f'has {key} = {wiring}' if wiring is not None else f'has no {key}'))
    found = BoardLines(_parse_roles(signals or {}, f'{ctx}.fixture_roles', parse_pin), raw.get('reset_target'),
                       raw.get('led'), _parse_aux_lines(raw.get('aux', {}), f'{ctx}.aux', auxes))
    if found.uses_fixture and (fixture is None or fixture.board_id is None):
        raise ValueError(f'{ctx}: lines to the fixture need the [fixture] Pico with a board_id or USB serial')
    # The auxes share the lines of one I2C bus, and nothing else.
    shared = {(role, pin) for lines in found.aux.values() for role, pin in lines.roles.items() if role in h723_pins.AUX_I2C_ROLES}
    pins = [*found.fixture_roles.values(), *(pin for _, pin in shared),
            *(pin for lines in found.aux.values() for role, pin in (*lines.roles.items(), *lines.motor_roles.items())
              if role not in h723_pins.AUX_I2C_ROLES)]
    twice = sorted({h723_pins.name(pin) for pin in pins if pins.count(pin) > 1})
    if twice:
        raise ValueError(f'{ctx}: {", ".join(twice)} is on more than one line')
    return found


def _parse_aux_lines(raw: object, ctx: str, auxes: dict[str, AuxBoard]) -> dict[str, AuxLines]:
    """`[harness.<name>.<main>.aux.<aux>]`: the main's side of the lines to each aux (hw_tests/D-96)."""
    if not isinstance(raw, dict):
        raise ValueError(f'{ctx}: expected a table for each aux')
    found = {}
    for name, table in raw.items():
        where = f'{ctx}.{name}'
        if name not in auxes:
            raise ValueError(f'{where}: the file has no aux {name!r}: an F411 entry, or one of the kind {S3_AUX}')
        if not isinstance(table, dict) or not {'roles'} <= set(table) <= {'roles', 'motor_roles'}:
            raise ValueError(f'{where}: expected roles and, if they are wired, motor_roles')
        found[name] = AuxLines(_parse_aux_roles(table['roles'], f'{where}.roles', auxes[name].kind),
                               _parse_motor_roles(table, f'{where}.motor_roles'))
    buses = {tuple(lines.roles[role] for role in h723_pins.AUX_I2C_ROLES) for lines in found.values()
             if h723_pins.AUX_I2C_ROLES[0] in lines.roles}
    if sum(bool(lines.motor_roles) for lines in found.values()) > 1:
        raise ValueError(f'{ctx}: the motor lines go to one aux, so only one has motor_roles')
    if len(buses) > 1:
        raise ValueError(f'{ctx}: the auxes share one I2C bus, so their {" and ".join(h723_pins.AUX_I2C_ROLES)} are the same pins')
    return found


def _parse_aux_roles(raw: object, ctx: str, kind: str) -> dict[str, int]:
    """The main's pins on the lines of one aux (M11, multi_controller/D-166): none of the board's own, except the
    camera header's PB8/PB9."""
    roles = _parse_roles(raw, ctx, _parse_stm32_pin)
    known = [role for role in h723_pins.AUX_ROLES if role != 'aux_boot0' or kind == 'f411']
    for role, pin in roles.items():
        if role not in known:
            raise ValueError(f'{ctx}.{role}: unknown role; expected one of {", ".join(known)}')
        if h723_pins.name(pin) in h723_pins.BOARD_PINS - h723_pins.CAMERA_I2C_PINS:
            raise ValueError(f'{ctx}.{role}: {h723_pins.name(pin)} is wired on the WeAct board')
    buses = [bus for bus in (h723_pins.AUX_SPI_ROLES, h723_pins.AUX_I2C_ROLES) if roles.keys() & set(bus)]
    missing = [role for bus in buses for role in bus if role not in roles]
    if missing or not buses:
        raise ValueError(f'{ctx}: missing {", ".join(missing) or "a bus"}; the lines are those of whole buses, '
                         f'{", ".join(h723_pins.AUX_SPI_ROLES)} or {", ".join(h723_pins.AUX_I2C_ROLES)}')
    # Only an S3 aux on I2C alone goes without its reset line: it sits beside another aux (aux_controller/D-22).
    if 'aux_nrst' not in roles and (kind != S3_AUX or h723_pins.AUX_SPI_ROLES in buses):
        raise ValueError(f'{ctx}: missing aux_nrst, the reset line of this aux')
    return roles


def _parse_motor_roles(raw: dict, ctx: str) -> dict[str, int]:
    """The main's pins on the aux's motor and encoder lines (aux_controller/D-10): all four or none."""
    roles = _parse_roles(raw.get('motor_roles', {}), ctx, _parse_stm32_pin)
    if 'motor_roles' in raw and set(roles) != set(h723_pins.MOTOR_ROLES):
        raise ValueError(f'{ctx} needs {", ".join(h723_pins.MOTOR_ROLES)}')
    for role, pin in roles.items():
        if h723_pins.name(pin) in h723_pins.BOARD_PINS:
            raise ValueError(f'{ctx}.{role}: {h723_pins.name(pin)} is wired on the WeAct board')
    return roles
