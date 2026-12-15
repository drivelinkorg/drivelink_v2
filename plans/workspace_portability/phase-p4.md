# Phase P4: on Tarun's PC and the bench

Design [§3](design.md#3-toolchain-locations-w-2) (ESP-IDF workarounds) and
[§5](design.md#5-developer-tools-and-the-bench-w-5) (JTAG). Depends on P1, P2
and P3 (all merged). Branch `workspace_portability-phase-p4`.

## Files

| File | Change |
|---|---|
| `tools/validation/toolchains.py` | Delete the hardcoded `IDF_PYTHON_311` and `IDF_TOOLS_PATH` workarounds; `idf_tools_env` uses only `workspace.resolve` |
| `tools/jtag.py` | Add `gdb_path` resolving `xtensa-esp32s3-elf-gdb` from the ESP-IDF environment |
| `tools/doctor.py` | Add `--write-jtag` and the `VS Code JTAG GDB` check (`--for fw` / `--for all`) reading `.vscode/settings.json` |
| `.vscode/launch.json` | Read `miDebuggerPath` from `${config:drivelink.jtagGdb}` |
| `docs/setup.md`, `docs/development.md` | Walk `setup.md` against this PC and fix gaps; update `development.md` for removed workarounds and `--write-jtag` |
| `plans/hardware-log.md`, `plans/workspace_portability/status.md` | Record the P4 bench run and update phase status |
| Tests | `tools/tests/validate_tests/test_workspace.py`, `tools/tests/test_jtag.py`, `tools/tests/test_doctor.py` |

## Steps

1. **Branch and local files.** Branch `workspace_portability-phase-p4` from
   `origin/main`, clear the conflicting User `IDF_TOOLS_PATH` environment
   variable, and create gitignored `workspace.local.toml` and `bench.local.toml`.
2. **Workarounds leave the code.** Remove `IDF_PYTHON_311` and the hardcoded
   fallback branches from `toolchains.idf_tools_env`, update `IdfToolsEnvTest`,
   and verify `doctor.py --for fw`.
3. **JTAG GDB setting.** Add `jtag.gdb_path`, `doctor.py --write-jtag` (writing
   `drivelink.jtagGdb` into gitignored `.vscode/settings.json`), and update
   `.vscode/launch.json` to `${config:drivelink.jtagGdb}` (with design §5's
   fallback if `cpptools` rejects it).
4. **Deferred local runs.** Run `doctor.py --for all` / `--write-presets`,
   `validate.py quick`, `--only fw-s3`, `installer`, `native --force`, and
   `host-linux` on Windows and in WSL, fixing any failures found.
5. **Setup guide audit.** Walk `docs/setup.md` step by step against this PC
   and fix any wrong, unclear or missing instructions.
6. **Bench and VS Code check.** With the board plugged in, disarmed and
   unloaded, run `doctor.py --for bench`, `auto` port checks, "Firmware flash",
   "GUI on board", and VS Code JTAG + preset verification; log the run in
   `plans/hardware-log.md`.

## Gate

- On Tarun's PC: `doctor.py --for all`, `doctor.py --for bench`, `validate.py
  quick`, `fw-s3`, `installer`, `native`, `host-linux`, `auto` flash/GUI, and
  VS Code JTAG + preset checks pass at zero warnings after workarounds leave
  the code.
- CI: `gen` and `fw-s3` (and `fresh-setup` if `docs/setup.md` changes).

## Choices settled

- `doctor.py` reports an unset `drivelink.jtagGdb` in `.vscode/settings.json`
  as `info` (with `--write-jtag` as the fix) so clean CI runs of `doctor.py
  --for all` keep exiting 0, while a missing file or malformed JSON reports
  `wrong`.
