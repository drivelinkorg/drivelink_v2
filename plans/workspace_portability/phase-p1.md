# P1 — Toolchain locations and the doctor

[Design §3 and §4](design.md#3-toolchain-locations-w-2) ·
[Roadmap P1](roadmap.md#p1--toolchain-locations-and-the-doctor) ·
[Status](status.md). Branch `workspace_portability-phase-p1`, from
`workspace_portability`, so the plan reaches `main` with this PR. Built in a
cloud agent session; the local Windows run is deferred to P4 (W-8).

## Files

| File | Change |
|---|---|
| `tools/validation/workspace.py` | New: the resolver (variable, `workspace.local.toml`, detection), fix lines, version helpers, pass-cache fingerprint |
| `tools/validation/config.py` | Loses `QT_TOOLS`, `QT_DIRS`, `UCRT_BIN`, `IDF_DEFAULT`, `IDF_PYTHON_311`; `Check` gains `toolchain` (the resolver items it uses) |
| `tools/validation/toolchains.py` | `idf_env` takes `IDF_PATH`, `IDF_TOOLS_PATH` and the IDF Python from the resolver; the two ESP-IDF workarounds stay (they leave in P4) and give way to the local file's keys; Arm and Pico use the resolved Qt CMake, Ninja and UCRT64 |
| `tools/validation/plans.py` | `host-win` and `installer` on the resolver, with `-DCMAKE_CXX_COMPILER` and `-DCMAKE_PREFIX_PATH` when Qt is not at the preset's path; `native` checks MSYS2 GCC major 16; the other Windows planners use the resolved tools |
| `tools/validation/checks.py`, `state.py` | Each check names its toolchain items; the pass fingerprint hashes their resolved paths |
| `tools/dev.py`, `tools/package_win.py`, `host/test/install_smoke.py`, `tools/bench_fw.py`, `tools/hil.py` | Use the resolver instead of fixed Qt paths |
| `tools/doctor.py` | New: `--for quick|fw|host|all`, `--json`, `--write-presets` |
| `.github/actions/windows-qt/action.yml` | Exports `DRIVELINK_QT_ROOT` and `DRIVELINK_QT_TOOLS` |
| `.gitignore`, `docs/workspace.example.toml` | Ignore `workspace.local.toml` and `host/superbuild/CMakeUserPresets.json`; the template |
| `docs/development.md`, `host/gui/README.md` | Fixed `C:\Qt` and MSYS2 path lines give way to the doctor and the local file |
| `tools/tests/validate_tests/test_workspace.py`, `tools/tests/test_doctor.py` | New unit tests; existing planner tests follow the resolver |

## Steps

Each step lands with its tests and is pushed.

1. **Resolver.** `workspace.py` with the six items of design §3. Order:
   variable, local file, detection; a variable or local file entry that
   names a missing folder is an error with a fix line, not a fall-through.
   Tests: each source wins over the next, `~` and relative paths in the local
   file, a malformed local file, detection order for each item, the fix line
   text, the version helpers (Qt `qmake -query`, MinGW 13.1.0, MSYS2 major 16,
   ESP-IDF `version.cmake`).
2. **Validation on the resolver.** `config.py` loses its fixed paths;
   `toolchains.py`, `plans.py`, `bench_fw.py` and `hil.py` ask the resolver.
   `host-win` passes `-D` overrides only when Qt is elsewhere. Tests: the
   existing planner tests, plus Qt in a non-default folder (the `-D`
   options and `PATH`), and `DRIVELINK_QT_ROOT` at a missing folder stopping
   `host-win` with the doctor's fix line (the roadmap's CI gate, as a unit
   test run by `gen`).
3. **Pass-cache key.** The fingerprint does not hash toolchain paths today
   (it hashes the check's files only); each check gets its resolver items
   and their resolved paths join the hash. Test: moving Qt changes
   `host-win`'s fingerprint and not `gen`'s.
4. **Packaging and dev tools.** `package_win.py`, `install_smoke.py` and
   `dev.py` on the resolver. Tests: `test_package_win.py` and `test_dev.py`
   follow; a non-default Qt reaches the release configure.
5. **Doctor.** `tools/doctor.py`: Python 3.11+ first (with a clear message
   under older Pythons, before any import that needs it), then one line per
   item with the fix, exit 0 or 2, `--json`, `--write-presets`. Goals:
   `quick` (Python packages, Ninja and CMake, native compilers, this OS's
   host toolchain), `fw` (ESP-IDF), `host` (Qt and the WSL distro on Windows,
   the Linux packages elsewhere), `all`. The known ESP-IDF failure's fix
   names the `esp_idf.tools_path` and `esp_idf.python` lines. Tests:
   `tools/tests/test_doctor.py` with fake toolchains; `doctor.py --for quick`
   on Linux in the cloud.
6. **CI and docs.** The `windows-qt` action exports both variables; the
   template, `.gitignore`, `docs/development.md` and `host/gui/README.md`.

## Gate and exit

- CI with `ci:full`: `gen`, `native`, `host-win`, `installer` and
  `host-linux` pass (with every other selected job).
- In the cloud: the resolver and doctor unit tests, `validate.py --only gen`,
  and `doctor.py --for quick` on Linux.
- Deferred to P4 (added to the roadmap's P4 list): `doctor.py --for all`,
  `validate.py quick`, `--only fw-s3`, `host-win`, `installer`, `native` on
  Tarun's PC, and `host-linux` in WSL.

## Choices settled here

- An explicit setting (variable or local file) that names a missing folder
  stops with a fix line; it never falls through to detection, so a typo is
  never hidden by another install.
- `--write-presets` writes `windows-mingw-local` and
  `windows-mingw-release-local` presets that inherit today's two and
  override the compiler, prefix path and `PATH`; user presets cannot redefine
  a project preset's name.
- `install_smoke.py` asks the resolver for the consumer's compiler, as the
  design lists.
