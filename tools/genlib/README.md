# Shared generator code (`tools/genlib/`)

The [protocol](../gen/gen.py), [hwcaps](../hwcaps/gen.py),
[handbook](../handbook/reference.py) and [decision](../decisions.py) generators
share this package (code_duplication/D-42). Each generator keeps its own
loading, validation and emitters.

| Module | Holds |
|---|---|
| `driver.py` | `sync(outputs, out_dir, owned, check, command)`: the write-or-check loop. `arg_parser(doc, defs, out)`: the `--check` option and the hidden `--defs` and `--out` both take (hwcaps adds `--vendor`). `normalize()` (CRLF to LF) and `read_text()` (normalized text, or `''` for a missing file) |
| `drive_levels.py` | `DRIVE_LEVELS`: the output drive levels (pin_drive/D-1), a level's number being its place in the tuple. The protocol generator makes the `<pin>.drive` params from it, the hwcaps one checks the MCU tables with it. `drivelink::hwcaps::DriveLevel` mirrors it, checked by `protocol/test/test_pin_needs.cpp` |
| `unique_yaml.py` | `UniqueKeyLoader`, a PyYAML `SafeLoader` that refuses a mapping holding the same key twice |

## `driver.sync`

A generator builds `{path relative to the output root, with '/': text}` for
every file it writes and passes it with its owned folders, `(folder, glob)`
pairs whose matching files are all its own:

- a file whose text differs from what is on disk (CRLF read as LF) is
  `updated:`, written with LF line ends, or with `check=True` reported
  `stale:` and left alone;
- a file in an owned folder that the generator no longer produces (a removed
  type, board or MCU) is `removed:`, or with `check=True` reported `orphan:`;
- with `check=True`, any stale or orphan file prints
  ``Run `<command>` and commit the result.`` on stderr and returns 1.
  Otherwise it returns 0.

The stale lines come first, in the order of `outputs`, then the orphans,
sorted per folder. The generator handles its own definition errors first
(exit code 2, with its own prefix).

## `unique_yaml.UniqueKeyLoader`

```python
yaml.load(stream, Loader=UniqueKeyLoader)
```

PyYAML keeps the last of two equal keys. This loader raises
`yaml.constructor.ConstructorError` with `found duplicate key '<key>'`
instead, at any depth. Merge keys (`<<`) are left to PyYAML, so a key a
merge brings in can be overridden; a key written twice next to a merge is
still refused. Each generator wraps the error in its own `SpecError`.

## Importing it

The generators run as scripts from any folder, and `tools/gen` has no
package. Each generator's `model.py` appends `tools/` to `sys.path` and
imports `genlib.unique_yaml` and `genlib.drive_levels`; its `gen.py` imports `model` first and then
`genlib.driver`. `model.py` does it because other code loads it on its own
(`tools/guide.py`, and the hwcaps model, which loads the protocol model).
Appending keeps the generator's own folder first, and no module here shares
a name with a generator module (`model`, `emit_cpp`, `emit_docs`, ...).

## Tests

```bash
python -m unittest discover -s tools/genlib/tests
```

They run in the `gen` check with the generators' `--check` commands and tests. Every
check that lists `tools/gen` or `tools/hwcaps` as an input also lists
`tools/genlib` (`tools/validation/checks.py`), and the native tests rebuild
the generator fixtures when a file here changes.
