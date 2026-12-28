"""Parse and validate a bench inventory TOML file (bench.local.toml)."""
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
# Fixture `RESET_TARGET` ids per bound board (Fixture Protocol v4): the S3 main and aux EN lines and the
# WeAct H723 NRST (M9c, multi_controller/D-149).
FIXTURE_RESET_TARGETS = {'main': 0, 'aux': 1, 'h723': 2}
H723_FIXTURE_LED_PIN = 26
H723_FIXTURE_ROLE_PINS = {
    'pwm': 'PD14', 'dir': 'PC2', 'pwm_b': 'PD15', 'servo': 'PA3', 'enc_a': 'PE9', 'enc_b': 'PA9',
}
_DEVICE_ID_RE = re.compile(r'^[0-9a-fA-F]{12}$')
_H723_UID_RE = re.compile(r'^[0-9a-fA-F]{24}$')
_BOARD_ID_RE = re.compile(r'^[0-9a-fA-F]{16}$')
FLASH_METHODS = {'esp32s3': 'esptool', 'h723': 'dfu', 'f411': 'dfu'}
H723_USB_ID = (0x1209, 0x0010)
# The F411 aux skeleton (aux_controller/targets/stm32f411, phase 9a): a pid.codes test PID of its own.
F411_USB_ID = (0x1209, 0x000F)
_STM32_USB_IDS = {'h723': H723_USB_ID, 'f411': F411_USB_ID}
_DFU_SERIAL_RE = re.compile(r'^[0-9a-fA-F]{12}$')
_MAX_GPIO = 48
# Mirrors the S3 devkit's board table (hwcaps/defs/boards/esp32s3_devkit.yaml,
# docs/boards/esp32s3_devkit.md): pins no module may claim (nonexistent 22-25,
# USB 19-20, flash/PSRAM 26-37, UART0 43-44). A unit test keeps the two in step.
RESERVED_GPIOS = frozenset({19, 20, *range(22, 38), 43, 44})
HARNESS_V1_SIGNAL_PINS = {'pwm': 39, 'dir': 40, 'servo': 16, 'enc_a': 17, 'enc_b': 18}


# `[boards.aux]` keys for the S3 aux beside an F411 aux (aux_controller/D-22). The I2C addresses: the S3 aux's two (its strap)
# and the F411's four, 0x30 plus its straps PB0 (+1) and PB1 (+2) (aux_controller/D-14), clear of each other and of the F411's
# ROM bootloader at 0x39 (AN2606).
PEER_KEYS = frozenset({'peer_console', 'peer_node'})
S3_I2C_NODES = (0x28, 0x29)
F411_I2C_NODES = range(0x30, 0x34)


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
    console: PortSpec
    images: tuple[str, ...] = ()
    kind: str = 'esp32s3'  # the aux's MCU: the S3 devkit, or an inventory F411 entry (aux_controller 9c)
    board: str | None = None  # `[boards.aux] board`: the F411 entry whose CDC port is the console
    # With an F411 aux, the S3 aux beside it on the H723's I2C bus (aux_controller 9d, aux_controller/D-22): its console and
    # its I2C address, read only by aux_hil_bench.py --case pair.
    peer_console: PortSpec | None = None
    peer_node: int | None = None


