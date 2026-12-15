# Workspace portability — Design

[Roadmap](roadmap.md) · [Status](status.md). Issue
[#110](https://github.com/drivelinkorg/drivelink_v2/issues/110). Branch
`workspace_portability`, cut from `main` at `bf09b92` on 2026-12-14. This file
is the agreed plan; no code has changed yet.

The goal: a developer can move DriveLink work to another PC, or set up a new
one, by following one guide, without depending on how the current PC happens
to be set up. Whatever cannot be automated is written down, and a clean
machine re-proves the guide on a schedule.

---

## 1. Where we start

Measured on `main` at `bf09b92`.

- **Already portable.**
  - Pinned, hash-checked Windows downloads for ccache, the Arm toolchain,
    the Pico SDK and picotool (`tools/setup_windows.py`, versions in
    `tools/validation/config.py`).
  - One Linux package list with profiles and `--check`
    (`tools/setup_linux.sh`); the CI images are built from it.
  - CI installs Qt 6.12.0 and MinGW 13.1 from scratch on `windows-2025`
    (`.github/actions/windows-qt`).
  - The HIL runner reads the bench from `bench.local.toml` (gitignored,
    template `docs/bench.example.toml`) and resolves ports by USB serial.
  - Overrides exist for the bench locks, the WSL distro, the Arm toolchain,
    the Pico SDK and the deps cache (`DRIVELINK_*`).
- **Fixed Windows toolchain paths, no override.**
  `tools/validation/config.py:31-35` (`C:/Qt/Tools`, `C:/msys64/ucrt64/bin`,
  `~/esp/v5.5.2/esp-idf`, `C:/Espressif/tools/idf-python/3.11.2`),
  `host/superbuild/CMakePresets.json:8` (the `windows-mingw` compiler and
  prefix), `tools/package_win.py:28-29`, `host/test/install_smoke.py:59`,
  `host/gui/README.md:97`. Qt anywhere else breaks `host-win`, `installer`,
  Windows `native` and `tools/dev.py host|gui`.
- **One PC's ESP-IDF workarounds in code.** `tools/validation/toolchains.py:60-63`
  forces `IDF_TOOLS_PATH=~/.espressif` and puts Python 3.11.2 first on `PATH`;
  `docs/development.md:19-26` describes them as "On this machine".
- **AGENTS.md symlinks.** 13 `AGENTS.md` files are git symlinks to the
  `CLAUDE.md` beside them. On Windows without Developer Mode and
  `core.symlinks`, each checks out as a one-line file reading `CLAUDE.md`.
- **This desk's ports.** `tools/bench_fw.py:836` defaults `--port` to COM3;
  `.vscode/tasks.json` inputs `flashPort` and `boardPort` default to COM3,
  also on Linux; `docs/bench.md:15-25` names COM3, COM4, COM5 and COM10.
- **VS Code is Windows-shaped.** Six problem matchers point at
  `host/superbuild/build/windows-mingw` (Linux builds go to `build/linux`);
  `.vscode/launch.json` pins GDB `16.3_20250913` under `~/.espressif`.
- **No single setup path.** Prerequisites are spread over
  `docs/development.md`, `host/README.md`, `host/gui/README.md` and
  `docs/bench.md`. Not written down as a list: Python 3.11+ (`tomllib`), the
  tools' Python packages (pytest, pyserial, PyYAML; only
  `firmware/test/uart_comm/requirements.txt` exists), Node 22 (only in CI),
  the Ubuntu 26.04 WSL distro, Inno Setup and the STM32 programmer. Nothing
  reports what is missing.
- **Never run on a clean machine.** CI runs native tests on Linux only, so the
  Windows MSYS2 path (rolling GCC, "16.2" noted but not checked) is
  unverified, as are the Windows ESP-IDF path, `tools/dev.py` and the VS Code
  tasks.

## 2. Decisions

Agreed with Tarun on 2026-12-14.

