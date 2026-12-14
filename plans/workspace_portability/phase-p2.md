# Phase P2: developer tools and the bench

Design [§4](design.md#4-the-doctor-w-7) (repository and bench checks) and
[§5](design.md#5-developer-tools-and-the-bench-w-5). Depends on P1 (merged).
Branch `workspace_portability-phase-p2`.

## Files

| File | Change |
|---|---|
| `tools/bench_port.py` (new) | `auto` → the main board's protocol port from `bench.local.toml`, by USB serial, as the HIL runner resolves it |
| `tools/bench_fw.py` | `--port` defaults to `auto`; no COM3 left in code |
| `tools/dev.py` | `gui --endpoint` and `cli --endpoint` take `auto` and `serial://auto` |
| `.vscode/tasks.json` | `flashPort` and `boardPort` default to `auto`; the six host problem matchers get a `linux` override at `build/linux` |
| `tools/doctor.py` | `AGENTS.md` symlink check in every goal; `--for bench` |
| `docs/bench.md`, `docs/development.md` | COM3, COM4 and COM5 are this desk's example; ports come from the inventory |
| Tests | `tools/tests/test_bench_port.py`, `test_bench_fw.py`, `test_dev.py`, `test_doctor.py` |

## Steps

1. **`auto` ports.** `tools/bench_port.py`: `resolve(value, board=None)`
   returns `value` unless it is `auto`; `auto` loads `bench.local.toml` with
   the existing `load_inventory` and resolves the board's protocol port with
   `PortSpec.resolve`. No inventory, no match and two matches each stop with
   a message naming both ways (the inventory, or `--port COMx`). Tests with a
   fake inventory and fake `comports`: one match, no match, two matches, no
   file, explicit `port =`.
2. **Tools use it.** `bench_fw.py` (ESP32-S3 modes) and `dev.py` (`gui`,
   `cli`). `--dry-run` resolves too, so it shows the real port.
3. **VS Code tasks.** Inputs default to `auto`; `linux` problem matcher
   overrides; `test_dev.py` checks both.
4. **Doctor.** Repository check: every `AGENTS.md` tracked as a symlink
   (`git ls-files -s`, mode 120000) is a symlink on disk; the fix lines are
   Developer Mode, `git config core.symlinks true`, `git checkout -- <files>`.
   `--for bench`: the inventory parses with `load_inventory`, its protocol
   ports resolve now (when pyserial is present), and `DRIVELINK_BENCH_LOCK`,
   if set, is absolute with a writable folder. Tests: fake inventory, and a
   clone with `core.symlinks=false`.
5. **Docs.** `docs/bench.md` and `docs/development.md`.

## Gate

- CI: `gen` and `hil-unit`.
- In the cloud: the unit tests above; `doctor.py --for bench` against a fake
  inventory; on a `core.symlinks=false` clone the doctor flags the
  `AGENTS.md` files.
- Deferred to P4: the board, the VS Code tasks and `launch.json`.

## Choices settled

- `dev.py gui` with no `--endpoint` still opens the Connect page; `auto` is
  the default of the VS Code input, not of that flag.
- The H723 `--port` (STM32 programmer port, default USB1) is not a protocol
  port and is unchanged.