@dataclass(frozen=True)
class Harness:
    revision: str
    unconnected: tuple[int, ...] = ()
    roles: dict[str, int] = field(default_factory=dict)
    fixture_roles: dict[str, int] = field(default_factory=dict)
    stm32_unconnected: tuple[str, ...] = ()  # the H723: pin names (`unconnected` and `roles` hold codes)
    aux_roles: dict[str, int] = field(default_factory=dict)  # the H723's aux harness (M11, multi_controller/D-166), pin codes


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
    led_pin: int | None = None  # Pico GPIO reading the H723 loader LED (PE3), Fixture Protocol v3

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
    aux: AuxBoard | None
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

    def aux_pin_for(self, role: str) -> int:
        """An H723 aux harness pin (`[boards.<h723>.harness.aux_roles]`) as its `hwcaps` code."""
        if role not in self.harness.aux_roles:
            raise KeyError(f'aux harness role {role!r} is not declared in {self.path}')
        return self.harness.aux_roles[role]

    def fixture_pin_for(self, role: str) -> int:
        if role not in self.harness.fixture_roles:
            raise KeyError(f'harness fixture role {role!r} is not declared in {self.path}')
        return self.harness.fixture_roles[role]

    def fixture_qualification_reasons(self, *, signals: bool = True) -> list[str]:
        reasons = self.unattended_pin_reasons(('dir_b',) if self.main.kind == 'h723' and signals else ())
        if self.fixture is None or self.fixture.board_id is None:
            reasons.append('missing [fixture] board identity in inventory')
        if self.main.kind == 'h723':
            # M9c recovery needs only NRST + LED; M10b measured signal runs also need fixture_roles.
            if self.fixture is not None and ('h723' not in self.fixture.reset_targets
                                             or self.fixture.led_pin is None):
                reasons.append(f'missing [boards.{self.main.name}.fixture] NRST and LED binding in inventory')
            if signals and not self.harness.fixture_roles:
                reasons.append(f'missing [boards.{self.main.name}.harness.fixture_roles] signal map in inventory')
            return reasons
        if self.harness.revision != 'v1' or self.harness.fixture_roles != HARNESS_V1_SIGNAL_PINS:
            reasons.append('missing Harness v1 fixture_roles signal map in inventory')
        return reasons

    def pool_pins(self, eligible):
        return tuple(pin for pin in eligible if pin in self.harness.unconnected)

    def unattended_pin_reasons(self, roles):
        reasons = []
        missing = self.missing_drive_roles(roles)
        if missing:
            reasons.append('missing-harness-role: ' + ', '.join(missing))
        wired = [role for role in roles if role not in missing
                 and self.pin_for(role) not in self.harness.unconnected]
        if wired:
            reasons.append('gpio-not-declared-unconnected: ' + ', '.join(wired))
        if self.is_powered() or {'motor', 'servo', 'imu'}.intersection(self.equipment.tags):
            reasons.append('inventory must declare an unpowered, unloaded bench')
        return reasons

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
    port: PortSpec | None  # None: the board is another entry (an F411 aux)
    note: str | None = None  # what the board can't report itself: its wiring, and what a run left on it
    main: MainBoard | None = None


def list_boards(path: Path | str) -> list[BoardEntry]:
    """Every board the inventory names, the aux and the fixture included, each from its own table."""
    data = tomllib.loads(Path(path).read_text(encoding='utf-8'))
    boards = _require_table(data, 'boards', str(path))

    def note(table, ctx):
        return _require_nonempty_str(table['note'], f'{ctx}.note') if 'note' in table else None

    found = []
    for name in boards:
        table = _require_table(boards, name, 'boards')
        if name != 'aux':
            main = load_inventory(path, name).main
            found.append(BoardEntry(name, main.kind, main.protocol, note(table, name), main))
        elif 'board' in table:
            found.append(BoardEntry(name, _require_nonempty_str(table['board'], 'boards.aux.board'), None, note(table, name)))
            peer, _ = _parse_aux_peer(table)
            if peer:
                found.append(BoardEntry('aux peer', 's3-aux', peer))
        else:
            console = _parse_port_spec(table.get('console'), 'aux-console', 'boards.aux.console')
            found.append(BoardEntry(name, 's3-aux', console, note(table, name)))
    if 'fixture' in data:
        table = _require_table(data, 'fixture', str(path))
        found.append(BoardEntry('fixture', 'fixture', _parse_port_spec(table, 'fixture', 'fixture'), note(table, 'fixture')))
    return found


def _without_notes(data: dict) -> dict:
    """The inventory without its notes, which change no wiring a run depends on."""
    def strip(table):
        return {key: value for key, value in table.items() if key != 'note'} if isinstance(table, dict) else table

    data = {key: strip(value) if key == 'fixture' else value for key, value in data.items()}
    return dict(data, boards={name: strip(table) for name, table in data['boards'].items()})


