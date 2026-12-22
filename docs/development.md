# Development commands and validation

Run commands from the repository root unless a section says otherwise.
To set up a new PC, follow [setup.md](setup.md) first.
This is the operational reference; agent constraints stay in the scoped
`CLAUDE.md` files. Host build and usage details are in [host/README.md](../host/README.md).

## Commands

**All the checks, one command** (from the repository root, in any shell; it exports ESP-IDF itself):

```bash
python tools/validate.py affected          # before pushing: the checks CI would select for your changes, that this PC can run
python tools/validate.py quick             # generator, native and aux native tests, this OS's host tests; no IDF
python tools/validate.py full              # every check, as CI runs them (30 to 45 min; never required, CI is the gate)
python tools/validate.py --only fw-s3     # one check (--list names them)
```

It defaults locally to `--concurrency builds` (overlapping independent builds while keeping tests serial), skips a check whose code is unchanged since it passed, and writes per-check logs and a summary to `build/validate/`. See [Validation](#validation-toolsvalidatepy) below. Use the commands below to work on one build by hand.

For a one-off command, use the same environment as the repo tools.
The launcher works in PowerShell and Git Bash on Windows and in shells on
Linux and WSL. Use `python3` where that is the installed command. It passes arguments directly to the command and applies the
environment for that invocation. Use repo-relative paths or the shell's
working-directory option in each tool call.

```text
python tools/devenv.py s3 -- idf.py -C firmware/targets/esp32s3 build
python tools/devenv.py h723 -- cmake -S firmware/targets/stm32h723 --preset h723
python tools/devenv.py h723 -- cmake --build firmware/targets/stm32h723/build
```

The IDF profile exports the SDK when needed. If export fails, run
`python tools/doctor.py --for fw` to check the real export and its Python.

**Firmware:**

```bash
idf.py -C firmware/targets/esp32s3 build                 # target esp32s3, from sdkconfig.defaults
idf.py -C firmware/targets/esp32s3 build flash
idf.py -C firmware/targets/esp32s3 menuconfig            # every component tunable is under its Kconfig menu
idf.py -C firmware/targets/esp32s3 fullclean             # when target or config changes leave the build inconsistent
idf.py -C firmware/test/uart_comm build  # the HIL test app
```

**ESP32-S3 aux target** (`aux_controller/targets/esp32s3`, [README](../aux_controller/targets/esp32s3/README.md)). The `aux-s3` check builds SPI and both I2C clock variants in separate directories. Run the commands from inside the target.

```bash
idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build/i2c -D SDKCONFIG=build/i2c/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board_i2c" build
idf.py -B build/i2c_100khz -D SDKCONFIG=build/i2c_100khz/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz" build
idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -p COM5 flash monitor
```

**STM32H723 target** (`firmware/targets/stm32h723`, [README](../firmware/targets/stm32h723/README.md)): bare-metal CMake + Ninja build for `drivelink_h723_loader` and `drivelink_h723_app` using the pinned Arm GNU Toolchain (`14.3.rel1`). First install the Windows toolchain once (`python tools/setup_windows.py arm`), then build and flash:

```powershell
python tools/validate.py --only fw-h723
python tools/bench_fw.py h723 --start
```

**STM32F411 aux target** (`aux_controller/targets/stm32f411`, [README](../aux_controller/targets/stm32f411/README.md)): the WeAct Black Pill aux on the shared STM32 platform (the aux link over SPI2 since Phase 9c, over I2C2 since 9d), built with the same toolchain, CMake and Ninja. The cache variable `DRIVELINK_F411_LINK` picks the image's link (aux_controller/D-20): `spi` (the default, in `build/`), `i2c` at 400 kHz (`build/i2c/`) or `i2c_100khz` (`build/i2c-100khz/`); the normal `build/` refuses an I2C link. The `aux-f411` check builds the SPI aux image in `build/`, the IWDG hang image in `build/startup-hang/` and both I2C images. To build by hand, or to flash over ROM USB DFU ([bench](bench.md#stm32f411-aux-black-pill)):

```powershell
python tools/validate.py --only aux-f411
python tools/devenv.py h723 -- cmake -S aux_controller/targets/stm32f411 --preset f411
python tools/devenv.py h723 -- cmake --build aux_controller/targets/stm32f411/build
python tools/devenv.py h723 -- cmake -S aux_controller/targets/stm32f411 --preset f411-i2c
python tools/devenv.py h723 -- cmake --build aux_controller/targets/stm32f411/build/i2c
python tools/bench_fw.py f411
python tools/bench_fw.py f411 --image i2c
```

`bench_fw.py f411 --image` takes `spi` (default), `i2c` or `i2c_100khz`, builds that image in its folder and refuses a folder whose CMake cache names another link or bench mode, or a binary its stamp doesn't name; `--startup-test hang` is the SPI image only.

**RP2350 HIL fixture** (`fixture/`, [README](../fixture/README.md)): bare-metal CMake + Ninja build (`rp2350-arm-s`) using the pinned Arm GNU Toolchain (`14.3.rel1`), Raspberry Pi Pico SDK (`2.2.0`), and `vendor/tinyusb`. On Windows install `pico` and `picotool` once (`python tools/setup_windows.py pico` and `python tools/setup_windows.py picotool`), then build and flash:

```powershell
python tools/validate.py --only fixture
python tools/bench_fw.py fixture --serial <picoboot-serial>
```

**Native unit tests** (no IDF export needed; CMake 3.20+, a C++23 compiler,
Ninja and Python 3 with PyYAML). On Windows, run:

```powershell
python tools/validate.py --only native --force
```

The validator uses MSYS2 UCRT64's `gcc.exe` and `g++.exe` (GCC 16, version
checked; `C:\msys64\ucrt64\bin` unless `DRIVELINK_UCRT_BIN` or
`msys2.ucrt_bin` in the machine config says otherwise; see
[Toolchain locations](#toolchain-locations)), Qt's CMake/CTest and Ninja, and builds in
`firmware/test/native/build/ucrt64/`. It puts the UCRT64 runtime DLLs first
on the check's PATH. It never falls back to Strawberry or Qt's MinGW compiler;
keep their build directories separate. To run one test by hand:

```powershell
python tools/devenv.py native -- firmware/test/native/build/ucrt64/native_tests.exe -tc="*SetTiming*"
```

On Linux (including the `ubuntu:26.04` native-tests CI container):

```bash
cmake -S firmware/test/native -B firmware/test/native/build -G Ninja
cmake --build firmware/test/native/build
ctest --test-dir firmware/test/native/build --output-on-failure
firmware/test/native/build/native_tests -tc="*SetTiming*"    # one test (doctest filter)
```

**Aux native tests** (the aux firmware common code in `aux_controller/common/`,
[README](../aux_controller/common/README.md), and the S3 target's board files
and pure helpers): their own CMake project,
C++20 without extensions as the aux targets build it, with the same
compilers and tools as the native tests (`build/ucrt64/` on Windows).

```powershell
python tools/validate.py --only aux-native --force
```

```bash
cmake -S aux_controller/test/native -B aux_controller/test/native/build -G Ninja
cmake --build aux_controller/test/native/build
ctest --test-dir aux_controller/test/native/build --output-on-failure
```

**Definitions & `hwcaps`** (after editing anything in `protocol/defs/`, `hwcaps/defs/`, or `vendor/MANIFEST`, regenerate and commit the outputs; the generators need PyYAML, which the IDF Python env and this machine's Python both have):

```bash
python tools/gen/gen.py            # regenerate protocol headers and docs
python tools/gen/gen.py --check    # what CI runs
python -m unittest discover -s tools/gen/tests

python tools/hwcaps/gen.py         # regenerate hwcaps registry and MCU tables
python tools/hwcaps/gen.py --check # what CI runs
python -m unittest discover -s tools/hwcaps/tests

python -m unittest discover -s tools/genlib/tests   # the write-or-check driver and YAML loader both share

python tools/vendor.py --check     # verify vendored files against vendor/MANIFEST
```

**Decision index** (after adding or removing a citation `<initiative>/D-<n>` outside `plans/`, or changing a decision log; cite decisions that way everywhere but in an initiative's own folder, see [agent workflow](agent-workflow.md#decision-citations)):

```bash
python tools/decisions.py          # regenerate docs/decisions/README.md
python tools/decisions.py --check  # stale? (the docs check fails the same way)
python -m unittest tools/tests/test_decisions.py
```

**Agent docs** (the `docs` check, and what a documentation cleanup lost since a
revision: words per file, and the numbers, code identifiers, decision IDs and
link targets no longer there; the PR explains each one):

```bash
python tools/agent_docs.py check
python tools/agent_docs.py compare origin/main firmware/components
```

**Handbook references.** After changing parameter definitions, first-party
Kconfig, S3 release image fragments, board capabilities, or a target's module
list or shared platform limits, run:

```bash
python tools/handbook/reference.py
python tools/handbook/reference.py --check
python -m unittest discover -s tools/handbook/tests
```

Commit the generated [settings](settings.md), [platforms](platforms.md), and
`settings` and `platforms` sections of `guide/src/data/generated.json` with
their sources. The same command updates the test expectations and shared
constants it owns. The `gen` check runs the freshness check and tests without
staging Guide assets. Guide preparation uses the same reference builders.
**Hardware-in-the-loop and smoke tests** (from `firmware/test/uart_comm/`, after `pip install -r requirements.txt`; the board and its ports are in [bench.md](bench.md)):

```bash
pytest pytest_uart_comm.py --port COM3                           # needs the HIL test app flashed
pytest pytest_uart_comm.py --port COM3 -k test_echo_max_payload   # one test
python smoke_protocol_firmware.py --port COM3                      # needs the main firmware flashed
```

**Build traps:**
- **Only what `main` requires is built.** `firmware/targets/esp32s3/CMakeLists.txt` sets `COMPONENTS main esp_driver_usb_serial_jtag`, so an IDF component is compiled only when `main`'s `REQUIRES` / `PRIV_REQUIRES` chain reaches it. `esp_driver_usb_serial_jtag` stays in `COMPONENTS` so `CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y` keeps built-in USB-JTAG powered at boot while `esp_vfs_console` stays excluded. A missing requirement fails the build with a header that is not found; a component that is only linked in drops out without an error. After changing a requirement, compare `idf.py -C firmware/targets/esp32s3 size-components` with the output from before.
- **A changed Kconfig default doesn't reach an existing `sdkconfig`.** After a pull that changes one, delete `firmware/targets/esp32s3/sdkconfig` and `firmware/test/uart_comm/sdkconfig` before building, or the old values stay.
- **Restoring an older sdkconfig.** A copied backup may retain its old timestamp, so Ninja can leave the bench settings in generated headers. Restore normal firmware with `python tools/bench_fw.py normal` (it reconfigures before building); check the generated `sdkconfig.h` in its build directory (`build_r8-xip/config/` by default, `build/config/` with `--image generic`) and verify bench commands are refused on the board.
- **Zero warnings.** The builds have none today, and CI fails on any.
- **Concurrency levels (`--concurrency`).** In F4a three IDF builds ran together, and a timing-sensitive native test failed under the load. `tools/validate.py` therefore provides three levels: `serial` (one check at a time; the CI default), `builds` (the local default: independent `build` steps overlap up to `--max-builds`, while `test` steps take a global lock and never overlap), and `full` (opt-in: `test` steps overlap too). Checks that share a build directory (`fw-s3` and `fw-s3-package` on `firmware/targets/esp32s3/build`, `fw-h723` and `fw-h723-package` on `firmware/targets/stm32h723/build`) or shared cache (`linux-deps`, `docker-ros-jazzy`) lock against each other. When running commands by hand, keep builds and timing-sensitive tests separated the same way.
- **A compiler crash in an IDF file.** Cold builds on this machine used to stop with `internal compiler error: Segmentation fault` (`during RTL pass: ira`) in IDF's `esp_lcd_panel_rgb.c`. The firmware no longer compiles that file. If another IDF file crashes the compiler, run the build again and Ninja resumes. `tools/validate.py` retries once and says so in the result.
- **A new pure source file** must also be added to `firmware/test/native/CMakeLists.txt` (see [test rules](../firmware/test/CLAUDE.md)).

## VS Code tasks (`tools/dev.py`)

The committed `.vscode/tasks.json` covers the everyday commands (Terminal, Run
Task). Ctrl+Shift+B lists the build tasks and "Run Test Task" the test tasks.
Compiler errors go to the Problems panel. Open the repository root as the folder.

| Area | Tasks |
|---|---|
| Firmware | `Firmware build`, `Firmware flash`, `Firmware flash debug`, `Firmware menuconfig`, `Firmware size`, `Firmware fullclean` |
| [JTAG](#jtag-debugging-toolsjtagpy) | `JTAG server`, `JTAG stop`, `JTAG info`, `JTAG backtraces`, `JTAG tasks`, `JTAG decode panic` |
| Host | `Host configure`, `Host build`, `Host tests`, `Host tests (filter)`, `GUI on vdev`, `GUI on board`, `GUI`, `vdev`, `vdev reset state`, `CLI info on board`, `CLI status on board` |
| Checks | `Native tests`, `Validate affected`, `Validate quick`, `Validate full`, `Validate one check` |
| Generated files | `Generate definitions`, `Generate GUI theme`, `Generate notices`, `Generate check` |
| User guide | `Guide setup`, `Guide build`, `Guide serve` |
| Packages | `Package firmware`, `Package H723 firmware`, `Package Windows installer` (Windows only), `Package deb` |
| Release | `Release version` |

- **Ports are asked**, with `auto` as the default: the board's protocol port from `bench.local.toml`, found by USB serial ([bench ports](bench.md#ports-on-this-pc)); type a port such as `COM3` instead to name one. For the flash tasks the prompt is also the confirmation: Escape
  cancels. They run `tools/bench_fw.py`; `Firmware flash debug` needs `Firmware
  flash` afterwards ([guarded bench builds](#guarded-bench-builds)). The flash
  tasks build bench_fw's default image (r8-xip, in `build_r8-xip/` and
  `build_debug_r8-xip/`), while `Firmware build`, `menuconfig` and `size` work on
  the generic image in `build/` with the repo's `sdkconfig`. A menuconfig change
  therefore reaches the board only through `bench_fw.py normal --image generic`.
- **`tools/dev.py`** runs what has no tool of its own, from any shell:
  `python tools/dev.py --help`. It sets up ESP-IDF, Qt and the guide dependencies with
  `validate.py`'s code. On Linux, export ESP-IDF first and start VS Code from that shell.
- **`GUI on vdev`** builds both programs, starts a vdev on port 8765 and stops it
  when the GUI closes. The vdev's state and that GUI's settings are kept in
  `build/dev/`. Only one vdev may run at a time, as two would share the state.
- A new task also goes into the table above; `gen` checks it
  (`tools/tests/test_dev.py`).

## Build and preview the user guide

The user guide under `guide/` is built with Astro 5 + Starlight and requires
Python 3 (with PyYAML), Node.js 22 (`node`, `npm` and `npx`) and the Chromium
of Playwright, which renders Mermaid diagrams to inline SVG at build time
(`rehype-mermaid`, handbook/D-37). `python tools/dev.py guide setup` runs
`npm --prefix guide ci` and then `npx --prefix guide playwright install
chromium`, which puts the browser in Playwright's cache for your user
(`~/.cache/ms-playwright` on Linux, `%LOCALAPPDATA%\ms-playwright` on
Windows; `PLAYWRIGHT_BROWSERS_PATH` moves it). Run it again after
`guide/package-lock.json` changes Playwright's version.
`python tools/doctor.py --for guide` checks all of it.

From the repository root on Ubuntu (`setup_linux.sh guide` adds the
browser's libraries and fonts):

~~~sh
sudo sh tools/setup_linux.sh guide
python3 tools/dev.py guide setup
python3 tools/guide.py build
python3 tools/guide.py serve
~~~

On Windows (with Python 3 + PyYAML and Node 22 on `PATH`):

~~~powershell
python tools/dev.py guide setup
python tools/guide.py build
python tools/guide.py serve
~~~

Open `http://localhost:8000/drivelink_v2/`. This mount matches the GitHub Pages
project path and gives Chromium a secure context for Web Serial. The server
binds only to localhost. For interactive editing with hot reload, run
`python tools/guide.py prepare` once and then `npm --prefix guide run dev`.
Use `python tools/guide.py check` on existing output or run
`python tools/validate.py --only guide` to run the unit tests, build and check.
The guide’s writing rules are in [guide/CLAUDE.md](../guide/CLAUDE.md).

- `prepare` writes `guide/src/data/generated.json` from `VERSION`,
  `packaging/apt/FINGERPRINT`, `guide/screenshots.json` and `protocol/defs/`,
  and syncs vendored `esp-web-tools` scripts and third-party license notices
  into `guide/public/`.
- `build` prepares a temporary JSON file for Astro and syncs the public
  assets. The tracked snapshot stays available to `gen --check`. It executes
  `npm run build` in `guide/` to generate the site and Pagefind index. It
  stages `guide/dist/` atomically into `build/guide/` (override with
  `--out DIR`) and runs `check`. Sidebar entries
  live in `guide/astro.config.mjs`, pages in `guide/src/content/docs/`, and
  synced GUI color tokens in `guide/src/styles/gui-tokens.css` (run
  `python host/gui/theme/gen_theme.py` after updating Figma tokens).
- `build --screenshots DIR --firmware DIR` takes the scenario output (see
  [Shell screenshots](../host/gui/README.md#shell-screenshots)) and an
  extracted firmware package containing `flash_args.json` and the merged
  image. The package must be the generic `esp32s3` image, which the web
  flasher installs on any board. Use the scenarios listed in
  `guide/screenshots.json`. A local build without those inputs shows
  screenshot placeholders and the esptool fallback.
- The firmware download links name the zips of the release in `VERSION`:
  one per ESP32-S3 image (`tools/s3_images.py`) for releases after v0.3.2,
  and the single 16 MB zip up to v0.3.2, when the guide also says the images
  are not released yet (`firmware_entries` in `tools/guide.py`). The esptool
  command uses that release's flags.
- To review the PC bench guide, render the scenario list with the packaged
  desktop app and vdev. Give `scenarios.py` the packaged `--gui`, `--vdev`
  and `--cli` paths. Its figures use mock hardware. Check the wiring diagram
  links with a keyboard and confirm the pin tables are visible in print.
- For the Pi journey, run the `remote-` entries in `guide/screenshots.json`
  with `host/gui/tests/remote_scenarios.py` on Linux. Pass the packaged
  `--gui`, `--agent`, `--vdev` and `--cli` paths and the same `--out` directory
  as the PC scenarios. The discovery screenshot uses simulated discovery.
  The other screens connect to the agent and a virtual device.
- Build the ROS install preview with `python tools/validate.py --only deb
  ros-deb ros-deb-install`. The last check installs from a test-signed
  repository and tests the launch and recovery with vdev behind the installed
  agent on both Jazzy and Lyrical. See the deferred rows in
  [hardware checklist](../plans/hardware-checklist.md) for the Pi
  UART and floor runs.
- `prepare` extracts module, result, detail, and diagnostic data from
  `protocol/defs/` via the protocol generator’s validated model (`tools/gen/model.py`)
  into `guide/src/data/generated.json` for `<ProtocolModules>` and `<ProtocolCodes>`.
  Edit definitions in their source files. See
  [Definitions](protocol/definitions.md) for regeneration of the wire reference.
- `build --release` requires both `--firmware` and `--screenshots`, the exact
  release firmware version, the public Pages apt URL, and the committed apt
  fingerprint. CI supplies the images and firmware packaged for the same tag.
- `combine --apt DIR --out NEW_DIR [--site DIR]` copies the signed apt tree and
  overlays the built guide (default `build/guide/`). It checks every path and
  SHA-256 digest under `dists/` and `pool/` and `drivelink-archive-keyring.asc`
  against the original tree, then runs `check`. CI runs apt verification on the
  result. Use `serve --site NEW_DIR` for a downloaded combined preview.
  CI previews use a temporary signing key. Try their apt instructions in a
  disposable Ubuntu environment.
- `zip --site DIR --out FILE` packs a built guide (default `build/guide/`) for
  reading offline (handbook/D-39): `drivelink-docs-<VERSION>/` holds the site
  under `drivelink_v2/`, a root `index.html` that redirects there and a
  `README.txt`. It runs `check` on the site first and refuses the apt
  repository's paths, and writes sorted entries stamped with
  `SOURCE_DATE_EPOCH` (or 1980-01-01), so the same site gives the same bytes.
  To read it, unzip it, run `python -m http.server 8000` in
  `drivelink-docs-<VERSION>/` and open `http://localhost:8000/drivelink_v2/`.

## Toolchain locations

`tools/validation/workspace.py` supplies machine settings to the launcher,
validator, packager, doctor, and bench tools. Each lookup takes an explicit
argument, an environment override, the optional gitignored
`workspace.local.toml` override, the machine TOML, then detection. Invalid
explicit settings report the path and how to fix it. Relative paths in the
machine TOML resolve from that file. Relative worktree settings resolve from
the repo root.

The machine file is `%LOCALAPPDATA%/DriveLink/workspace.toml` on Windows and
`$XDG_CONFIG_HOME/drivelink/workspace.toml` (default `~/.config/drivelink/workspace.toml`)
on Linux and WSL. `DRIVELINK_WORKSPACE_CONFIG` selects a different file.
Give WSL its own Linux paths. Hosted CI uses its provisioned tools and
job environment.

Copy [workspace.example.toml](workspace.example.toml), or preview a minimal
file with the settings you need. Append `--write-config` to create it.
An existing file can be edited in place.

```text
python tools/doctor.py --set bench.inventory=/path/to/bench.local.toml --set stm32.programmer=/path/to/STM32_Programmer_CLI
```

| Item | Machine key | Environment override |
|---|---|---|
| Qt kit and tools | `qt.root`, `qt.tools` | `DRIVELINK_QT_ROOT`, `DRIVELINK_QT_TOOLS` |
| MSYS2 UCRT64 | `msys2.ucrt_bin` | `DRIVELINK_UCRT_BIN` |
| lld for `host-win` (optional) | `qt.lld` | `DRIVELINK_LLD` |
| ESP-IDF SDK, tools and Python | `esp_idf.path`, `esp_idf.tools_path`, `esp_idf.python` | `IDF_PATH`, `IDF_TOOLS_PATH`, `DRIVELINK_IDF_PYTHON` |
| Arm GNU and Pico SDK | `arm.bin`, `pico.sdk` | `DRIVELINK_ARM_TOOLCHAIN_BIN`, `PICO_SDK_PATH` |
| Flash tools | `stm32.programmer`, `pico.picotool` | `DRIVELINK_STM32_PROGRAMMER_CLI`, `DRIVELINK_PICOTOOL` |
| Bench inventory and locks | `bench.inventory`, `bench.lock`, `bench.h723_lock`, `bench.fixture_lock` | `DRIVELINK_BENCH_INVENTORY`, `DRIVELINK_BENCH_LOCK`, `DRIVELINK_H723_BENCH_LOCK`, `DRIVELINK_FIXTURE_LOCK` |
| Arm GDB, OpenOCD and USB probe | `debug.arm_gdb`, `debug.openocd`, `debug.openocd_config`, `debug.probe_serial` | `DRIVELINK_ARM_GDB`, `DRIVELINK_OPENOCD`, `DRIVELINK_OPENOCD_CONFIG`, `DRIVELINK_DEBUG_PROBE_SERIAL` |
| Inno Setup and WSL | `windows.iscc`, `wsl.distro`, `wsl.usbipd` | `DRIVELINK_ISCC`, `DRIVELINK_WSL_DISTRO`, `DRIVELINK_USBIPD` |
| Cache overrides | `cache.ccache`, `cache.deps` | `DRIVELINK_CCACHE_BIN`, `DRIVELINK_DEPS_CACHE` |
| jscpd for the duplication gate | `dup.jscpd` | `DRIVELINK_JSCPD` |

| Launcher profile | Environment |
|---|---|
| `host` | Qt MinGW and its runtime on Windows, distro host tools on Linux |
| `native` | MSYS2 UCRT64 tests on Windows, distro compilers on Linux |
| `h723` | Pinned Arm GNU, CMake and Ninja |
| `s3` | ESP-IDF build and Xtensa debug tools |
| `fixture` | Arm GNU and the Pico SDK |
| `bench` | Host CLI environment and resolved flash utilities |
| `debug` | Arm GDB and the configured OpenOCD installation |

Run `python tools/doctor.py --for setup|quick|fw|host|bench|debug|guide|all` with one goal
(`guide`: Node 22, PyYAML, the guide's npm dependencies and Chromium; `all` only
informs about those).
`--json` reports each result and its fix. `--for bench` expects a connected
bench. `--probe` explicitly checks whether the configured probe USB serial
enumerates. The Arm probe configuration is optional until that debug setup
is in use. VS Code's S3 JTAG task uses the separate IDF environment.

New worktrees pick up the machine file automatically. CMake build trees
stay with the checkout, and compiler and dependency caches can be reused.
For an IDE launched outside the development environment, generate ignored
files with `--write-presets` and `--write-jtag` as needed. Keep source edits
independent of whether a checkout uses LF or CRLF.

## Validation (`tools/validate.py`)

One script holds the list of checks and their commands. CI calls it with `--only`, so a check runs the same way locally and in CI. It needs only Python 3 (with PyYAML for `gen`, `guide` and `native`), and runs from the repository root in any shell.

| Check | What it runs | Toolchain it sets up |
|---|---|---|
| `guide` | Guide unit tests (`guide/tests/test_build.py`, which runs the Mermaid renderer test `guide/tests/mermaid.test.mjs` in Chromium), `tools/guide.py build` (prepare + Astro/Starlight build with Mermaid rendering + Pagefind), and `tools/guide.py check` (links, anchors, alt text, duplicate IDs including SVG `<defs>`, local assets, apt path collisions). `build` and `check` also check the handbook (`guide/src/content/docs/handbook/`, none yet): every page's front matter has a `kind:` from `HANDBOOK_KINDS` and a non-empty `sources:` list of paths git tracks (only `handbook/index.mdx` may omit it, handbook/D-40), and every `<svg>` a screen reader meets in a handbook page's `<main>` has `role="img"`, a title and a description (a Mermaid fence's `accTitle:` and `accDescr:`, handbook/D-38) | Python 3 with PyYAML, Node 22 (`node`/`npm`), `guide/node_modules` and Playwright's Chromium (`python tools/dev.py guide setup`; on Linux also `sudo sh tools/setup_linux.sh guide`) |
| `hil-unit` | Offline bench library, HIL pytest harness and runner tests | Python with pytest |
| `docs` | `tools/agent_docs.py check` and its tests: in every agent doc (tracked Markdown outside `guide/`, vendored libraries and test data, and every `CLAUDE.md`), relative links and `#anchors` resolve and `blob/main`/`tree/main` links to this repository exist; every `CLAUDE.md` has its `AGENTS.md` symlink; every component directory has a README or is exempt or pending in `tools/agent_docs.yaml`; the index [docs/README.md](README.md) lists every agent doc. Frozen records (`handoffs.md`, `phase-*.md`, the logs in `docs/decisions/` but not its generated index) are not link-checked. In every tracked text file outside `decision_scan_exclude` (`plans/`, vendored libraries, the guide's human content and data, the decision logs), code and YAML comments included, every decision ID is cited as `<initiative>/D-<n>` (no bare `D-<n>`, none after another `/`), and every `<initiative>/D-<n>` names a row of a log; the decision index [docs/decisions/README.md](decisions/README.md) is current (`tools/decisions.py` and its tests). Selected by any agent doc, `plans/` and the skills included, and by the decision tool; for a code-only change the `gen` run of `test_agent_docs` covers the decision IDs | Python with PyYAML |
| `dup` | The duplication tool's tests (`tools/tests/dup`, with a real-jscpd integration test), then `tools/dup.py gate`: jscpd's exact and renamed copies against `tools/dup/baseline.yaml` ([Duplication gate](#duplication-gate-toolsduppy)). Selected by a change to any file jscpd scans | jscpd 5.4.4 (`dup.jscpd`, `DRIVELINK_JSCPD`): `pip install -r tools/requirements-dev.txt` on Windows, `tools/setup_linux.sh dup` on Linux; Python with PyYAML |
| `gen` | `gen.py --check`, `vendor.py --check`, `tools/hwcaps/gen.py --check`, `tools/handbook/reference.py --check`, `version.py --check` (every consumer names the root `VERSION`), the generator tests (`tools/gen/tests`, `tools/hwcaps/tests`, and `tools/genlib/tests` for the driver both share), the script's own tests (`tools/tests`), `protocol.py`, the GUI `Theme` (`gen_theme.py --check` and its tests), the third-party notices (`gen_notices.py --check` for the GUI, the firmware and the CLI and agent packages' `host/notices/`, and its tests) | The Python that runs the script |
| `native` | Configure, build and ctest of `firmware/test/native` (C++23) | Windows: explicitly named MSYS2 UCRT64 GCC 16.2 and Qt CMake/CTest/Ninja, isolated `build/ucrt64/` and runtime PATH. Linux: GCC, CMake/CTest and Ninja from `PATH` |
| `aux-native` | Configure, build and ctest of `aux_controller/test/native` (C++20, no extensions): the aux common code, `hwcaps` built strictly, the S3 and F411 targets' board files (against the generated aux boards) and pure helpers, the F411 target's clock plan, DFU serial and session-id mix, and the runtime's pure parts | The same tools as `native` |
| `host-win` | The `windows-mingw` preset: build, ctest (including the offscreen GUI tests), `install_smoke.py`. Windows only | Qt's MinGW GCC 13.1.0 (version checked), CMake and Ninja, first on `PATH`; Qt 6.12.0 from `C:/Qt/6.12.0/mingw_64` or where [Toolchain locations](#toolchain-locations) points. Links with MSYS2's lld when found (`pacman -S mingw-w64-ucrt-x86_64-lld` in the UCRT64 shell; `qt.lld`), else GNU ld: GNU ld takes one to two minutes per GUI test program, lld about a second. The installer's Release build always links with GNU ld |
| `installer` | `tools/package_win.py`: the `windows-mingw-release` preset, the `windeployqt` staging directory, its notices coverage and a self-contained smoke (Qt and MinGW off `PATH`), then the Inno Setup installer in `build/installer/`. Windows only | As `host-win`, plus Inno Setup 6 (`ISCC`): `winget install --id JRSoftware.InnoSetup -e` |
| `host-linux` | The `linux` preset (with the GUI against Ubuntu's Qt 6.10): build, ctest (not label `agent`), `install_smoke.py` | On Windows it runs inside WSL (the default distro, or `DRIVELINK_WSL_DISTRO`). It first runs `tools/setup_linux.sh --check host` and names the fix when a package is missing |
| `agent` | The `linux-no-gui` preset (GUI off): build `drivelink-agent`, then ctest with label `agent` (`agent-unit`, `agent-integration`: the agent against the vdev and the CLI). `host-linux` skips that label (`-LE agent`), so the tests run once | As `host-linux` (WSL on Windows, build in `~/.cache/drivelink/<worktree>/agent`), but it runs `tools/setup_linux.sh --check agent`: no Qt needed. Part of `quick` on Linux only |
| `deb` | `tools/package_linux.py`, the H3c packages for the Ubuntu release it runs on. It builds the `linux-release` preset (`linux-release-no-gui` where Ubuntu's Qt is below 6.10, so 24.04). Each package is staged under `/usr`: stripped programs, licence and notices in `/usr/share/<package>`, which minimised systems keep, unlike `/usr/share/doc`. The stages bundle no shared library. The staged programs are smoked, the agent with the shipped `agent.json` and then with a vdev device. The packages are `build/deb/<package>_<version>~ubuntu<release>_<arch>.deb`: `drivelink-cli`, `drivelink-agent` (with `host/agent/deploy/`) and, on 26.04, the GUI's `drivelink`. Depends is `dpkg-shlibdeps`' list plus what it cannot see: the QML modules and `drivelink-cli (= version)` for the GUI, `passwd` for the agent | As `host-linux` (WSL on Windows; the stage and build are in `~/.cache/drivelink/<worktree>/linux-release` there). Off Windows it checks the `tools/setup_linux.sh` profile the release needs (`host`, or `agent` without the GUI). Installing them is CI's `linux-install` job (`installed_packages_smoke.py`, `installed_gui_smoke.py --deb`) or `deploy_check.py` on a host with systemd |
| `apt-repo` | `tools/apt_repo.py` (H3d): builds the apt repository from the `deb` check's packages (`build/deb`, or the directory in `DRIVELINK_APT_DEBS`) with a throwaway key (`--complete` in CI for the architectures in `DRIVELINK_APT_ARCHES`, or both when unset), then `verify` checks it with apt itself, rootless: `apt-get update` clean, every package listed at its version and hash, the agent and CLI resolve for the host's suite, and a copy signed by another key, an unsigned copy and a changed index are refused. Layout and signing: [packaging/apt/README.md](../packaging/apt/README.md) | As `deb` (WSL on Windows; the repository is in `~/.cache/drivelink/<worktree>/apt-repo` there, `build/apt` elsewhere). Needs the `base` profile (gpg) and the `deb` check's packages |
| `ros` | `tools/ros_check.sh` builds the superbuild's agent, vdev and CLI, then runs `colcon build` over `protocol/`, `hwcaps/`, `host/libdrivelink` and `host/ros/*` with warnings as errors. `colcon test` runs hardware mapping and integration tests, recovery tests, and the installed bringup launch against vdev behind the agent. Outputs stay under the build directory | WSL on Windows (Lyrical, under `~/.cache/drivelink/<worktree>/ros`) and `build/ros` elsewhere with the installed ROS. Needs the `ros` profile |
| `ros-jazzy` | The `ros` steps on ROS 2 Jazzy (Ubuntu 24.04, GCC 13) in Docker: `tools/ros.Dockerfile` builds `drivelink-ros:jazzy` (`ros:jazzy` plus `setup_linux.sh ros`, cached by Docker), then each phase runs with the checkout mounted read-only and the build in the `drivelink-ros-jazzy` volume | Needs Docker (Docker Desktop on Windows; the check names the fix when it is stopped). CI runs `ros` in `ros:jazzy` instead |
| `ros-deb` | `tools/package_ros.py` stages the five ROS packages, runs Bloom and builds the Debian binaries. It checks the resulting names, versions and exact dependencies between the DriveLink ROS packages. Local packages go in `build/ros-debs/<distro>/` | Docker with the Lyrical and Jazzy images and the `ros-deb` profile. CI runs on the native amd64 and arm64 runners |
| `ros-deb-install` | Builds the Ubuntu 24.04 CLI and agent packages, combines them with the Ubuntu 26.04 `deb` output and the two `ros-deb` outputs, and signs the repository with a test key. It then installs from the signed repo and runs the bringup launch against the installed agent and vdev in both distros | Docker with clean ROS images. Locally run `--only deb ros-deb ros-deb-install` from Ubuntu 26.04 or Windows with WSL set up for the `deb` check. CI tests from the signed `apt-repo` artifact on each architecture |
| `fw-s3`, `fw-s3-hil-app` | `idf.py build` of the firmware and the HIL test app, each from inside its app, failing on any `warning:`. `fw-s3` builds the generic image (`sdkconfig.defaults` alone) and checks its settings with `tools/s3_images.py check` | ESP-IDF: the caller's export or an automatic export using the shared resolver |
| `fw-s3-r8-xip`, `fw-s3-r2-xip` | `idf.py build` of the firmware as the r8-xip or r2-xip image (`sdkconfig.defaults` plus `sdkconfig.r8-xip` or `sdkconfig.r2-xip`) in `build_r8-xip/` or `build_r2-xip/` inside the target, failing on any `warning:`, then `tools/s3_images.py check`: the 4 MB flash setting, XiP with instruction fetch and rodata in PSRAM, the PSRAM mode, and PSRAM required. Local only, like `fw-s3`: CI builds the images in `fw-s3-package` | As `fw-s3` |
| `aux-s3` | ESP32-S3 aux builds for SPI, 400 kHz I2C and 100 kHz I2C (`build/spi`, `build/i2c` and `build/i2c_100khz` inside the target), failing on any `warning:` | As `fw-s3` |
| `fw-s3-package` | Builds and packages each of the three images in turn (generic in `build/`, r8-xip and r2-xip in `build_<image>/`, each XiP sdkconfig started fresh): `idf.py reconfigure build` (the version is read at configure time) failing on any `warning:`, `tools/s3_images.py check`, then `tools/package_fw.py --image <image>`. The packager checks the build's settings against the image, the 4 MB flash size, the app image's embedded version and project name, and the app's size: it fails when the app passes 75 % of the smallest app slot in the build's partition table (0x1F0000 in the 4 MB table), so local and CI runs agree. It then writes `build/firmware/drivelink-firmware-<version>-<name>/` (a merged image for 0x0, the parts at their offsets, the OTA app, the ELF, `flash_args.json` with the image name, `README.txt` naming the image and its boards, `LICENSE.txt`, `NOTICE.txt`, `firmware/targets/esp32s3/notices/THIRD_PARTY_NOTICES.txt`, `SHA256SUMS`) and the same files in `drivelink-firmware-<version>-<name>.zip`, the release asset. `<name>` is the image's release name: `esp32s3`, `esp32s3-r8-xip` or `esp32s3-r2-xip` | As `fw-s3` (esptool comes with ESP-IDF) |
| `fw-h723` | Configures and builds `firmware/targets/stm32h723` (`drivelink_h723_loader` and `drivelink_h723_app`) with Ninja and `arm-none-eabi-gcc`, failing on any `warning:` | Arm GNU Toolchain `14.3.rel1` (`tools/setup_windows.py arm` / `tools/setup_linux.sh arm`), CMake and Ninja |
| `fw-h723-package` | Configures (the version is read at configure time) and builds the normal H723 app, then `tools/package_h723.py`: checks the normal-image record, the stamped descriptor's board, version and ELF SHA-256, the loader descriptor's boot ABI against `memory_map.json` and the slot sizes, and writes the development package `build/firmware-h723/drivelink-h723-firmware-<version>/` (loader and app `.bin` and `.elf`, `memory_map.json`, `flash_args.json`, `README.txt`, `LICENSE.txt`, `NOTICE.txt`, the H723 `THIRD_PARTY_NOTICES.txt`, `SHA256SUMS`). Not uploaded or released (shared USB IDs, multi_controller/D-105) | As `fw-h723` |
| `aux-f411` | Configures and builds `aux_controller/targets/stm32f411` (`drivelink_f411_app`, the SPI aux image on the shared runtime and its STM32 adapters, the F4 `module_adapters`, SPI v1 slave and I2C v1 target) in `build/`, then the IWDG hang image (`DRIVELINK_F411_BENCH_STARTUP=hang`) in `build/startup-hang/`, then the I2C images (`DRIVELINK_F411_LINK=i2c`, `i2c_100khz`) in `build/i2c/` and `build/i2c-100khz/`, failing on any `warning:` | As `fw-h723` |
| `fixture` | Configures and builds `fixture/` (`drivelink_fixture.elf/.bin/.uf2`) with Ninja, `arm-none-eabi-gcc`, and Pico SDK `2.2.0`, failing on any `warning:` | Arm GNU Toolchain `14.3.rel1`, Pico SDK `2.2.0` (`tools/setup_windows.py pico` / `tools/setup_linux.sh arm`), CMake, Ninja and native GCC (`pioasm`) |

- **Modes.** `affected` runs the checks `--affected <base>` would select for CI (default base `origin/main`), counting uncommitted and untracked files too, and leaves to CI, without failing, the ones this PC can't run (another OS's check, a missing toolchain); a change to the validator itself selects `gen` (which runs its tests), not every check as in CI. `quick` is `gen`, `hil-unit`, `native`, `aux-native` and the host check of this OS (on Linux also `agent`). `full` is every check. `--only` and `--skip` pick by name. The summary names the checks a run left out. A `full` run with nothing left out is the full gate. CI is a PR's gate, so a PR never needs a local `full` ([Checks before a PR](#checks-before-a-pr)).
- **Concurrency (`--concurrency`, `--max-builds`).** Checks run under one of three levels: `builds` (the local default), `serial` (one check at a time; the default when `CI` is set), or `full` (opt-in for fast iteration). Every `Step` has a `kind` (`build` or `test`, defaulting to `test`): configure, build, `idf.py build`, Bloom, package, and Docker image steps are `build`, while unit, integration, smoke, and verify steps are `test`. Under `builds`, up to `--max-builds` (default `2`) `build` steps from different checks overlap (each CMake build capped by `--jobs`, and each `idf.py build` taking one build slot), while `test` steps take a global lock and never overlap; under `full`, `test` steps overlap too. Every `build` step also holds one of `DRIVELINK_BUILD_SLOTS` machine-wide build slots (default `2`; `0` turns them off; off in CI), shared by every `validate.py` run on the PC, so several agent sessions' worktrees don't all compile at once; a step that waits prints `waiting for a build slot`, and the JSON report records the wait as the step's `slot_wait_seconds`. The slots are lock files in `%LOCALAPPDATA%/drivelink/build-slots` (`~/.cache/drivelink/build-slots` on Linux), freed by the OS when a run dies. `Check.after` orders dependent checks (`apt-repo` waits for `deb`; `ros-deb-install` waits for `deb` and `ros-deb`), and `Check.locks` serializes checks that share directories or caches (`fw-s3` and `fw-s3-package` share `firmware/targets/esp32s3/build`, `fw-h723` and `fw-h723-package` share `firmware/targets/stm32h723/build`; WSL checks share `linux-deps`; `ros-jazzy` and `ros-deb-install` share `docker-ros-jazzy`). Live result lines print as checks finish, per-check logs stay clean in `build/validate/<check>.log` (`-v` prefixes console lines with `[check] `), `--fail-fast` cancels unstarted checks while letting running steps finish, and `summary.txt` / `summary.json` keep `CHECKS` order via locked atomic writes. Within `host-win` and `host-linux`, CTest uses up to four workers. Every host CTest test sets `DRIVELINK_VDEV_NO_SYNC=1` (`host/cmake/TestEnv.cmake`, so it holds with or without a preset), and test vdevs skip disk flushes ([vdev persistence](../host/vdev/README.md#persistence-and-crashes)); a flush per blob made SAVE outlast the 1.5 s request deadline on Windows runners. `host-concurrency` (`RUN_SERIAL`) and the separate `host-integration` step run alone on both platforms.
- **Unchanged checks are skipped.** A check that passed shows as `pass (unchanged)` until a file in its scoped inputs changes. `--force` runs it anyway.
  - A change under `plans/`, `.claude/`, `.agents/` or `.github/` reruns nothing. A change under `docs/` or to a `.md` file reruns `gen` (and `guide` when under `guide/`). Code changes rerun only the checks whose input paths cover the edited subsystem (`gen` always covers the whole checkout).
  - Passed checks are shared across worktrees in `$(git rev-parse --git-common-dir)/drivelink-validate/passes.json` (keyed by check name and input fingerprint, with atomic writes and file locking on `passes.lock`). Matching passes from any worktree report as `reused` with the originating worktree and revision in `execution.source` (and `[from <worktree> @ <sha7>]` in the console summary when reused from another worktree); log paths are verified by SHA-256 before being claimed. If a downstream consumer check (`apt-repo`, `ros-deb-install`) is going to run, any upstream package producer (`deb`, `ros-deb`) that was reused from another worktree or has stale/missing local artifacts re-runs first so consumers never test stale packages. Corrupt cache files are ignored and healed on the next pass; `--force` still runs the check anyway.
  - Per-worktree state (`warned` flag and build directory) stays in `build/validate/state.json`. Toolchain changes are not seen: use `--force` after one.
- **Build directories and caches** stay warm between runs. The WSL builds live in `~/.cache/drivelink/<worktree>/` inside the distro (on the Linux filesystem, outside `/tmp`, which WSL loses when idle), alongside a `src` symlink to the Windows checkout so `CCACHE_BASEDIR` matches across worktrees, and share `~/.cache/drivelink/ccache` and `~/.cache/drivelink/deps-<hash>` across worktrees. Docker checks (`ros-jazzy`, `ros-deb`, `ros-deb-install`) mount persistent cache volumes for `ccache`, `FetchContent` sources and apt package archives while still running install checks in clean `ros:<distro>` containers. Delete `~/.cache/drivelink/<worktree>` when a worktree is gone.
- **ccache.** `tools/validate.py` sets `CMAKE_C_COMPILER_LAUNCHER`, `CMAKE_CXX_COMPILER_LAUNCHER`, `CCACHE_DIR`, `CCACHE_BASEDIR`, `CCACHE_NOHASHDIR=1`, `CCACHE_COMPILERCHECK=content`, and `CCACHE_MAXSIZE` (`20G` locally, also for the WSL cache) for every CMake check (`native`, `host-win`, `installer`, `host-linux`, `agent`, `deb`, and native Linux `ros`) so worktrees share cached objects (`%LOCALAPPDATA%/drivelink/ccache` on Windows, `~/.cache/drivelink/ccache` in WSL/Linux). Windows discovers the pinned DriveLink ccache by default and accepts the documented cache override. The IDF export enables ccache for Windows IDF checks; `validate.py` puts the pinned ccache ahead of IDF's own on `PATH` and points it at the same shared folder, so IDF objects are shared across worktrees too (IDF's own ccache used `%LOCALAPPDATA%/ccache` at 5 GB; once the shared cache is warm, that folder can be deleted). Outside CI, `DRIVELINK_DEPS_CACHE` defaults to `%LOCALAPPDATA%/drivelink/deps-<hash>` (`~/.cache/drivelink/deps-<hash>` on Linux), so a new worktree's configure reuses the FetchContent sources instead of downloading them; `host/cmake/SharedDeps.cmake` locks that folder while a configure populates it. The GUI tests take the paths of the vdev, the agent and the checkout from a small generated source (`host/gui/tests/test_paths.hpp`), and the H723 version define reaches only the four files that read it, so these large sources compile alike in every worktree and commit. Docker checks (`ros-jazzy`, `ros-deb`, `ros-deb-install`) use `ccache` inside persistent Docker volumes. Missing `ccache` never fails a check: the run proceeds and reports `ccache: off` (`CCACHE_DISABLE=1` opts out everywhere). Cached objects replay their warnings, so the warning scan still sees them.
- **Warnings.** The scan sees only the files compiled in that run. After a run that found warnings, the next run deletes that app's build directory and compiles everything. So fix the warning; a rerun never makes it go away. CI always builds from clean.
- **Compiler crashes.** A step that fails with `internal compiler error` in its output runs once more (see "Build traps" in this guide). If it then passes, the result says `pass (after one retry of a compiler crash)`. Nothing else is retried: a failing test fails the check.
- **Missing tools.** Every check's toolchain is looked up before anything runs. A check that can't run shows as `UNAVAILABLE` and fails the run.
- **Results.** One line per check with its time. A failure prints the end of its output. The full output is `build/validate/<check>.log`, and `build/validate/summary.txt` is the text for the PR's validation section: it has the revision and says what was not run.
- **Process output.** Commands write to a temporary file that the validator tails.
  Completion follows the command's exit, so a crashed test's descendant retaining
  stdout cannot leave validation waiting forever for pipe EOF. Partial final lines
  and nonzero exit codes are retained; failed tests are not retried.
- **Agent report.** Every completed validation invocation also writes
  `build/validate/summary.json` automatically; no extra flag is needed. Read this
  first to establish verification state, then open only the relevant log.
  `--list`, argument errors and interrupted/unhandled failures do not publish a
  report; the file describes the last completed invocation. Check its timestamps
  and source before using it as evidence for current work.
- **Adding a check:** one `Check` entry in `CHECKS`, its name in the CI job that has its toolchain, and that job in `CI_JOBS` (a new job also gets the `changes` gate; see "CI"). `tools/tests` fails when `CI_JOBS` and `ci.yml` disagree.
- **Hardware.** The script never flashes a board or opens a serial port. The HIL and smoke tests above stay separate and explicit.

### Checks before a PR

**CI is the gate.** On every pull request, CI runs the path-filtered jobs whose inputs the PR touches, in their `amd64` cells. Pushes to `main`, `v*` tags and `workflow_dispatch` run every job on both architectures. Every selected CI job must pass before a merge. Local checks are for iterating: CI runs the full gate about three times faster than this PC, so a local `full` is never required.

**Run a full CI on demand.** The `ci:full` label makes a PR's CI run every job on both architectures (`validate.py --affected --full`). Adding the label restarts CI. Add it only when a full run is needed:
- a toolchain, dependency or CI image change whose jobs the path filter doesn't widen;
- a promote PR from a long-lived branch;
- a change that may behave differently on `arm64` (packages, ROS, native code with architecture-specific paths);
- when a reviewer asks.

A change under `.github/`, `tools/validate.py`, `tools/validation/` or `tools/ci.Dockerfile` already selects every job, though only in its `amd64` cells.

**Locally, while iterating:**
- Run the check closest to the change with `--only`, using the table below. CI runs the same checks.
- Before pushing, run `python tools/validate.py affected`: exactly the checks CI will select for the branch, minus what this PC can't run. Checks that already passed on unchanged inputs are reused, so the `--only` runs cost nothing again. `quick` is a fixed set and is no longer the pre-push step.

`gen` always runs in CI; `native` too, unless the change is only docs or guide. `dup` runs for any change to code jscpd scans; a new copy fails it ([Duplication gate](#duplication-gate-toolsduppy)).

| What changes | Checks to iterate with besides `gen` and `native` |
|---|---|
| ESP32-S3 firmware | `fw-s3`; also `fw-s3-r8-xip` and `fw-s3-r2-xip` for anything that may differ between the images (sdkconfig fragments, PSRAM, capture memory, flash layout) |
| `firmware/platforms/stm32/` | `fw-h723`, `fw-h723-package`, `aux-f411` and `native` |
| `aux_controller/targets/stm32f411/` | `aux-f411` and `aux-native` (only `gen` when `notices/` changes) |
| `firmware/targets/stm32h723/`, `firmware/components/fw_update/` | `fw-h723` and `fw-h723-package` (only the package and `gen` when `notices/` changes; `fw_update` also `native`) |
| `uart_comm`, Kconfig or sdkconfig fragments, the HIL app | also `fw-s3-hil-app` |
| Definitions, generator output, `protocol/`, the wire | `fw-s3`, `host-win` |
| `hwcaps/`, its generators, or `vendor/` | `native` (`hwcaps` tests), `aux-native` and `gen` (`vendor.py --check`, `hwcaps` generator); a change to `hwcaps/` itself also `fw-s3`, `fw-h723` and `host-win` (core, H723 and `libdrivelink` link it) |
| Host library, CLI, vdev or GUI | `host-win`; `host-linux` for Linux, serial or PTY code |
| Agent, or what it uses of the host library or wire | `agent` |
| ROS packages, or what they use of the host library | `ros` |
| Installer, `.deb`, apt, ROS or firmware packages | the check of that package |
| Guide, or text the guide includes | `guide` |
| Agent docs: Markdown outside `guide/`, `plans/` and the skills included | `docs` |
| `aux_controller/common/`, the aux link in `protocol/` | `aux-native` and `native` (DriveLink's aux link node runs against the aux common code there), `host-win` (vdev's `bus.sim` builds it; `host-aux`) and `aux-s3`; plus the `protocol/` row for `protocol/` |
| `aux_controller/targets/esp32s3/`, or the firmware HALs it uses (`motor_hal`, `rotary_encoder_hal`, `servo_hal`, `rtos_util`) | `aux-s3` and `aux-native` (the board files and pure helpers) |

- On Linux, `host-linux` takes the place of `host-win`. A check that cannot run on the PC is left to CI and named in the PR.
- **Keep `native` local** (`affected` runs it when its inputs change). CI runs it only on Linux, the PC with UCRT64 GCC.
- **A new or changed check, or its toolchain,** runs once locally on Windows (and in WSL for the Linux checks the PC runs). CI covers only its own runners, and the PC's setup (Windows installs, WSL) is part of the check. Nothing else needs a local `full`.
- **Run the bare-board checks** of the affected area when firmware behavior on the device changes, not for comments, docs or a new descriptor hash alone. Follow the standing approval and per-run approval conditions in the [bench rules](bench.md#hil-pin-approval), restore the configuration, and log the run. Without the board, motor or sensor the check becomes a deferred item in the [hardware checklist](../plans/hardware-checklist.md) and does not block the PR.
- **The PR says** which checks ran locally, at which commit, which are left to CI, and whether it carries `ci:full`.
- **Every selected CI job must pass before a merge** (jobs skipped by the path filter count as passing; jobs that run only on a tag aside). Rerun a failure that looks unrelated and name it in the PR, whether or not the rerun passes.

### Automated bench runs

Install pytest and pyserial for the Windows host Python and build the host
tools. Populate the untracked `bench.local.toml` using
[the inventory template](bench.example.toml). Verify the selected board's
identity, ports, and unloaded wiring before starting. The runner selects one
board per invocation and defaults to the ESP32-S3. Stack headroom comes from
`GetTaskStats` (`cli task-stats`) over the protocol link.

    python tools/hil.py status
    python tools/hil.py affected origin/main --json
    python tools/hil.py run --suite bare-bench
    python tools/hil.py status --board h723
    python tools/hil.py run --board h723 --suite bare
    python tools/hil.py run --affected origin/main
    python tools/hil.py review RUN
    python tools/hil.py log RUN

`--suite bare` selects normal firmware. On the S3, `bare-bench` adds the crash,
watchdog, stall and bench stack cases, and `nightly` also includes the UART HIL
app and qualified Harness v1, then runs the normal-image cases again on the
generic S3 image (`normal` and `bench` are r8-xip builds; see
[bench.md](bench.md#hil-runner-and-recovery) for `--generic` and
`hil.py release-check`). The H723's `bare`, `bare-bench`, and `nightly`
suites all use the normal app and run pinless conformance, CDC ping, clock
checks, and stack checks. Use `--suite nightly --only test_uart_comm` for the UART
campaign alone, or `--suite bare --only test_conformance` for descriptor-driven
module conformance. `hil.py affected BASE [--worktree] [--json]` inspects and
`hil.py run --affected BASE [--worktree]` runs the suite and `-k` filter
selected from `BASE...HEAD` (plus uncommitted working-tree changes with
`--worktree`). When no HIL path changed, `run --affected` prints the reason
and exits 0 without a run folder or log row; a git error exits 3, so pass
`--suite` instead. Use `--cli PATH` for a host binary outside the default build.
Writes to the hardware log require an explicit `log RUN --write`. Run folders
are created beside the shared lock, in the primary checkout's `build/hil/`, from
any worktree, or beside the selected board's lock override. The S3's guarded
app-slot flash runs in the exported ESP-IDF Python. The H723 uses the Arm
toolchain and STM32CubeProgrammer to flash the app sectors over UID-matched DFU.

The private workflow invokes `hil.py run --suite nightly` once per board at
the same DriveLink SHA and reports both outcomes. The first invocation that
builds the host uses `--build-host`, which runs `validate.py --only host-win
--force` under the board lock. After validation passes, the other invocation
can reuse that `--cli` build. `--ci-result` writes JSON with `status: busy` for a live lock owner,
`status: empty` when affected selection finds no work, or `status: reported`
with the exact `report_dir` and `verdict`. A busy receipt has exit 0. Check
the receipt status before interpreting the exit code or uploading evidence.
See [scheduled bench setup](bench.md#scheduled-windows-bench).

The `hil-unit` validation check and hosted CI job are hardware-free. The
physical gate and the recovery procedure are in [bench.md](bench.md#hil-runner-and-recovery).

### JSON report (schema version 1)

- Top-level fields: `schema_version`, UTC `started_at`/`finished_at`,
  `concurrency` (`serial`/`builds`/`full`), `source`
  (`revision`: full Git SHA, `dirty`: boolean, `worktree`: resolved checkout path; revision/dirty null if unknown), `request`
  (`mode`, `only`, `skip`, `force`, `fail_fast`, `concurrency`, `max_builds`),
  `status` (`passed`/`failed`),
  `full_gate_passed`, `hardware_status` (always `not_run`), `omitted_checks`,
  and `checks` in validator order, for checks supported on the current OS.
- Each check has `name`, `status` (`passed`, `reused`, `failed`, `unavailable`,
  `not_selected`, `skipped_after_failure`), `input_fingerprint`,
  `duration_seconds`, `steps` (`[{title, kind, started_at, finished_at, duration_seconds}]`
  for steps executed in this run, including up to a failing step; `null` when no steps
  ran), absolute `log_path`, `failure_reason`, `diagnostic_excerpt`,
  `execution`, `compiler_crash_retried`, `ccache` (`"on"`, `"off"`, or `null`
  when ccache does not apply or no steps executed), and `concurrency`
  (`serial`/`builds`/`full` when executed, or `null` when not run). Inapplicable/unknown values are null;
  fingerprints are null in CI. Unavailable/unexecuted checks never point to stale logs.
- `execution` records the actual attempt's `source` (including originating `worktree`, `revision`, and `dirty`) and UTC start/end timestamps.
  A reused check retains its original execution (including across worktrees via `passes.json`); its duration is null because no
  test ran now. Old cache entries reuse as before but have null execution/retry
  provenance. Missing log files produce null paths. The top-level source always
  identifies the current invocation, not the cached execution.
- `full_gate_passed` requires `full` mode, no omitted supported checks and no
  failures/unavailable/skipped checks. A partial run can have `status: passed`
  while this field is false. Hardware and toolchain freshness are not certified;
  existing `--force` rules still apply. Reports are replaced atomically.
- Under GitHub Actions (`GITHUB_ACTIONS` with `GITHUB_STEP_SUMMARY` set),
  `validate.py` also appends a Markdown table of selected checks and per-step
  timings to `$GITHUB_STEP_SUMMARY`.

## Duplication gate (`tools/dup.py`)

[jscpd](https://github.com/kucherenko/jscpd) 5.4.4 finds copied code at 50
tokens and 5 lines or more (code_duplication/D-22). `tools/dup.py` joins its pairs into copy
groups, tags every place with its component (`tools/dup/components.yaml`)
and compares the groups with `tools/dup/baseline.yaml`, one entry per group.
The matching rules, the report files and the baseline format are in
[tools/dup/README.md](../tools/dup/README.md); the design is
[plans/code_duplication/design.md](../plans/code_duplication/design.md).

```text
python tools/validate.py --only dup     # the tests, then the gate (what CI runs)
python tools/dup.py gate                # exit 1 on a new, grown or stale copy
python tools/dup.py nightly             # adds near-miss copies; reports only
python tools/dup.py deep                # adds semantic copies and priority scores; reports only
python tools/dup.py update              # refresh the baseline after a move, rename or removal
python tools/dup.py accept FILE:LINE --category CATEGORY --reason "why"
python tools/dup.py jscpd -- ARGS       # any other jscpd command, with the repo's settings
python tools/dup.py mcp                 # jscpd's MCP server, for agents
```

The reports go to `build/dup/<level>/`: `dup-report.txt` (read this first),
`dup-report.json`, `summary.md`, and jscpd's JSON and SARIF; `nightly` and
`deep` add jscpd's HTML report (`html/index.html`).

**The PR gate** covers exact and renamed copies (same tokens, or same
structure with renamed identifiers). It fails on:

- **a new copy**, or a new place of a known copy: remove the copy, usually by
  moving it to a shared function or library, or `accept` it with a category
  below;
- **a grown copy** (more tokens than its entry): the same choices;
- **a stale entry** (a place the baseline holds that is no longer copied): run
  `update`.

A known copy whose lines moved, whose file was renamed or whose comments
changed passes as out of date; `update` refreshes it. The failure names each
place and the command that fixes it.

**How the baseline changes.** Only `tools/dup.py` writes it: `update` after a
move, rename or removal, `accept` for a copy that stays, and once,
`update --init`, which recorded the copies the repo had when the gate started
as `existing`. In a review, a baseline diff that adds an entry is a copy the
PR keeps on purpose, so its category and reason are part of the review.
Edit by hand only a group's category and its fields.

**Acceptable duplication.** A copy may stay, as a baseline entry with its
category, when it is one of these:

| Category | When | Needs |
|---|---|---|
| `per-mcu-hot-path` | Per-MCU hot-path code, where sharing it would break a measured performance, memory or build constraint, or where the entry states the reasoning explicitly. "Shared code is slower" is never assumed | `reason` and `measurement` (the measured constraint, or the explicit reasoning) |
| `test-arrange` | Test arrange blocks that read better inline than behind a helper | `reason` |
| `coincidental` | Code that looks alike but changes for different reasons and would drift apart again | `reason` |
| `independent-implementation` | A test oracle or reference model that must not share code with what it checks | `reason` |
| `hardware-sequence` | Register or bus sequences a datasheet or reference manual dictates | `reason`, naming the document section |
| `disproportionate-cost` | Sharing would add complexity out of proportion to the copy, or a resource overhead that is verified, or expected and substantial | `reason` |
| `temporary` | Allowed only until an expiry condition | `reason`, `issue` (the tracking issue URL) and `expires` (a date, `YYYY-MM-DD`, or an event such as "when phase X merges") |

`existing` marks the copies recorded by `update --init` that nobody has
reviewed yet; `accept` never sets it. The nightly and deep runs list
`temporary` entries whose date has passed; the gate never fails on a date,
so a deadline never blocks an unrelated PR.

**Components.** Copies that cross components usually belong in a shared
library; the reports list them first. A pair of folders whose likeness is
expected (two implementations of one interface, say) can be listed under
`isolated` in `components.yaml` with a reason, and jscpd then skips copies
between them.

### Nightly and deep runs (`.github/workflows/dup.yml`)

The two report levels run on a schedule and never fail on a copy:

| Level | Adds to the gate's kinds | Runs (UTC) | Timeout |
|---|---|---|---|
| `nightly` | near-miss copies: functions with a similar syntax tree (similarity 0.8, 50 tokens or more) | every day at 01:23 | 15 min |
| `deep` | semantic copies (functions an embedding model finds alike: 0.6 across languages, 0.825 within one), a priority score per group, and the trend over the last 30 commits | Sundays at 02:47 | 120 min |

The presets are code_duplication/D-29 ([tools/dup/README.md](../tools/dup/README.md#near-miss-and-semantic-copies)).
Each run writes its job summary and uploads its reports as `dup-nightly` or
`dup-deep`. A pull request that changes `tools/dup.py`, `tools/dup/jscpd.json`,
`tools/dup/components.yaml`, its tests or the workflow runs both levels, and
posts nothing (PRs that only update `tools/dup/baseline.yaml` run the `dup`
gate in `ci.yml`, not `dup.yml`).

**The tracking issue.** On `main`, each run rewrites its own section of the
one open issue labelled `duplication-report` (it creates the label and the
issue the first time), and keeps the other level's section and any text
around them. It adds a comment only when its counts changed or an expired
`temporary` entry appeared, so the issue's subscribers hear of changes only.
`python tools/dup.py issue LEVEL --current FILE` renders the same body and
comment locally from the level's `dup-report.json`.

**Priority scores.** `deep` scores each copy group from the signals of
[design §11](../plans/code_duplication/design.md#11-reductions-d-16-d-17)
and lists the highest, with their reasons, in its summary and the issue.
One signal counts the commits that changed two or more of a group's copies
(`git log -L` on each copy's lines, code_duplication/D-30); it needs full history, so the
deep job checks it out, and locally a shallow clone gives no counts. The
critical areas are `critical` in `tools/dup/components.yaml`.

**A deep run by hand.** Actions › Duplication reports › Run workflow, level
`deep` (the default) or `nightly`, on `main` to update the issue. Locally,
`python tools/dup.py deep`.

**The embedding model.** `deep` needs jscpd's CodeRankEmbed model (548 MB).
When it is missing, `deep` says so and downloads it first, into
`JSCPD_CACHE_DIR`, or by default `%LOCALAPPDATA%\jscpd\cache` on Windows,
`~/Library/Caches/jscpd` on macOS, and `$XDG_CACHE_HOME/jscpd` or
`~/.cache/jscpd` on Linux. jscpd keeps the code's vectors there too, so a
later run embeds only changed code: a run with no saved vectors embeds
every function, about 70 minutes on a 4-core runner, and one with them
takes seconds. In CI the model is cached once per jscpd pin and the vectors
after each deep run; the nightly job restores the vectors so GitHub doesn't
drop them between weekly runs.

### Agents (`python tools/dup.py mcp` and `jscpd --`)

`python tools/dup.py mcp` runs jscpd's MCP server (`jscpd --mcp`) from the
repo root with `jscpd.json`, looking for exact and renamed copies unless a
call names other kinds. The project files start it for Claude Code
(`.mcp.json`), Codex (`.codex/config.toml`, read only when the project is
trusted) and Antigravity (`.agents/plugins/jscpd/mcp_config.json`, packaged
as a workspace plugin with `plugin.json`). For an agent without a
project file, or to add it once for every project, start
`python <checkout>/tools/dup.py mcp` as a stdio server; it takes no
arguments or environment. For example,
`claude mcp add --scope user jscpd -- python <checkout>/tools/dup.py mcp`.

`python tools/dup.py jscpd -- ARGS` runs any other jscpd command with the
repo's settings and exits with jscpd's code; the jscpd skills
([agent workflow](agent-workflow.md#duplication)) use it. An `--ignore` in
ARGS replaces the config's ignore list rather than adding to it.

The project files run `python`. No one name works everywhere: some Linux
images have only `python3`, and on Windows `python3` can be the Microsoft
Store stub. Where `python` is missing, add the server yourself with the
interpreter that works there.

## Version (`VERSION`)

The root `VERSION` (semver) is the one version of the repository.
`cmake/DriveLinkVersion.cmake` gives it to every CMake project before
`project()`: the firmware and HIL app as `PROJECT_VER` (GET_INFO's
`firmware_version`; `bench_fw.py`'s `-D PROJECT_VER` wins), `protocol/`,
`libdrivelink/` and the superbuild, the GUI's About, the installer and the
`.deb` packages (with `~ubuntu<release>` appended). A build at a clean checkout of tag `v<VERSION>` uses it as is; any
other build appends `+g<sha7>`, and `.dirty` with modified tracked files (git is
read at configure time). An environment `DRIVELINK_VERSION_FULL`
(`<VERSION>[+suffix]`) wins in both: `validate.py` passes the Windows
checkout's version to the `deb` build in WSL, whose git cannot read a Windows
worktree. vdev reports `<VERSION>-vdev`. The `package.xml` files repeat it
literally. `python tools/version.py --check` (in `gen`) fails on any
mismatch, and `python tools/version.py` prints the full version.

To release, run `python tools/release.py <VERSION>` (or the VS Code task
`Release version`), or edit `VERSION` and the five `package.xml` files, merge,
then push tag `v<VERSION>` on that commit. Before the tag, `python tools/hil.py
release-check <commit>` on the bench PC must pass: a nightly of that commit
green on both the r8-xip and the generic S3 image. No workflow checks this. CI runs every job on the tag; when all pass,
its `release` job checks the tag against `VERSION` and that every package
carries the plain version, and publishes a GitHub Release with
one firmware zip per ESP32-S3 image (`drivelink-firmware-<version>-esp32s3.zip`,
`-esp32s3-r8-xip.zip` and `-esp32s3-r2-xip.zip`, as `fw-s3-package` wrote them),
`DriveLink-<version>-setup.exe`, 26
`.deb` packages, and `SHA256SUMS`. The Debian packages include the CLI and
agent for Ubuntu 26.04 and 24.04, the GUI for 26.04, and the four DriveLink
ROS packages for Lyrical and Jazzy, all for amd64 and arm64. Then
`apt-publish` signs those packages into the apt
repository on GitHub Pages ([packaging/apt/README.md](../packaging/apt/README.md)).

## Linux packages (`tools/setup_linux.sh`)

The one list of Ubuntu packages, for the WSL distro and the CI containers
(26.04; the `agent` profile also on 24.04, where CI builds the packages
without the GUI). It installs only what is missing and never removes or
upgrades anything.

| Profile | Packages for | Used by |
|---|---|---|
| `base` | compilers, CMake, Ninja, `ccache`, Python 3, PyYAML, git, gpg | `gen`, `native`, `aux-native` (CI native-tests), `apt-repo` |
| `agent` | the `base` packages (the GUI-less superbuild; no Qt) | `agent` (WSL and CI), `deb` on 24.04 (CI) |
| `host` (default) | `base` plus Ubuntu's Qt 6.10 development packages, the QML modules (including Qt Quick Dialogs for the GUI's file picker) and the offscreen platform plugin | `host-linux` and `deb` on 26.04 (WSL and CI) |
| `ros` | `base` plus ROS 2 (Lyrical on 26.04, Jazzy on 24.04), with `ros-base`, `ros2-control`, `ros2-controllers`, `ament-cmake-gtest`, `xacro`, `robot-state-publisher` and `ros-dev-tools` (colcon, rosdep). The setup script adds the ROS apt source when needed and checks the key fingerprint | `ros` (WSL and CI), `ros-jazzy` (its image) |
| `ros-deb` | `base` plus Bloom, rosdep, Debian packaging tools and the ROS build dependencies (`hardware_interface`, `controller_manager_msgs`, `diagnostic_msgs`, `pluginlib`, `rclcpp_lifecycle`). Any additional Build-Depends from the generated control file are installed on demand | `ros-deb` |
| `arm` | `base` plus pinned Arm GNU Toolchain `14.3.rel1` in `/opt/arm-gnu-toolchain-14.3.rel1` (`x86_64` and `aarch64`) | `fw-h723`, `aux-f411` (`amd64`-only in CI) |
| `guide` | `python3`, `python3-yaml`, `ca-certificates`, and the libraries and fonts Playwright's Chromium needs (its `install-deps chromium` list for Ubuntu 24.04 and 26.04, `fonts-liberation`); a note when Node 22 is missing. The browser itself comes from `python tools/dev.py guide setup`, as the user | `guide` (local and CI) |
| `dup` | `python3`, `pipx`, `ca-certificates`, then the pinned jscpd 5.4.4 through pipx (in `/opt/pipx`, the program in `/usr/local/bin/jscpd`) | `dup` (local; CI installs jscpd with pip) |

```bash
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh host
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh ros    # the ros check (H4a)
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh dup    # jscpd for the dup check
```

`sh tools/setup_linux.sh --check <profile>` only reports what is missing; `host-linux`
runs it first. `.gitattributes` keeps
`*.sh` at LF, because WSL runs the scripts from the Windows checkout.

## Windows tools (`tools/setup_windows.py`)

`tools/setup_windows.py` downloads, SHA-256-verifies, and unpacks the pinned
Windows `ccache` (`%LOCALAPPDATA%/drivelink/tools/ccache-<ver>/`) and Arm GNU
Toolchain `14.3.rel1` (`%LOCALAPPDATA%/drivelink/tools/arm-gnu-toolchain-14.3.rel1/`):

```powershell
python tools/setup_windows.py ccache
python tools/setup_windows.py ccache --check
python tools/setup_windows.py arm
python tools/setup_windows.py arm --check
```

On Windows, `validate.py` uses the pinned installation by default. Set
`cache.ccache` or `DRIVELINK_CCACHE_BIN` for a different installation. Cached
objects are shared across worktrees in `%LOCALAPPDATA%/drivelink/ccache`.

## CI (`.github/workflows/ci.yml` and `.github/workflows/docs.yml`)

CI runs on every pull request (`opened`, `synchronize`, `reopened`, `labeled`, where `labeled` restarts CI only for `ci:full`), on pushes to `main`, on pushed release tags (`v*`), on a monthly UTC schedule (`0 3 1 * *`), and on `workflow_dispatch`. Each job provides a toolchain and calls `tools/validate.py --only <checks>`; the commands are in the script. Every job sets a job-level `timeout-minutes` of roughly 3× its measured runtime (10-minute floor; `host-windows-tests` and `host-windows-package` keep 45- and 30-minute step timeouts inside 55- and 35-minute job timeouts so diagnostic artifacts still upload on a step timeout), and appends per-step `validate.py` timings to the GitHub Actions step summary. Profiled Linux/ROS CI jobs run inside prebuilt public GHCR images (`ghcr.io/<owner>/drivelink-ci`) built from `tools/ci.Dockerfile` (`ubuntu:<release>`) and `tools/ros.Dockerfile` (`ros:<distro>`) using `tools/setup_linux.sh` ("Linux packages" below) and verify them with `sh tools/setup_linux.sh --check <profile>`, falling back to stock `ubuntu:`/`ros:` images plus `tools/setup_linux.sh <profile>` on PRs when a prebuilt tag is missing or on `v*` release tags, so `ci.yml` holds no package list.
- **Path filter, architecture selection, and prebuilt image tags (`changes`, `images-build`, `images`).** The first job, `changes`, runs `tools/validate.py --affected` and `tools/validate.py --ci-images`, emitting the selected `jobs`, `arches`, dynamic `matrices` for `linux-package`, `linux-install`, `ros-deb`, and `apt-install`, and content-hashed GHCR image refs (`<profile>-<base>-<hash>`, where `<hash>` covers the monthly UTC `YYYY-MM` epoch, `tools/setup_linux.sh`, and the relevant Dockerfile):
  - On a pull request (`--affected <base sha>`), each job runs only when the PR's commits touch one of its checks' scoped inputs (the fingerprint pathspecs), its own `inputs` in `CI_JOBS` (such as the smoke scripts in `linux-install`), or a running job needs it. A plans-only or skills-only PR runs `changes` and `docs`, and a docs-only PR adds `native-tests` (for `gen`). Skipped jobs count as passing.
  - On a pull request the `guide` check doesn't select `guide-preview`, because that job needs `host-linux-tests`, `firmware-package` and `apt-repo` (so the Linux and ROS `.deb` builds too), and `docs.yml` already builds and checks the guide on the PR. A guide-only PR runs `native-tests` and `docs.yml`. `docs.yml` triggers on every input of the `guide` check, so it covers these PRs. `guide-preview` still runs on a PR when its own inputs (`tools/apt_repo.py`, `tools/package_fw.py`, `guide/screenshots.json`) or the CI itself change, with `ci:full`, and on every push to `main`, tag, monthly schedule and `workflow_dispatch`.
  - Pull requests run `amd64` matrix cells by default. Adding the `ci:full` label passes `--full`, which selects every job on both architectures, on demand (see [Checks before a PR](#checks-before-a-pr)).
  - Pushes to `main`, `v*` tags, `workflow_dispatch`, schedules, any change under `.github/`, `tools/validate.py`, or `tools/ci.Dockerfile`, or a git error (with a warning) select every job; pushes to `main`, tags, `workflow_dispatch`, schedules, and git errors also select both `amd64` and `arm64`.
  - When any needed image tag or architecture is missing on GHCR during a non-tag `push`, `workflow_dispatch`, or `schedule` run (e.g. a change to `tools/setup_linux.sh` or a new monthly UTC epoch; GHCR lookup errors fail `changes` instead of rebuilding), `images-build` builds the missing per-architecture images natively on `ubuntu-latest` (`amd64`) and `ubuntu-24.04-arm` (`arm64`) and refuses to overwrite any existing GHCR tag, and `images` publishes the final manifest tags before downstream profiled jobs run. Pull requests never push to GHCR (`images-build` and `images` are skipped): if a PR's selected architecture is missing on GHCR (including fork PRs or `setup_linux.sh` edits), `changes` emits the stock `ubuntu:`/`ros:` image and the job installs packages via `tools/setup_linux.sh <profile>`. `v*` tag builds always pass `--stock` and install directly on stock `ubuntu:`/`ros:` images so releases never depend on mutable GHCR tags. When all needed GHCR tags already exist, `images-build` and `images` are skipped.
  - `linux-install`, `apt-install`, `release`, `apt-publish`, and `guide-deploy` keep stock images/runners so clean-system install checks remain authentic; `firmware`, `aux-s3`, and `firmware-package` keep `espressif/idf:v5.5.2`; `guide-preview` stays on stock `ubuntu-24.04` (where `setup_linux.sh guide` takes <1 s with Node cached, faster than a container pull).
  - Locally, `python tools/validate.py --affected origin/main` prints the same selection for the current branch's commits (`--full` shows the `ci:full` selection), and `python tools/validate.py --ci-images` prints the image refs.
- **Compiler and FetchContent caches (`.github/actions/ccache`).** Every compiling CI job (`host-windows-tests`, `host-windows-package`, `host-linux-tests`, `agent`, `ros`, `linux-package`, `ros-deb`, `firmware`, `aux-s3`, `firmware-package`, `native-tests`) restores `ccache` via `.github/actions/ccache` (pinned Windows `ccache` through `tools/setup_windows.py ccache`, `ccache` from `tools/setup_linux.sh` on Linux/ROS, and `IDF_CCACHE_ENABLE=1` on IDF containers), exports `CCACHE_DIR`, `CCACHE_BASEDIR`, `CCACHE_NOHASHDIR=1`, `CCACHE_COMPILERCHECK=content`, and a per-job `CCACHE_MAXSIZE` (400–600 M under the 10 GB repository cache budget), and appends `ccache -s` to `$GITHUB_STEP_SUMMARY`. Cache keys stay separate per job, OS, architecture, and toolchain/config (including Debug vs Release). The seven FetchContent jobs (`host-windows-tests`, `host-windows-package`, `host-linux-tests`, `agent`, `ros`, `linux-package`, `ros-deb`) also restore `DRIVELINK_DEPS_CACHE`, keyed by `tools/validate.py --deps-key` from the `changes` job. Cache saving (`actions/cache/save@v4`) runs only on pushes to `main`; PRs only restore, and `v*` tag builds set `CCACHE_DISABLE=1`, skip compiler/`FetchContent` caches, and use stock Linux/ROS images so release builds compile from clean (while retaining the pinned `windows-qt` kit cache and `setup-node` npm cache).
- `firmware` runs `fw-s3-hil-app` in the `espressif/idf:v5.5.2` container; `aux-s3` (both S3 aux boards) runs in its own job in the same container; `firmware-package` runs `fw-s3-package` in the same container, the zero-warning builds and packages of all three images one after another (git marked safe, so the version has its `+g<sha7>`), with the packager's size check on each app, and uploads `drivelink-firmware` (each image's folder and zip). `guide-preview` and `apt-publish` give the guide's web flasher the generic (`esp32s3`) package. (`fw-s3`, `fw-s3-r8-xip` and `fw-s3-r2-xip`, one image each, remain in `tools/validate.py` for local iteration.)
- `fw-h723` runs `fw-h723`, `fw-h723-package` and `aux-f411` in the prebuilt `amd64`-only `arm` container (`ubuntu:26.04` + `tools/setup_linux.sh arm`, verified via `--check arm`).
- `fixture` runs `fixture` in the same prebuilt `amd64`-only `arm` container (with Pico SDK `2.2.0` installed by `tools/setup_linux.sh arm`).
- `dup` runs `dup` on `ubuntu-latest` with Python 3.12 and `pip install -r tools/requirements-dev.txt` (jscpd 5.4.4 from PyPI). It appends `summary.md` to the job summary, uploads jscpd's SARIF to code scanning (`github/codeql-action/upload-sarif`, category `jscpd`; the only job with `security-events: write`) and the reports as `dup-reports`, also when the gate fails.
- `docs` runs `docs` on `ubuntu-latest` with Python 3.12 and PyYAML; the `gen` run in `native-tests` also runs its tests, including the check on the whole tree, so a new component without a README, or a bare decision ID in code, fails there too.
- `.github/workflows/dup.yml` runs the duplication tool's nightly and deep levels and keeps their tracking issue ([Nightly and deep runs](#nightly-and-deep-runs-githubworkflowsdupyml)).
- `release` runs only on a pushed `v*` tag, after every other job (including `ros`, `aux-s3` and `fw-h723`) passed; it
  and `apt-publish` are the only jobs with `contents: write` (see "Version" for what it checks and
  publishes).
- `gen`, `native` and `aux-native` in the prebuilt `base` container (`ubuntu:26.04` + `tools/setup_linux.sh base`, verified via `--check base`).
- Host tests and host packages are separate jobs, so a test failure never hides
  the package's result and each job finishes sooner.
- `host-linux-tests` runs `host-linux` in the prebuilt `host` container (`ubuntu:26.04` + `tools/setup_linux.sh host` with Ubuntu's Qt 6.10, the GUI's API floor, verified via `--check host`). It also covers the installed CMake packages and the Linux PTY serial path. Both host checks run the CLI replay and device-model CTest cases; Linux additionally checks SIGINT during testgen START. The installed consumer uses typed model headers with JSON package discovery disabled.
- The guide jobs (`docs.yml`, `guide-preview`, `apt-publish`) all run on `amd64`
  and get Chromium the same way: `.github/actions/guide-browser` restores and
  saves `~/.cache/ms-playwright` with `actions/cache`, keyed on the
  `playwright-core` version in `guide/package-lock.json`, and
  `tools/dev.py guide setup` then installs the browser only on a cache miss.
- `host-linux-tests` renders the guide’s scenario list against vdev and
  uploads `guide-screenshots`. `guide-preview` runs on stock `ubuntu-24.04` (faster than pulling a container since `setup_linux.sh guide` takes <1 s), installs Node 22, then `npm ci` and Playwright's Chromium through `tools/dev.py guide setup`,
  runs `validate.py --only guide`, builds the Astro guide with CI-built
  firmware and screenshots, combines it with the test-signed apt tree, and
  uploads `guide-preview`. Tag builds sign and deploy the combined release via
  `apt-publish` and `guide-deploy`.
- `.github/workflows/docs.yml` runs on pushes to `main` touching
  guide/protocol/version files, pull requests touching any input of the `guide`
  check, and `workflow_dispatch`. Pull requests get their own concurrency group;
  deploys from `main` share `pages`. It installs Node 22
  (cached on `guide/package-lock.json`), Chromium's libraries
  (`setup_linux.sh guide`) and `npm ci` and Playwright's Chromium
  (`tools/dev.py guide setup`), runs the guide and GUI Theme generator
  tests (the guide tests with `DRIVELINK_REQUIRE_CHROMIUM=1`, so the Mermaid
  renderer test can't skip, and the Theme tests with `DRIVELINK_REQUIRE_NODE=1`, so the
  `export_tokens.js` hash parity test can't skip), checks out `gh-pages` (when present),
  and runs `tools/guide.py build --out guide/dist`. On a pull request it uploads
  that site as the `guide-site` artifact, kept 14 days: download it and run
  `python tools/guide.py serve --site <folder>` to review it (handbook/D-39). When `gh-pages`
  exists, `--from-published build/gh-pages` reuses published light/dark GUI
  screenshots and Web Flasher firmware. On non-PR events it combines the
  freshly built site with any existing `dists/`, `pool/`, and
  `drivelink-archive-keyring.asc` via `tools/guide.py combine` (verified with
  `tools/apt_repo.py verify`), and deploys to GitHub Pages without disturbing
  the signed apt repository.
- `agent` runs `agent` in the prebuilt `agent` container (`ubuntu:26.04` + `tools/setup_linux.sh agent`, no Qt, verified via `--check agent`), and uploads `agent-validation` on failure. `host-linux-tests` skips the `agent` ctest label, so each test runs once.
- `ros` runs `ros` in the prebuilt `ros` containers for `lyrical` and `jazzy` (a matrix, verified via `--check ros`), and uploads `ros-<distro>-validation`.
- `linux-package` runs `deb` in a matrix of prebuilt `host` (`ubuntu:26.04`) and `agent` (`ubuntu:24.04`)
  containers driven by `needs.changes.outputs.run` (`ubuntu-latest` for `amd64`
  on PRs, plus `ubuntu-24.04-arm` for `arm64` on pushes, tags, `workflow_dispatch`,
  and `ci:full` PRs), verified via `--check host` on 26.04 and `--check agent` on 24.04.
  Git is marked safe, so the version has its `+g<sha7>`. The 24.04 build also
  holds the GCC 13 floor on Linux. Each run uploads
  `drivelink-debs-<release>-<arch>`: the CLI and agent packages, plus the GUI
  on 26.04.
- `linux-install` takes each built `linux-package` artifact into a clean
  container of its release and architecture with only git and Python. There it
  runs `installed_packages_smoke.py`:
  - install, then an upgrade from a relabelled lower version, during which
    the service is never restarted;
  - remove, reinstall and purge;
  - `systemd-analyze verify` and `udevadm verify`;
  - on 26.04, the upgrade from H2g's single `drivelink` package.

  On 26.04 it also runs `installed_gui_smoke.py --deb --vdev`: the installed
  GUI renders every screen against the installed vdev, and the screenshots
  are uploaded as `drivelink-installed-screens-<arch>`.
- `ros-deb` builds and uploads five Bloom packages for each selected
  combination of ROS distro and architecture (`amd64` on PRs; `amd64` and
  `arm64` on pushes, tags, `workflow_dispatch`, and `ci:full` PRs).
- `apt-repo` waits for `linux-package` and `ros-deb`. It passes
  `DRIVELINK_APT_ARCHES` from `changes` to `apt_repo.py build --complete` so
  PRs verify the 13 `amd64` packages while pushes, tags, `workflow_dispatch`,
  and `ci:full` PRs verify the full 26-package inventory, and uploads the
  throwaway-signed repository as `apt-repo-test`.
- `apt-install` uses that repository in clean ROS containers for the selected
  architectures. `host/test/apt_repo_smoke.py --ros` verifies install and
  purge, confirms the GUI resolves on 26.04 and a copy signed by another key
  is refused, and runs the packaged launch against the installed agent and
  vdev. `release` waits for it.
- `apt-publish` runs only on a `v*` tag, after `release`, in the environment
  `apt-repo` that holds the signing key (`APT_SIGNING_KEY`; only `v*` tags
  may deploy to it, so no other job can read the key). It signs, checks the
  key against `packaging/apt/FINGERPRINT`, verifies with the committed public
  key and force-pushes one commit to `gh-pages`. Before that it packs the
  release guide it built into `drivelink-docs-<VERSION>.zip`
  (`tools/guide.py zip`, stamped with the tag commit's time), uploads it to the
  tag's release and adds its line to the release's `SHA256SUMS` (download,
  replace the zip's line, upload with `--clobber`).
- `host-windows-tests` and `host-windows-package` run on `windows-2025` with
  Python 3.12. Both use `.github/actions/windows-qt`, which caches Qt 6.12.0
  `win64_mingw`, Qt's MinGW 13.1.0, CMake and Ninja under `C:/Qt` and verifies
  the SDK version. The tests job also installs MSYS2's lld (`msys2/setup-msys2`) and points `DRIVELINK_LLD` at it, so `host-win` links as it does locally; the package job keeps GNU ld. The tests job runs `host-win` (45-minute limit); the package
  job installs Inno Setup 6.7.1 with Chocolatey when the runner lacks it, runs
  `installer` (30-minute limit) and uploads the setup exe as the
  `drivelink-windows-installer` artifact. The validator and preset enforce the
  selected compiler; the runner's default compiler cannot replace it. Validation
  logs and JSON/text summaries are uploaded even on failure or timeout.
- The Windows installer uses aqtinstall pinned to upstream commit
  `5a49f2b391ae8ee1d3c0dd87f8b33c1d49a4deb7`: released 3.3.0 does not handle
  the split Windows Qt 6.11+ repositories. The workflow names the exact Qt
  version and `tools_mingw1310` variant; aqt verifies the downloaded archives.
  CMake and Ninja are Qt tool variants. Bump the cache key when changing the kit
  or installation recipe; no fallback cache may supply a different kit.

## Host concurrency and time checks

### GUI shell checks (H2a-2)

Both host checks include `gui-backend` (C++/Qt model and real-vdev lifecycle,
arm/DISARM/ack, uncertain outcomes and key/popup/scrim flows) and
`gui-screenshots` (Connect/Device at both sizes/themes), alongside the
existing `gui-quick` and `gui-gallery`. Linux additionally checks an in-place
Boot over the vdev PTY. They use offscreen/software rendering and the same
CTest targets in CI; no new validator check/toolchain is needed.
The backend's QtTest function watchdog is 60 seconds, below CTest's 180-second
suite limit, so Qt can report a blocked function before the outer timeout.
The safe-mode/link-loss test records its teardown/reconnect stages in failure logs.

Later steps add `gui-monitor`, `gui-tune`, `gui-panels` (H2f: custom
panels on vdev), `gui-settings` and `gui-remote` (H3b-1: the remote rules on
both OSes; on Linux also through `drivelink-agent` and vdev, so `host-linux`
runs the remote integration) to the same CTest run.

From `host/superbuild`, run `ctest --preset windows-mingw -R '^gui-'`
(or `linux`). The complete post-review vdev campaign and fourteen-scenario render
command are in [host/gui/README.md](../host/gui/README.md#shell-screenshots).
It can repeat the backend tests and writes 56 dimension-checked PNGs.
The bare-board GUI check is `gui_backend_tests benchBoard` with
`DRIVELINK_GUI_BENCH_ENDPOINT=serial://COM3` (see the GUI README). All
scenario provisioning and fault injection use fresh temporary vdev state.
The GUI app's direct `--endpoint ... --out DIR` mode uses the supplied device
without scenario injection. Native arming fixtures save slower loop rates
and watchdog settings so they survive a simulated reboot.

### Library checks

H1c adds `host-identity` to both host checks: CLI Unicode/byte limits,
SAVE/reboot/REVERT, immutable device id and armed rename with a mock actuator
through `async_probe`. Run the same workflow on the bare board with
`python host/test/identity_smoke.py --cli <cli> --endpoint serial://COM3 --probe <async_probe>`.
The script requires clean saved settings and idle groups and restores them.

The host checks include `host-concurrency` and a separate real-vdev `host-async`
consumer alongside unit, model, CLI replay, integration and install tests.
Concurrency coverage includes single and batched typed admission racing close;
transport cancellation runs outside operation-owner locks to avoid an I/O-join
lock cycle. This is stress coverage, not a forced scheduling interleaving.
`host/test/async_probe` takes one endpoint; on a bare loops-only serial device
it also checks Boot invalidation/reload, restoring the original idle groups.
See host/README.md for its preconditions and native scheduling distinction.

`host-link` runs the link trial and the baud auto-detection of `libdrivelink`
(`link_probe`) against vdev: over TCP, and on Linux also over a PTY, where vdev drops
the traffic of every other rate and of moved wires. `link_probe` also drives the
[link-trial bench procedure](bench.md#link-trial).

For a focused Linux GNU ThreadSanitizer run, use a separate build directory:

```sh
cmake -S host/superbuild -B ~/.cache/drivelink/tsan -G Ninja -DDRIVELINK_TSAN=ON
cmake --build ~/.cache/drivelink/tsan --target host_concurrency_tests host_tests --parallel
TSAN_OPTIONS=halt_on_error=1 ~/.cache/drivelink/tsan/test/host_concurrency_tests
TSAN_OPTIONS=halt_on_error=1 ~/.cache/drivelink/tsan/test/host_tests --test-case='*model*,*snapshot*'
```

This instruments the host library and selected concurrency/model cases; it is
not a firmware sanitizer campaign. Normal host checks retain their regular
toolchains. Run builds/tests one at a time, including this optional run.
`time_smoke.py` checks the production mapped-time fields as well as the existing
held-out residual/drift gates; run idle and `--traffic` for the CH343.

## Guarded bench builds

Use `python tools/bench_fw.py <mode>` rather than editing the normal sdkconfig.
The helper exports IDF; flashing modes default to `auto` (`--port` overrides it).
Read the [bench ports and traps](bench.md) and check the [board state](../plans/hardware-checklist.md#board-state) before a run.
`--dry-run` after a subcommand prints its commands without exporting IDF,
building or flashing. Logs are in `build/bench_fw/<mode>-<image>.log`
(`<mode>.log` for `hil-app`, `h723`, `f411` and `fixture`).

`bench`, `normal`, `debug` and `ota-image` take `--image generic|r8-xip|r2-xip`
(default `r8-xip`, the bench board's N16R8). Each builds `sdkconfig.defaults`,
the image's fragment and the mode's overlay in its own directory inside
`firmware/targets/esp32s3/`: the generic image keeps the mode's directory below,
an XiP image adds its name (`build_r8-xip/` for normal, `build_bench_r8-xip/`,
`build_debug_r8-xip/`, `build_ota_r8-xip/`). Before flashing, each checks the
image's settings with `tools/s3_images.py`: the 4 MB flash setting, XiP with
instruction fetch and rodata relocation on exactly for the XiP images, and the
PSRAM mode.

| Mode | Purpose |
|---|---|
| `bench` | Builds and flashes the image plus `sdkconfig.bench` in isolated `build_bench/` (generic) or `build_bench_<image>/`; enables BenchCrash and BenchStall. |
| `normal` | Reconfigures, builds and flashes the image in `build/` (generic, with the repo's `sdkconfig`) or `build_<image>/`, and refuses to flash if bench is on or the image's settings are off. |
| `debug` | Builds and flashes the image plus `sdkconfig.debug` in isolated `build_debug/` or `build_debug_<image>/` for [JTAG debugging](#jtag-debugging-toolsjtagpy): both hardware watchpoints free, heap poisoning and a compiler stack guard on. |
| `ota-image` | Builds a distinct candidate of the image in `build_ota/` or `build_ota_<image>/`, verifies bench off and the image's settings, and never flashes. Upload its `drivelink_v2.bin` (the path is printed) through the CLI OTA workflow. |
| `h723` | Builds `firmware/targets/stm32h723/` (`--no-build` skips) and flashes `drivelink_h723_loader.bin` / `drivelink_h723_app.bin` over ROM USB DFU (`USB1` default) using addresses from `memory_map.json` under a separate `bench-h723.lock` (`--loader-only`, `--app-only`, `--erase` target sectors, `--erase-all`, `--start`/`--no-start`, `--read-option-bytes`). Before an app-only DFU write it reads the loader descriptor and refuses a loader older than the app's boot ABI ([pairing](../firmware/targets/stm32h723/README.md#loader-and-app-pairing)). |
| `f411` | Builds `aux_controller/targets/stm32f411/` (`--no-build` skips) and flashes `drivelink_f411_app.bin` at its `memory_map.json` origin over ROM USB DFU, then starts it, under a separate `bench-f411.lock`. It picks the DFU device by serial (`--serial`, or the inventory's F411 entry), refuses one an H723 entry's UID gives, and connects first to read the chip's device ID: anything but `0x431` (STM32F411) is refused before a write. `--startup-test hang` builds and flashes the IWDG test image from `build/startup-hang/` ([F411 bench](bench.md#stm32f411-aux-black-pill)). |

All modes verify rollback, the custom dual-slot partition layout and the 4 MB
flash setting. NVS stays at 0x9000/0x6000. Never erase flash as an update step.
Always restore `normal` after bench/debug checks and verify the board refuses
bench commands. XiP measurements are in
[the F7b record](https://github.com/drivelinkorg/drivelink_v2/blob/5027f7ab079f423ec29ab62528ca7dd3919473c8/plans/archive/f7b-implementation.md).
OTA commands and recovery are in [host/README.md](../host/README.md#ota-f9)
and [the OTA spec](protocol/ota.md).

## JTAG debugging (`tools/jtag.py`)

OpenOCD and GDB over the ESP32-S3's built-in USB-JTAG on the native USB port
(the firmware console is disabled). The protocol UART stays free. Read the rules and traps
in [bench.md](bench.md#jtag) first. Setup, once:

- OpenOCD, GDB and the ROM ELFs come with ESP-IDF's `install.ps1 esp32s3`; the
  tool exports ESP-IDF itself.
- On Windows the interface "USB JTAG/serial debug unit (Interface 2)" needs the
  WinUSB driver (Espressif's `idf-driver`, or Zadig). Interface 0, the COM port,
  keeps its serial driver.

```powershell
python tools/jtag.py info
python tools/jtag.py tasks
python tools/jtag.py break core::Loop::applyStaged --count 3 --dump xTickCount
```

| Command | Purpose |
|---|---|
| `info` | The running firmware and the ELF that matches it. |
| `bt`, `tasks` | Every task's backtrace; or priority, core, smallest free stack and position. |
| `print EXPR...` | GDB expressions. An assignment or a function call changes the board. |
| `break LOC`, `watch EXPR` | Stop, dump backtrace, arguments and locals, run on. `--count` stops, `--timeout` seconds, `--dump EXPR` extra values. |
| `server`, `stop` | Keep OpenOCD running for GDB or VS Code (GDB port 23333); end it. |
| `gdb` | Interactive GDB, on a running server or its own. |
| `decode [FILE]` | Source lines for a panic backtrace or `crash-record` addresses. Needs no board. |

- **The ELF must match.** The tool reads the ELF SHA-256 from the running app and
  searches `firmware/targets/esp32s3/build*` and the older `firmware/build*`
  in every worktree. No match is refused (exit 2);
  `--elf FILE --allow-mismatch` overrides. `decode` does the same with the
  full SHA-256 in a `drivelink-cli --json crash-record` response or the SHA
  prefix in a panic log. A released image has no local ELF: build and flash it.
- **Normal or debug build.** Debug the normal firmware by default. It is `-Og` with
  symbols. Its stack watchpoint uses one of the two hardware watchpoints. `bench_fw.py
  debug` frees it and adds heap and stack checks.
- **Hardware breakpoints only**, two per core: a session never writes flash.
- **Every session ends with the board running**, also after an error, a timeout,
  Ctrl+C or a killed OpenOCD. The log is `build/jtag/openocd.log`.
- **VS Code** (C/C++ extension): "JTAG: start server and attach" starts the
  server, attaches and stops the server afterwards. "JTAG: attach to a running
  server" uses one you started. Run `python tools/doctor.py --write-jtag` once
  to write `drivelink.jtagGdb` into `.vscode/settings.json` for
  `.vscode/launch.json`. The ESP-IDF extension's own debugger
  bypasses the ELF check and `tools/jtag/openocd.cfg`; don't use it.
- `validate.py` never runs the tool; `gen` runs its tests.

## Serial adapter in WSL (`tools/wsl_serial.py`)

`drivelink-agent` is Linux only, so hardware tests lend the board's CH343
(1a86:55d3) to WSL through usbipd-win. Once, in an admin shell, run
`usbipd bind --busid <id>` (`python tools/wsl_serial.py status` shows the id),
and once in WSL add your user to `dialout` (`sudo usermod -aG dialout $USER`;
without it the tty refuses to open: "Permission denied"). The tool never
binds and needs no admin. Never part of `validate.py`.

| Subcommand | Purpose |
|---|---|
| `status [--json]` | Matching adapters: busid, state (not connected, not shared, shared on Windows, attached to WSL) and the WSL tty. Exit 3 if none is plugged in. |
| `attach` | Refuses (exit 2) when the adapter is missing, ambiguous without `--busid`, or not bound; else attaches and prints the Linux tty. |
| `detach` | Detaches and waits until Windows has it back; a no-op when it is not attached. |
| `run [--] CMD...` | Attaches, runs `CMD` with `DRIVELINK_WSL_TTY` set (passed into `wsl.exe` through `WSLENV`), then always detaches, also on Ctrl+C or when `CMD` fails. Returns `CMD`'s exit code, or 4 if the detach failed. |

Options (before `CMD`): `--busid`, `--vid-pid`, `--distro`, `--timeout`,
`--usbipd`, and `--dry-run`, which prints the commands that would change
anything and runs none. Give the board back with `detach` before flashing or
using the host on Windows.

## Loop-affinity checks

Bench builds record initial and first pinned post-callback affinity/CPU in
fixed internal storage and return them in `GetTaskStats` (`cli task-stats`;
-1 means no affinity). Normal builds omit bench affinity fields.

`smoke_safety_firmware.py --any-core` checks automatic initial placement and
restores original placement. `host/test/loop_affinity_smoke.py --cli <cli>
--endpoint serial://COM3` checks discovered choices, Any-core
default, pending edits, persistence, ticking mocks, and stacks above 1 KiB via
`cli task-stats`, then restores a clean loops-only layout. Add `--bench` to
require initial no-affinity and post-tick FPU pinning; restore normal afterward.
Without serial options the workflow runs on vdev in host integration.
Native loop tests cover requested affinity, saved 0/1 values, missing params,
invalid choices, DISCARD/REVERT and safe-mode edits.
