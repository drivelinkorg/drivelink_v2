"""Parse and validate a bench inventory TOML file (bench.local.toml)."""
from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass, field
import hashlib
from pathlib import Path
import re
import tomllib

from .endpoints import find_port

KNOWN_TAGS = frozenset({'bare', 'aux-pair', 'fixture', 'imu', 'motor', 'servo'})
DEFAULT_INVENTORY_PATH = Path('bench.local.toml')
_DEVICE_ID_RE = re.compile(r'^[0-9a-fA-F]{12}$')
_BOARD_ID_RE = re.compile(r'^[0-9a-fA-F]{16}$')
_MAX_GPIO = 48
# Mirrors the S3 devkit's board table (hwcaps/defs/boards/esp32s3_devkit.yaml,
# docs/boards/esp32s3_devkit.md): pins no module may claim (nonexistent 22-25,
# USB 19-20, flash/PSRAM 26-37, UART0 43-44). A unit test keeps the two in step.
RESERVED_GPIOS = frozenset({19, 20, *range(22, 38), 43, 44})
HARNESS_V1_SIGNAL_PINS = {'pwm': 39, 'dir': 40, 'servo': 16, 'enc_a': 17, 'enc_b': 18}


@dataclass(frozen=True)
class PortSpec:
    role: str
    usb_serial: str | None = None
    port: str | None = None

    def resolve(self) -> str:
        """Resolve the serial port name via USB serial number or explicit port."""
        if self.usb_serial is not None:
            resolved = find_port(self.usb_serial)
            if resolved is None:
                raise RuntimeError(
                    f'serial port for {self.role!r} (usb_serial={self.usb_serial!r}) not found'
                )
            return resolved
        assert self.port is not None
        return self.port


@dataclass(frozen=True)
class MainBoard:
    device_id: str
    protocol: PortSpec


@dataclass(frozen=True)
class AuxBoard:
    console: PortSpec
    images: tuple[str, ...] = ()


@dataclass(frozen=True)
class Harness:
    revision: str
    unconnected: tuple[int, ...] = ()
    roles: dict[str, int] = field(default_factory=dict)
    fixture_roles: dict[str, int] = field(default_factory=dict)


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

    def reset_target_for(self, board: str) -> int:
        target = self.reset_targets.get(board)
        if target is None or {'main': 0, 'aux': 1}.get(board) != target:
            raise ValueError(f'fixture has no supported S3 reset binding for {board!r}')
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

    def fixture_pin_for(self, role: str) -> int:
        if role not in self.harness.fixture_roles:
            raise KeyError(f'harness fixture role {role!r} is not declared in {self.path}')
        return self.harness.fixture_roles[role]

    def fixture_qualification_reasons(self) -> list[str]:
        reasons = self.unattended_pin_reasons(())
        if self.fixture is None or self.fixture.board_id is None:
            reasons.append('missing [fixture] board identity in inventory')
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


def load_inventory(path: Path | str = DEFAULT_INVENTORY_PATH) -> Inventory:
    """Load and validate a bench inventory TOML file."""
    inv_path = Path(path)
    raw_bytes = inv_path.read_bytes()
    digest = hashlib.sha256(raw_bytes).hexdigest()
    try:
        data = tomllib.loads(raw_bytes.decode('utf-8'))
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as exc:
        raise ValueError(f'{inv_path}: invalid TOML: {exc}') from exc

    bench_tbl = _require_table(data, 'bench', str(inv_path))
    name = _require_nonempty_str(bench_tbl.get('name'), 'bench.name')

    boards_tbl = _require_table(data, 'boards', str(inv_path))
    main_tbl = _require_table(boards_tbl, 'main', 'boards')
    device_id = _require_nonempty_str(main_tbl.get('device_id'), 'boards.main.device_id')
    if not _DEVICE_ID_RE.match(device_id):
        raise ValueError('boards.main.device_id: expected 12 hex characters')
    device_id = device_id.lower()
    protocol = _parse_port_spec(main_tbl.get('protocol'), 'main', 'boards.main.protocol')
    main_board = MainBoard(device_id=device_id, protocol=protocol)

    aux_board = None
    if 'aux' in boards_tbl:
        aux_tbl = _require_table(boards_tbl, 'aux', 'boards')
        aux_console = _parse_port_spec(aux_tbl.get('console'), 'aux-console', 'boards.aux.console')
        images_raw = aux_tbl.get('images', [])
        if not isinstance(images_raw, list) or not all(isinstance(i, str) and i.strip() for i in images_raw):
            raise ValueError('boards.aux.images: expected list of non-empty strings')
        aux_board = AuxBoard(console=aux_console, images=tuple(i.strip() for i in images_raw))

    harness_tbl = _require_table(data, 'harness', str(inv_path))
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

    equip_tbl = _require_table(data, 'equipment', str(inv_path))
    tags_raw = equip_tbl.get('tags')
    if not isinstance(tags_raw, list) or not all(isinstance(t, str) and t.strip() for t in tags_raw):
        raise ValueError('equipment.tags: expected list of tag strings')
    tags = tuple(dict.fromkeys(t.strip() for t in tags_raw))
    unknown = [tag for tag in tags if tag not in KNOWN_TAGS]
    if unknown:
        raise ValueError(f'equipment.tags: unknown tag(s): {", ".join(unknown)}')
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
        if reset_targets and not ids:
            raise ValueError('fixture reset wiring requires a Pico board_id or USB serial')
        fixture_spec = FixtureSpec(
            usb_serial=usb_serial,
            port=port,
            board_id=ids[0] if ids else None,
            picoboot_serial=picoboot_serial,
            reset_targets=reset_targets,
        )

    return Inventory(
        name=name,
        path=inv_path.resolve(),
        sha256=digest,
        main=main_board,
        aux=aux_board,
        harness=harness,
        equipment=equipment,
        fixture=fixture_spec,
    )