def _selected_digest(data: dict, main_board: MainBoard) -> str:
    """SHA-256 of the selected board's effective inventory, so editing one board leaves the other's unchanged.

    The S3 covers every table except other main boards. The H723 and the F411 cover `[bench]` and their own
    entry; the H723 also `[fixture]` when its entry binds the fixture (M9c) and `[boards.aux]` when it declares
    an aux harness (M11), with the F411 entry `[boards.aux] board` names (aux_controller 9c).
    Notes don't count.
    """
    data = _without_notes(data)
    boards = data['boards']
    if main_board.kind in ('h723', 'f411'):
        selected = {'bench': data['bench'], 'boards': {main_board.name: boards[main_board.name]}}
        if 'fixture' in boards[main_board.name] and 'fixture' in data:
            selected['fixture'] = data['fixture']
        if boards[main_board.name].get('harness', {}).get('aux_roles') and 'aux' in boards:
            selected['boards']['aux'] = boards['aux']
            aux_entry = boards['aux'].get('board')
            if aux_entry in boards:
                selected['boards'][aux_entry] = boards[aux_entry]
    else:
        selected = dict(data, boards={key: value for key, value in boards.items()
                                      if key in (main_board.name, 'aux')})
    canonical = json.dumps(selected, sort_keys=True, separators=(',', ':'), default=str)
    return hashlib.sha256(canonical.encode('utf-8')).hexdigest()


def inventory_path(override: Path | str | None = None) -> Path:
    """The inventory to use: `override`, else the configured one, else bench.local.toml at the repository root."""
    try:
        return workspace.inventory_path(override)
    except workspace.WorkspaceError as exc:
        raise ValueError(str(exc)) from exc


