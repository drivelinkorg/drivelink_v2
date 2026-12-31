"""The documented harness as an inventory for vdev: the pins of `docs/bench.example.toml`, with nothing wired to them.

A case takes its pins from the inventory on vdev as on the bench, so both run on the pins that the example documents."""
from dataclasses import replace
from pathlib import Path
import re
import tempfile

from .boards import adapter
from .inventory import Equipment, Inventory, load_inventory

EXAMPLE = Path(__file__).resolve().parents[3] / 'docs' / 'bench.example.toml'


def _declared(text, table):
    """`text` with the role lines that `table` (its header line, commented or not) leaves commented."""
    start = text.index(table)
    block = text[start:text.index('\n\n', start)]
    return text.replace(block, re.sub(r'^# (?=\[|\w+ = )', '', block, flags=re.MULTILINE))


def with_bare_roles(text):
    """The example inventory with the H723's bare roles declared, on unconnected pins."""
    text = _declared(text, '# [boards.h723.harness.roles]')
    start = text.index('[boards.h723.harness.roles]')
    pins = re.findall(r'= ("P\w+")', text[start:text.index('\n\n', start)])
    return text.replace('unconnected = []', f'unconnected = [{", ".join(pins)}]', 1)


def documented_inventory(kind) -> Inventory:
    """The example's main board of `kind`, bare: every bare role is declared, and every pin that is in all pools of the
    board, but for those of vdev's link, is unconnected."""
    text = _declared(with_bare_roles(EXAMPLE.read_text(encoding='utf-8')), '\n[boards.main.harness.roles]')
    text = re.sub(r'^wired = true$', 'wired = false', text, flags=re.MULTILINE)
    with tempfile.TemporaryDirectory(prefix='drivelink-example-') as folder:
        path = Path(folder) / EXAMPLE.name
        path.write_text(text, encoding='utf-8')
        inventory = load_inventory(path, of_kind=kind)
    board = adapter(kind)
    pools = list(board.pools.values())
    common = [pin for pin in pools[0] if all(pin in pool for pool in pools) and pin not in board.vdev_uart_pins]
    free = dict.fromkeys([*inventory.harness.roles.values(), *common])
    return replace(inventory, path=EXAMPLE, aux=None, fixture=None, equipment=Equipment(tags=('bare',)),
                   harness=replace(inventory.harness, unconnected=tuple(free), fixture_roles={}, aux_roles={},
                                   motor_roles={}, name=None, wired_pins=frozenset()))
