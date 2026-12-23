# Protocol generator (`tools/gen/`)

Turns the definitions in `protocol/defs/` into the wire's C++ headers, the
generated parts of `docs/protocol/` and the host's planning catalogue. How to
write a definition, and every field and rule, is in
[definitions.md](../../docs/protocol/definitions.md).

```bash
python tools/gen/gen.py            # regenerate; commit the outputs with the definitions
python tools/gen/gen.py --check    # exit 1 if a generated file is stale (the gen check)
python tools/gen/gen.py --defs DIR --out DIR    # another definition set, for tests and custom builds
```

It needs PyYAML. A definition error prints its file and item and exits 2,
writing nothing. Never edit an output by hand.

## Inputs and outputs

| Input in `protocol/defs/` | Output |
|---|---|
| `registry.yaml` | `gen/registry.hpp` (MSG_TYPEs, channel ranges, the descriptor and common hashes); the tables in `docs/protocol/registry.md` |
| `diag_codes.yaml` | `gen/diag_codes.hpp`; the table in `docs/protocol/diag-codes.md` |
| `system.yaml` (type `0x00`) and one `<type>.yaml` per module type | `gen/types.hpp`, one `gen/type_<type>.hpp` each, and `docs/protocol/types/<type>.md` |
| `planning.yaml` with all of the above | `host/data/planning.json` |

- `gen/` is `protocol/include/drivelink/protocol/gen/`.
- `registry.md` and `diag-codes.md` are hand-written around one generated block
  between marker comments. The type pages are generated whole.
- The generator owns every `type_*.hpp` and every page in `docs/protocol/types/`:
  a file for a removed type is deleted, or reported by `--check`.

## Source map

| File | Holds |
|---|---|
| `gen.py` | The entry point: loads the definitions, collects `{path: text}` from the emitters and hands it to [`genlib.driver.sync`](../genlib/README.md) |
| `model.py` | Loading and validation. Returns plain dicts with every default filled in; every error is a `SpecError` that names the file and the item |
| `descriptor_hash.py` | CRC-32 hashes over the normalized definitions: `descriptor_hash` (everything, reported by GET_INFO), `common_hash` (registry and diag codes) and `type_hash` (one type). `planning.yaml` is in none of them |
| `emit_cpp.py` | The headers |
| `emit_docs.py` | The docs blocks and type pages |
| `emit_planning.py` | `planning.json`, and the validation of `planning.yaml` against the types |

`model.py` is also imported by `tools/guide.py` (the guide's protocol data) and
the [hwcaps generator](../hwcaps/README.md) (board default layouts), so keep its
normalized form stable for them.

## What to change where

| Change | Where |
|---|---|
| A type, item, code or MSG_TYPE | Only `protocol/defs/`, then regenerate ([definitions.md](../../docs/protocol/definitions.md)) |
| A new field or rule in the definitions | `model.py` (accept, validate, normalize), the emitters that show it, `definitions.md`, and a test for the good and the refused form |
| The text of a header or page | Its emitter, then regenerate the real outputs |
| A planning rule | `emit_planning.py` and `planning.yaml` |

A field that enters the normalized dicts changes the descriptor hashes. A wire
change also needs the version, firmware, host and docs changes of the
[protocol rules](../../protocol/CLAUDE.md).

## Tests

```bash
python -m unittest discover -s tools/gen/tests
```

| File | Covers |
|---|---|
| `test_gen.py` | Output from the fixtures, `--check`, the hashes, every definition error, and the real definitions |
| `test_planning.py` | The planning catalogue |
| `test_drive.py` | The `drive` key of a pin and the param it expands to |
| `test_sources.py` | `kind: source` items and what they expand to |
| `fixtures/` | A small registry, diag file, system type and module types |

The `gen` check runs them. The native tests also generate headers from
`fixtures/` at build time and compile them (`firmware/test/native/CMakeLists.txt`),
so a generator change needs `python tools/validate.py --only gen native`.