def load_inventory(path: Path | str | None = None, board: str | None = None, *, of_kind: str = 'esp32s3') -> Inventory:
    """Load and validate a bench inventory TOML file (`inventory_path` when `path` is None) for one main board:
    the entry named `board`, or without a name the one of the kind `of_kind`."""
    inv_path = inventory_path(path)
    raw_bytes = inv_path.read_bytes()
    try:
        data = tomllib.loads(raw_bytes.decode('utf-8'))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as exc:
        raise ValueError(f'{inv_path}: invalid TOML: {exc}') from exc

    bench_tbl = _require_table(data, 'bench', str(inv_path))
    name = _require_nonempty_str(bench_tbl.get('name'), 'bench.name')

    boards_tbl = _require_table(data, 'boards', str(inv_path))
    main_boards = {}
    for key in boards_tbl.keys() - {'aux'}:
        ctx = f'boards.{key}'
        table = _require_table(boards_tbl, key, 'boards')
        kind = _require_nonempty_str(table.get('kind', 'esp32s3' if key == 'main' else None), f'{ctx}.kind')
        if kind not in FLASH_METHODS:
            raise ValueError(f'{ctx}.kind: expected {", ".join(FLASH_METHODS)}')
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
    s3 = next((item for item in main_boards.values() if item.kind == 'esp32s3'), None)
    main_board = (next((item for item in main_boards.values() if item.kind == of_kind), None) if board is None
                  else main_boards.get(board))
    if main_board is None:
        raise ValueError(f'no bench board {board or of_kind!r}; choose from {", ".join(sorted(main_boards))}')

    aux_board = None
    if 'aux' in boards_tbl:
        aux_tbl = _require_table(boards_tbl, 'aux', 'boards')
        images_raw = aux_tbl.get('images', [])
        if not isinstance(images_raw, list) or not all(isinstance(i, str) and i.strip() for i in images_raw):
            raise ValueError('boards.aux.images: expected list of non-empty strings')
        images = tuple(i.strip() for i in images_raw)
        if 'board' in aux_tbl:
            aux_board = _parse_f411_aux(aux_tbl, main_boards, images)
        elif aux_tbl.keys() & PEER_KEYS:
            raise ValueError('boards.aux: peer_console and peer_node go with an F411 aux (board)')
        else:
            aux_console = _parse_port_spec(aux_tbl.get('console'), 'aux-console', 'boards.aux.console')
            aux_board = AuxBoard(console=aux_console, images=images)

    harness_tbl = _require_table(data, 'harness', str(inv_path)) if s3 else {'revision': 'none'}
    revision = _require_nonempty_str(harness_tbl.get('revision'), 'harness.revision')
    unconnected_raw = harness_tbl.get('unconnected', [])
    if not isinstance(unconnected_raw, list):
        raise ValueError('harness.unconnected: expected list of GPIO integers')
    unconnected = tuple(_require_gpio(pin, f'harness.unconnected[{idx}]') for idx, pin in enumerate(unconnected_raw))
    if len(set(unconnected)) != len(unconnected):
        raise ValueError('harness.unconnected: duplicate GPIO pin')

    roles_raw = harness_tbl.get('roles', {})
    if not isinstance(roles_raw, dict):
        raise ValueError('harness.roles: expected table of role = gpio')
    roles: dict[str, int] = {}
    seen_pins: dict[int, str] = {}
    for role_name, pin_raw in roles_raw.items():
        role = _require_nonempty_str(role_name, 'harness.roles key')
        pin = _require_gpio(pin_raw, f'harness.roles.{role}')
        if pin in seen_pins:
            raise ValueError(f'harness.roles: GPIO {pin} assigned to both {seen_pins[pin]!r} and {role!r}')
        seen_pins[pin] = role
        roles[role] = pin
    fixture_roles_raw = harness_tbl.get('fixture_roles', {})
    if not isinstance(fixture_roles_raw, dict):
        raise ValueError('harness.fixture_roles: expected table of role = gpio')
    fixture_roles = {
        role: _require_gpio(pin, f'harness.fixture_roles.{role}')
        for role, pin in fixture_roles_raw.items()
    }
    if fixture_roles:
        if revision != 'v1' or fixture_roles != HARNESS_V1_SIGNAL_PINS:
            raise ValueError('harness.fixture_roles must match the Harness v1 signal map')
        shared = sorted(set(fixture_roles.values()).intersection((*unconnected, *roles.values())))
        if shared:
            raise ValueError(f'Harness v1 signal GPIOs cannot be used by bare roles or pools: {shared}')
    harness = Harness(revision=revision, unconnected=unconnected, roles=roles, fixture_roles=fixture_roles)

    if main_board.kind == 'h723':
        board_table = boards_tbl[main_board.name]
        h723_harness = _require_table(board_table, 'harness', f'boards.{main_board.name}')
        pins = h723_harness.get('unconnected')
        if not set(h723_harness) <= {'unconnected', 'roles', 'fixture_roles', 'aux_roles'} or not isinstance(pins, list) or any(
            not isinstance(pin, str) or not re.fullmatch(r'P[A-E](?:[0-9]|1[0-5])', pin) for pin in pins
        ) or len(set(pins)) != len(pins):
            raise ValueError(f'boards.{main_board.name}.harness: expected unique STM32 unconnected pin names')
        wired = sorted(set(pins) & h723_pins.BOARD_PINS - h723_pins.TFT_SPI_PINS)
        if wired:
            raise ValueError(f'boards.{main_board.name}.harness.unconnected: {", ".join(wired)} are wired on '
                             'the WeAct board (reserved or board-used), not unconnected')
        # The scripts of these harnesses read their own table. A bare case may take any pin of unconnected.
        for table, owner in (('uart_link', board_table), ('motor_roles', boards_tbl.get('aux', {}))):
            wired = sorted(set(pins) & set(map(str, dict(owner.get(table, {})).values())))
            if wired:
                raise ValueError(f'boards.{main_board.name}.harness.unconnected: {", ".join(wired)} are wired, '
                                 f'see the table {table}')
        # Bare roles (multi_controller/D-159) name STM32 pins too, each one declared unconnected; they are
        # held as hwcaps pin codes, so the drive checks compare them like the S3's GPIOs.
        h723_roles = h723_harness.get('roles', {})
        if not isinstance(h723_roles, dict):
            raise ValueError(f'boards.{main_board.name}.harness.roles: expected table of role = "Pxn"')
        role_pins: dict[str, str] = {}
        for role_name, pin in h723_roles.items():
            role = _require_nonempty_str(role_name, f'boards.{main_board.name}.harness.roles key')
            if pin not in pins:
                raise ValueError(f'boards.{main_board.name}.harness.roles.{role}: {pin!r} is not '
                                 'declared in unconnected')
            if pin in role_pins.values():
                raise ValueError(f'boards.{main_board.name}.harness.roles: {pin} assigned twice')
            role_pins[role] = pin

        h723_fix_pins: dict[str, str] = {}
        if 'fixture_roles' in h723_harness:
            h723_fixture_roles_raw = h723_harness['fixture_roles']
            if not isinstance(h723_fixture_roles_raw, dict):
                raise ValueError(f'boards.{main_board.name}.harness.fixture_roles: expected table of role = "Pxn"')
            for role_name, pin in h723_fixture_roles_raw.items():
                role = _require_nonempty_str(role_name, f'boards.{main_board.name}.harness.fixture_roles key')
                if not isinstance(pin, str) or not re.fullmatch(r'P[A-E](?:[0-9]|1[0-5])', pin):
                    raise ValueError(f'boards.{main_board.name}.harness.fixture_roles.{role}: invalid STM32 pin {pin!r}')
                if pin in h723_fix_pins.values():
                    raise ValueError(f'boards.{main_board.name}.harness.fixture_roles: {pin} assigned twice')
                h723_fix_pins[role] = pin
            if set(h723_fix_pins) != set(H723_FIXTURE_ROLE_PINS):
                raise ValueError(
                    f'boards.{main_board.name}.harness.fixture_roles must declare {list(H723_FIXTURE_ROLE_PINS)}'
                )
            shared = sorted(set(h723_fix_pins.values()).intersection((*pins, *role_pins.values())))
            if shared:
                raise ValueError(
                    f'boards.{main_board.name}.harness.fixture_roles pins cannot overlap bare/unconnected pins: {shared}'
                )
            for role, expected in H723_FIXTURE_ROLE_PINS.items():
                if h723_fix_pins[role] != expected:
                    raise ValueError(f'boards.{main_board.name}.harness.fixture_roles.{role}: '
                                     f'M10b requires {expected}, got {h723_fix_pins[role]}')

        aux_pins = _parse_h723_aux_roles(h723_harness, main_board.name,
                                         (*pins, *role_pins.values(), *h723_fix_pins.values()))
        if aux_pins and aux_board is None:
            raise ValueError(f'boards.{main_board.name}.harness.aux_roles requires a [boards.aux] table')
        harness = Harness(revision='none', stm32_unconnected=tuple(pins),
                          unconnected=tuple(h723_pins.code(pin) for pin in pins),
                          roles={role: h723_pins.code(pin) for role, pin in role_pins.items()},
                          fixture_roles={role: h723_pins.code(pin) for role, pin in h723_fix_pins.items()},
                          aux_roles={role: h723_pins.code(pin) for role, pin in aux_pins.items()})
        equip_tbl = _require_table(board_table, 'equipment', f'boards.{main_board.name}')
    elif main_board.kind == 'f411':
        # The F411 skeleton drives no pin: no harness, and only the "bare" tag (phase 9a).
        harness = Harness(revision='none')
        equip_tbl = boards_tbl[main_board.name].get('equipment', {'tags': ['bare'], 'driver_supply': False,
                                                                     'motor': False})
        if not isinstance(equip_tbl, dict):
            raise ValueError(f'boards.{main_board.name}.equipment: expected table')
    else:
        equip_tbl = _require_table(data, 'equipment', str(inv_path))
    tags_raw = equip_tbl.get('tags')
    if not isinstance(tags_raw, list) or not all(isinstance(t, str) and t.strip() for t in tags_raw):
        raise ValueError('equipment.tags: expected list of tag strings')
    tags = tuple(dict.fromkeys(t.strip() for t in tags_raw))
    unknown = [tag for tag in tags if tag not in KNOWN_TAGS]
    if unknown:
        raise ValueError(f'equipment.tags: unknown tag(s): {", ".join(unknown)}')
    if main_board.kind == 'f411' and (set(tags) != {'bare'} or equip_tbl.get('driver_supply')
                                      or equip_tbl.get('motor')):
        raise ValueError(f'boards.{main_board.name}.equipment: the F411 is bare (tags ["bare"], unpowered)')
    if main_board.kind == 'h723' and set(tags) not in ({'bare'}, {'bare', 'fixture'}):
        raise ValueError(f'boards.{main_board.name}.equipment.tags must be ["bare"] or ["bare", "fixture"]')
    h723_fixture = None
    if main_board.kind == 'h723':
        h723_fixture = _parse_h723_fixture(boards_tbl[main_board.name], main_board.name)
        if ('fixture' in tags) != (h723_fixture is not None):
            raise ValueError(f'boards.{main_board.name}: the "fixture" tag and a [boards.{main_board.name}.fixture] '
                             'table go together')
        if h723_fixture is not None and 'fixture' not in data:
            raise ValueError(f'boards.{main_board.name}.fixture requires the [fixture] Pico identity')
    driver_supply = _require_bool(equip_tbl.get('driver_supply'), 'equipment.driver_supply')
    motor = _require_bool(equip_tbl.get('motor'), 'equipment.motor')
    equipment = Equipment(tags=tags, driver_supply=driver_supply, motor=motor)

    fixture_spec = None
    if 'fixture' in data:
        fix_tbl = _require_table(data, 'fixture', str(inv_path))
        usb_serial = fix_tbl.get('usb_serial')
        port = fix_tbl.get('port')
        if usb_serial is not None:
            usb_serial = _require_nonempty_str(usb_serial, 'fixture.usb_serial')
        if port is not None:
            port = _require_nonempty_str(port, 'fixture.port')
        if usb_serial is None and port is None:
            raise ValueError('fixture: supply usb_serial or port')
        board_id = fix_tbl.get('board_id')
        if board_id is not None:
            board_id = _require_nonempty_str(board_id, 'fixture.board_id')
            if not _BOARD_ID_RE.match(board_id):
                raise ValueError('fixture.board_id: expected 16 hex characters')
            board_id = board_id.lower()
        picoboot_serial = fix_tbl.get('picoboot_serial')
        if picoboot_serial is not None:
            picoboot_serial = _require_nonempty_str(picoboot_serial, 'fixture.picoboot_serial')
        ids = [identity.lower() for identity in (usb_serial, board_id, picoboot_serial) if identity is not None]
        if any(not _BOARD_ID_RE.fullmatch(identity) for identity in ids) or len(set(ids)) > 1:
            raise ValueError('fixture serials and board_id must identify the same 16-hex Pico board')
        reset_raw = fix_tbl.get('reset_targets', {})
        if not isinstance(reset_raw, dict):
            raise ValueError('fixture.reset_targets: expected table of board = target_id')
        reset_targets: dict[str, int] = {}
        supported_targets = {'main': 0}
        if aux_board is not None:
            supported_targets['aux'] = 1
        for board_name, tid_raw in reset_raw.items():
            if (board_name not in supported_targets or type(tid_raw) is not int
                    or tid_raw != supported_targets[board_name]):
                raise ValueError(f'fixture.reset_targets.{board_name}: unsupported S3 reset wiring')
            reset_targets[board_name] = tid_raw
        led_pin = None
        if h723_fixture is not None:
            reset_targets = {'h723': h723_fixture[0]}
            led_pin = h723_fixture[1]
        if reset_targets and not ids:
            raise ValueError('fixture reset wiring requires a Pico board_id or USB serial')
        fixture_spec = FixtureSpec(
            usb_serial=usb_serial,
            port=port,
            board_id=ids[0] if ids else None,
            picoboot_serial=picoboot_serial,
            reset_targets=reset_targets,
            led_pin=led_pin,
        )

    return Inventory(
        name=name,
        path=inv_path.resolve(),
        sha256=_selected_digest(data, main_board),
        main=main_board,
        # An F411 aux is wired only to the H723's aux harness (aux_controller/D-12); the S3 main keeps the S3 aux.
        aux=aux_board if (main_board.kind == 'esp32s3' and aux_board is not None and aux_board.kind == 'esp32s3'
                          or harness.aux_roles) else None,
        harness=harness,
        equipment=equipment,
        fixture=fixture_spec if main_board.kind == 'esp32s3' or h723_fixture is not None else None,
    )