| # | Decision |
|---|---|
| W-1 | Supported setups: **Windows, WSL and native Linux.** macOS is out of scope. |
| W-2 | Tools **detect** toolchains first, then read a **gitignored local file**; environment variables override both (CI). |
| W-3 | **Keep the AGENTS.md symlinks.** Document Developer Mode and `core.symlinks`; the doctor command flags any that checked out as plain files. |
| W-4 | A **repeating CI job** (weekly and on demand) follows the setup guide on a clean Windows runner and a clean Ubuntu 26.04 container. WSL itself can't run on hosted runners. |
| W-5 | **Bench parts in this repo only**: ports come from `bench.local.toml`, and the doctor checks the inventory and lock path. The private `drivelink-hil-ops` runner setup is out of scope. |
| W-6 | The plan lives on the pushed branch `workspace_portability` with no PR. Implementation PRs go into `main`. |
| W-7 | The doctor is `tools/doctor.py`, standard library only, so it runs on a bare PC. (Detail settled in the plan, not asked.) |
| W-8 | **Everything that needs Tarun's PC or the bench is in the last phase, P4.** P1 to P3 are done in the cloud and proven by CI. Their PRs defer the root `CLAUDE.md`'s "run a changed check once locally on Windows" to P4 and say so. Nothing in P1 to P3 may break Tarun's PC before P4 runs. |
| W-9 | **An AI agent does all the implementation**, every phase, in cloud agent sessions (P1 to P3) and then in an agent session on Tarun's PC (P4). Tarun answers the choices only he can make and does the physical bench steps. Each PR gets an independent review by a separate reviewer agent; the agent fixes what it finds, waits for CI to pass and merges the PR itself (changed 2026-12-14 at Tarun's word: "I won't be reviewing or merging, it's all yours."). His PC comes in only once every cloud phase is merged; P4 is its runs plus fixing whatever fails there. |

## 3. Toolchain locations (W-2)

One resolver, `tools/validation/workspace.py`, replaces the fixed constants in
`config.py`. `validate.py`, `dev.py`, `package_win.py`, `install_smoke.py`,
`jtag.py`, `bench_fw.py` and the doctor all ask it.

**Order, first hit wins:**

1. Environment variable.
2. `workspace.local.toml` at the repository root (gitignored, beside
   `bench.local.toml`; template `docs/workspace.example.toml`).
3. Detection.
4. Not found: the tool stops with the doctor's fix line for that item.

| Item | Variable | Local file key | Detection |
|---|---|---|---|
| Qt kit (6.12.0 MinGW) | `DRIVELINK_QT_ROOT` | `qt.root` | `C:/Qt/6.12.0/mingw_64`, `~/Qt/6.12.0/mingw_64`, the kit of a `qmake` on `PATH` |
| Qt tools (MinGW 13.1, CMake, Ninja) | `DRIVELINK_QT_TOOLS` | `qt.tools` | `Tools/` beside the kit's Qt root |
| MSYS2 UCRT64 | `DRIVELINK_UCRT_BIN` | `msys2.ucrt_bin` | `C:/msys64/ucrt64/bin`, then a `gcc` on `PATH` under `ucrt64` |
| ESP-IDF v5.5.2 | `IDF_PATH` | `esp_idf.path` | `~/esp/v5.5.2/esp-idf`, `C:/esp/v5.5.2/esp-idf`, `C:/Espressif/frameworks/esp-idf-v5.5.2`, `~/esp/esp-idf` |
| ESP-IDF tools | `IDF_TOOLS_PATH` | `esp_idf.tools_path` | ESP-IDF's own default |
| ESP-IDF Python | `DRIVELINK_IDF_PYTHON` | `esp_idf.python` | none (ESP-IDF picks its own) |

- **Versions stay checked.** Qt 6.12.0 and MinGW GCC 13.1.0 as today; ESP-IDF
  v5.5.2 read from its `tools/cmake/version.cmake`; MSYS2 GCC gains a major
  version check (16) like the Qt compiler's.
- **This PC's ESP-IDF workarounds leave the code, in P4.** `toolchains.py`
  stops forcing `IDF_TOOLS_PATH` and the Python 3.11.2 folder, and on Tarun's
  PC they move into his `workspace.local.toml` (`esp_idf.tools_path`,
  `esp_idf.python`). Both halves need his PC, so they happen together in P4
  (W-8). Until then the workarounds stay as they are; P1 adds the local file
  keys and the doctor's fix lines for the known failure.
