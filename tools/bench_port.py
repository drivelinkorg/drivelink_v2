"""`auto` ports: the bench board's protocol port from bench.local.toml.

`--port auto` (bench_fw.py) and `--endpoint auto` or `serial://auto` (dev.py)
take the main board's protocol port from the gitignored `bench.local.toml`
(template docs/bench.example.toml), resolved by its USB serial number the way
the HIL runner does. Any other value is used as given.
"""
from pathlib import Path
import sys
import tomllib

from validation import config, workspace

AUTO = 'auto'
INVENTORY = 'bench.local.toml'
TEMPLATE = 'docs/bench.example.toml'


class PortError(config.Unavailable):
    """`auto` cannot name one port; the message says both ways to fix it."""


def bench():
    """host/test/bench, imported on first use (the tools run without it otherwise)."""
    host_test = str(config.ROOT / 'host/test')
    if host_test not in sys.path:
        sys.path.insert(0, host_test)
    import bench.inventory
    return bench.inventory


def inventory_path():
    try:
        return workspace.inventory_path()
    except workspace.WorkspaceError as error:
        raise PortError(str(error)) from error


def ways(what):
    return (f'{what}; set bench.inventory in the machine config or DRIVELINK_BENCH_INVENTORY, '
            f'or describe the board in {INVENTORY} at the repository root (template {TEMPLATE}), '
            'or pass the port itself, for example --port COM3 or --endpoint serial:///dev/ttyUSB0')


def board_names(path):
    """The boards of an inventory with a protocol port ([boards.*] but the S3 aux), or [] when it cannot be read."""
    try:
        boards = tomllib.loads(Path(path).read_text(encoding='utf-8')).get('boards', {})
    except (OSError, UnicodeDecodeError, tomllib.TOMLDecodeError):
        return []
    return sorted(name for name, table in boards.items() if isinstance(table, dict) and table.get('kind') != 's3-aux')


def load(path, board=None):
    """load_inventory, with its ValueError as PortError (its message already names the file)."""
    try:
        return bench().load_inventory(path, board)
    except (OSError, ValueError) as error:
        text = str(error)
        raise PortError(text if Path(path).as_posix() in text or str(path) in text
                        else f'{Path(path).as_posix()}: {text}') from error


def resolve(value, board=None, path=None, esp32s3=False):
    """The port `value` names: itself, or the inventory's board port for `auto`.

    The board is `board`, else the ESP32-S3 board (always, with esp32s3=True: the
    one bench_fw.py flashes), else the inventory's only board.
    """
    if (value or '').strip().casefold() != AUTO:
        return value
    path = Path(path) if path is not None else inventory_path()
    if not path.is_file():
        raise PortError(ways(f'auto needs {path.as_posix()}, which does not exist'))
    names = board_names(path)
    if board is None and not esp32s3 and len(names) == 1:
        board = names[0]
    loaded = load(path, board)
    spec = loaded.main.protocol
    try:
        return spec.resolve()
    except ModuleNotFoundError as error:
        raise PortError(f'auto finds the board by USB serial and needs pyserial '
                        f'({Path(sys.executable).as_posix()} -m pip install pyserial), '
                        'or pass the port itself') from error
    except AssertionError as error:  # find_port: one USB serial, several ports
        raise PortError(ways(f'USB serial {spec.usb_serial} of board {loaded.main.name!r} '
                             f'matches several ports ({error.args[0][2] if error.args else "?"})')) from error
    except RuntimeError as error:  # PortUnavailable
        raise PortError(ways(f'board {loaded.main.name!r} is not connected ({error})')) from error


def resolve_endpoint(endpoint, board=None, path=None):
    """`auto` or `serial://auto` as serial://PORT; anything else unchanged."""
    if endpoint is None:
        return None
    value = endpoint[len('serial://'):] if endpoint.casefold().startswith('serial://') else endpoint
    if value.strip().casefold() != AUTO:
        return endpoint
    return f'serial://{resolve(AUTO, board, path)}'