def _parse_f411_aux(aux_tbl: dict, main_boards: dict[str, MainBoard], images: tuple[str, ...]) -> AuxBoard:
    """`[boards.aux] board = "<name>"` (aux_controller 9c): the aux is that F411 entry, and its console is the
    entry's CDC port (found from its UID serial, so it is found again after the aux resets)."""
    name = _require_nonempty_str(aux_tbl['board'], 'boards.aux.board')
    entry = main_boards.get(name)
    if entry is None or entry.kind != 'f411':
        raise ValueError(f'boards.aux.board: {name!r} is not an F411 entry of this inventory')
    if 'console' in aux_tbl:
        raise ValueError('boards.aux: an F411 aux (board) uses its entry\'s CDC port; remove console')
    peer_console, peer_node = _parse_aux_peer(aux_tbl)
    return AuxBoard(console=replace(entry.protocol, role='aux-console'), images=images, kind='f411', board=name,
                    peer_console=peer_console, peer_node=peer_node)


def _parse_aux_peer(aux_tbl: dict) -> tuple[PortSpec | None, int | None]:
    """`peer_console` and `peer_node` (aux_controller 9d, aux_controller/D-22): the S3 aux on the F411's I2C bus, both or
    neither, at one of the S3's own addresses."""
    present = aux_tbl.keys() & PEER_KEYS
    if not present:
        return None, None
    if present != PEER_KEYS:
        raise ValueError('boards.aux: peer_console and peer_node go together')
    console = _parse_port_spec(aux_tbl['peer_console'], 'aux-peer-console', 'boards.aux.peer_console')
    node = aux_tbl['peer_node']
    if type(node) is not int or node not in S3_I2C_NODES:
        raise ValueError('boards.aux.peer_node: expected the S3 aux\'s I2C address, 0x28 or 0x29')
    return console, node