- **CMake presets keep today's paths as their defaults**, so an IDE on a
  standard install (and Tarun's PC) keeps working unchanged (W-8). When the
  resolver finds Qt elsewhere, `validate.py` and `dev.py` pass
  `-DCMAKE_CXX_COMPILER` and `-DCMAKE_PREFIX_PATH` and set `PATH` themselves.
  For an IDE on a non-default install, `tools/doctor.py --write-presets`
  writes a gitignored `host/superbuild/CMakeUserPresets.json` with the
  resolved paths.
- **CI keeps working unchanged.** The `windows-qt` action still installs to
  `C:/Qt`, which detection finds; it also exports `DRIVELINK_QT_ROOT` and
  `DRIVELINK_QT_TOOLS` so the logs show what was used. Cache keys that hash the toolchain file stay as they are.
- **Check:** `validate.py`'s pass cache must not reuse a pass made with
  another toolchain; include the resolved toolchain paths in the key if they
  aren't already.

## 4. The doctor (W-7)

`python tools/doctor.py [--for quick|fw|host|bench|all] [--json] [--write-presets]`

- Standard library only; the first check is the Python version (3.11+), with
  a clear message under older Pythons.
- One line per item: found (path, version), missing, or wrong version, each
  with the exact fix command or local file line.
- `--for` picks what a goal needs: `quick` (Python packages, generator, native
  compilers, this OS's host toolchain), `fw` (ESP-IDF), `host` (Qt, WSL distro
  on Windows), `bench` (below), `all`. Exit 0 when everything the goal needs is
  present, 2 otherwise.
- **Repository checks:** every tracked `AGENTS.md` symlink is a real symlink on
  disk (W-3). If not, the fix lines are: turn on Developer Mode,
  `git config core.symlinks true`, then `git checkout -- <the files>`.
- **Bench checks (W-5):** `bench.local.toml` parses with the existing
  `load_inventory`; its protocol ports resolve now (when pyserial is present);
  `DRIVELINK_BENCH_LOCK`, if set, is absolute and its folder writable.
- `validate.py` and `dev.py` print the doctor's fix line for the first missing
  item instead of a bare "not found".

## 5. Developer tools and the bench (W-5)

- **Ports.** `bench_fw.py --port` and `dev.py --endpoint` accept `auto`, the
  new default: the main board's protocol port from `bench.local.toml`,
  resolved by USB serial as the HIL runner does. No inventory and no `--port`
  stops with a message naming both ways. No COM3 default remains in code.
- **VS Code tasks.** `flashPort` and `boardPort` default to `auto`. The six
  host problem matchers get a `linux` override pointing at `build/linux`.
- **JTAG debugger.** `launch.json` stops pinning one GDB release. Preferred:
  `jtag.py` resolves the GDB from the ESP-IDF environment and the doctor
  writes it as a setting in a gitignored `.vscode/settings.json` that
  `launch.json` reads (`${config:...}`). This needs VS Code, the C/C++
  extension and a board on Tarun's PC, so it is done and confirmed in P4. If
  the extension doesn't accept it, keep the pinned path and have the doctor
  check that it exists.
- **docs/bench.md** keeps COM3, COM4 and COM5 as this desk's example and says
  the ports come from the inventory.

## 6. Setup guide and proof (W-4)

- **`docs/setup.md`, "Set up a new PC":** ordered steps for Windows (with WSL)
  and for native Linux, ending with `tools/doctor.py --for all`. Covers Git
  (and the symlink setting), Python 3.11+, `tools/requirements-dev.txt`, Qt
  6.12.0 MinGW (aqt or the Qt installer), MSYS2 UCRT64, ESP-IDF v5.5.2, the
  Ubuntu 26.04 WSL distro and `setup_linux.sh`, Node 22, and the optional
  pieces (Inno Setup, STM32 programmer, Arm and Pico via `setup_windows.py`).
  `docs/development.md` links to it and loses its "On this machine" block,
  which becomes a troubleshooting note.
- **Version files:** `tools/requirements-dev.txt` (pytest, pyserial, PyYAML)
  and `guide/.nvmrc` plus an `engines` entry for Node 22.
- **`.github/workflows/fresh-setup.yml`:** weekly, `workflow_dispatch`, and
  pull requests that change the guide, its script, `requirements-dev.txt`,
  `setup_linux.sh` or the workflow (added in P3, since dispatch only works
  once the file is on `main`); no repository caches, so every run starts
  clean. `doctor.py` and `workspace.py` have their own unit tests in CI, so
  they don't trigger it. On pull requests it stops after the installs and the
  doctor; the uncached builds below run weekly and on dispatch, which keeps a
  PR's wait to the installs.
  - `windows-2025`: follow `docs/setup.md`, installing Qt, MSYS2 and ESP-IDF
    into **non-default folders** with a `workspace.local.toml`, which proves
    the local file path; then `doctor.py --for all`, and outside pull
    requests `validate.py quick` and `validate.py --only fw-s3`.
  - `ubuntu:26.04` container: follow the Linux steps, relying on detection
    only; then the same commands.
  - On Windows the doctor's WSL line may fail, because hosted runners can't
    run WSL (§8); any other failing line fails the job.
  - The steps it runs are taken from `docs/setup.md`'s code blocks, so a change
    to the guide is what the job tests.

## 7. Phases

Each phase is one PR into `main`, built by an AI agent (W-9); CI is the gate.
P1 to P3 run in cloud agent sessions and name in the PR that the local Windows
run is deferred to P4 (W-8). P4 runs in an agent session on Tarun's PC.

| Phase | Where | Scope | Main files |
|---|---|---|---|
| P1 | Cloud agent session | Resolver, local file keys, `-D` overrides with preset defaults kept, MSYS2 version check, `package_win.py` and `install_smoke.py` on the resolver, doctor core (quick, fw and host goals), pass-cache key | `tools/validation/{workspace,config,toolchains,plans}.py`, `package_win.py`, `install_smoke.py`, `.github/actions/windows-qt`, `tools/doctor.py`, `.gitignore`, `docs/workspace.example.toml` |
| P2 | Cloud agent session | `auto` ports (code and unit tests), VS Code task defaults and Linux problem matchers, doctor's symlink and bench checks (tested with a fake inventory and a `core.symlinks=false` clone), bench doc | `bench_fw.py`, `dev.py`, `.vscode/tasks.json`, `tools/doctor.py`, `docs/bench.md` |
| P3 | Cloud agent session | Setup guide, requirements and Node files, development doc cleanup, fresh-setup CI job | `docs/setup.md`, `docs/development.md`, `tools/requirements-dev.txt`, `guide/.nvmrc`, `guide/package.json`, `.github/workflows/fresh-setup.yml` |
| P4 | Agent session on Tarun's PC, with the bench | ESP-IDF workarounds out of `toolchains.py` and into his `workspace.local.toml`; JTAG GDB setting in `launch.json`; every deferred local Windows and WSL check; `auto` ports on the board; fixes found | `tools/validation/toolchains.py`, `.vscode/launch.json`, `jtag.py`, `tools/doctor.py`, `plans/hardware-log.md` |

P2 and P3 follow P1 and can run side by side in separate cloud sessions. P4
starts only when P1 to P3 are all merged.

## 8. Out of scope

- macOS (W-1).
- Testing WSL in CI; hosted runners can't run it (W-4).
- The private `drivelink-hil-ops` runner service (W-5).
- Changing any toolchain version, the firmware, the wire protocol or the GUI.
- Replacing the AGENTS.md symlinks (W-3).

## 9. Open points for the phases

- P1: whether `validate.py`'s pass cache already keys on toolchain paths.
- P4: whether the C/C++ extension reads `miDebuggerPath` from `${config:...}`.
- P3: CI minutes for a weekly Windows ESP-IDF install; if too slow, the Windows
  job may install ESP-IDF monthly and the rest weekly.
