# Hardware capability generator (`tools/hwcaps/`)

Turns the MCU specs and boards in `hwcaps/defs/` and ST's vendored pin data into
the `hwcaps` library's C++ tables and the board pin pages. The library, its API
and the definition format are in [hwcaps/README.md](../../hwcaps/README.md).

```bash
python tools/hwcaps/gen.py            # regenerate; commit the outputs with the definitions
python tools/hwcaps/gen.py --check    # exit 1 if a generated file is stale (the gen check)
```

It needs PyYAML. A definition error prints its file and item and exits 2,
writing nothing. Never edit an output by hand. `--defs`, `--vendor` and `--out`
are for the tests.

## Inputs and outputs

| Input | Output |
|---|---|
| `hwcaps/defs/registry.yaml`: the MCU kind, board ID and link transport enums (never renumbered) | `gen/registry.hpp` |
| `hwcaps/defs/mcus/<mcu>.yaml`: package, pools, drive levels, and hand-written pins or `source: stm32_open_pin_data` | `gen/mcus.hpp`, one `hwcaps/mcus/mcu_<mcu>.cpp` each |
| `vendor/stm32_open_pin_data/`: the MCU XML and the GPIO modes XML it names | The pins and alternate functions of the STM32 MCUs |
| `hwcaps/defs/boards/<board>.yaml`: pin flags and groups, links, default layout | `gen/boards.hpp`, one `hwcaps/boards/board_<board>.cpp` and one `docs/boards/<board>.md` each, and `docs/boards/README.md` |
| `protocol/defs/`: the module types a default layout names | Checks and parameter values in the board tables |

- `gen/` is `hwcaps/include/drivelink/hwcaps/gen/`.
- The generator owns `hwcaps/mcus/mcu_*.cpp`, `hwcaps/boards/board_*.cpp` and
  every `docs/boards/*.md`: a file it no longer produces is deleted, or reported
  by `--check`.

## Source map

| File | Holds |
|---|---|
| `gen.py` | The entry point: loads the definitions, collects `{path: text}` from the emitters and hands it to [`genlib.driver.sync`](../genlib/README.md) |
| `model.py` | Loading and validation of the registry, MCUs and boards. Holds the peripheral names and the pin flag and group bits. It loads the [protocol generator's](../gen/README.md) `model.py` to check a board's default layout |
| `stm32_xml.py` | Parses ST's XML into normalized pins: name, alternate function, peripheral and channel |
| `emit_cpp.py` | The registry, MCU and board tables |
| `emit_docs.py` | The board pages and their index, with the flag legend |

`tools/handbook/reference.py` imports `model.py` for the platform reference.

## The `drive` key

Every MCU file needs one (pin_drive/D-1). The levels' names and numbers are in
[`genlib/drive_levels.py`](../genlib/README.md); what they mean is in the
[hwcaps README](../../hwcaps/README.md#drive-levels).

| Key | Meaning |
|---|---|
| `default` | The level `auto` starts at |
| `open_drain` (optional) | The same for a `gpio_open_drain` pin |
| `levels` | `low`, `medium`, `high`, `very_high`; a level the chip lacks is left out |
| `levels.<level>.register` | The value the chip's GPIO driver takes, 0 to 255, unique |
| `levels.<level>.rated_mhz`, `load_pf` (optional) | The maximum clock and its load. On every level or on none, and rising |
| `levels.<level>.current_ma` (optional) | The current, where the vendor gives that instead. On every level or on none, and rising |
| `levels.<level>.compensation` (optional) | `true`: the I/O compensation cell must be on |
| `pins.<pin>` (optional) | `default` and `max` of a pin that differs; `default` is at most `max` |

Name the datasheet, revision and page of the numbers in a comment.

## What to change where

| Change | Where |
|---|---|
| A board, or a pin's flags | Only `hwcaps/defs/boards/` (a new board also gets its ID in `registry.yaml`), then regenerate |
| An MCU | `hwcaps/defs/mcus/`; for an STM32 also its two XML files under `vendor/` with their `vendor/MANIFEST` rows ([vendor/README.md](../../vendor/README.md)) |
| A pin function or peripheral kind | Its enum in `hwcaps/include/drivelink/hwcaps/types.hpp`, the maps in `emit_cpp.py`, `PERIPHERALS` in `model.py` and, for an STM32 signal, `_map_signal` in `stm32_xml.py` |
| A pin flag or group | `PIN_FLAGS` or `PIN_GROUPS` in `model.py`, in the bit order of `hwcaps::pin_flag` and `hwcaps::pin_group`, and the legend in `emit_docs.py` |

## Tests

```bash
python -m unittest discover -s tools/hwcaps/tests
```

They cover the real definitions with ST's XML, a synthetic MCU, and the board
rules and drive tables. The `gen` check runs them. The library's own tests are in `hwcaps/test/`
and run in `native`, so a generator change needs
`python tools/validate.py --only gen native aux-native`.