def _parse_h723_aux_roles(h723_harness: dict, name: str, taken: Iterable[str]) -> dict[str, str]:
    """`[boards.<h723>.harness.aux_roles]` (M11, multi_controller/D-166): distinct STM32 pins for the aux harness, none of them
    in `unconnected`, `roles` or `fixture_roles` and none the board's own, except the camera header's PB8/PB9."""
    ctx = f'boards.{name}.harness.aux_roles'
    raw = h723_harness.get('aux_roles', {})
    if not isinstance(raw, dict):
        raise ValueError(f'{ctx}: expected table of role = "Pxn"')
    aux_pins: dict[str, str] = {}
    for role, pin in raw.items():
        known = h723_pins.AUX_ROLES + h723_pins.AUX_OPTIONAL_ROLES
        if role not in known:
            raise ValueError(f'{ctx}.{role}: unknown role; expected one of {", ".join(known)}')
        if not isinstance(pin, str) or not re.fullmatch(r'P[A-E](?:[0-9]|1[0-5])', pin):
            raise ValueError(f'{ctx}.{role}: invalid STM32 pin {pin!r}')
        if pin in aux_pins.values():
            raise ValueError(f'{ctx}: {pin} assigned twice')
        if pin in h723_pins.BOARD_PINS - h723_pins.CAMERA_I2C_PINS:
            raise ValueError(f'{ctx}.{role}: {pin} is wired on the WeAct board')
        aux_pins[role] = pin
    shared = sorted(set(aux_pins.values()).intersection(taken))
    if shared:
        raise ValueError(f'{ctx} pins cannot overlap unconnected, roles or fixture_roles: {shared}')
    missing = [role for role in h723_pins.AUX_ROLES if aux_pins and role not in aux_pins]
    if missing:
        raise ValueError(f'{ctx}: missing {", ".join(missing)}; the harness needs every role but ' +
                         ' and '.join(h723_pins.AUX_OPTIONAL_ROLES))
    return aux_pins


def _parse_h723_fixture(board_table: dict, name: str) -> tuple[int, int] | None:
    """`[boards.<h723>.fixture]`: the NRST reset target (2) and the Pico GPIO reading PE3 (26), multi_controller/D-149."""
    if 'fixture' not in board_table:
        return None
    table = _require_table(board_table, 'fixture', f'boards.{name}')
    reset_target, led = table.get('reset_target'), table.get('led')
    if (set(table) != {'reset_target', 'led'} or type(reset_target) is not int
            or reset_target != FIXTURE_RESET_TARGETS['h723'] or type(led) is not int or led != H723_FIXTURE_LED_PIN):
        raise ValueError(f'boards.{name}.fixture: expected reset_target = {FIXTURE_RESET_TARGETS["h723"]} and '
                         f'led = {H723_FIXTURE_LED_PIN} (the M9c wiring)')
    return reset_target, led
