# Development commands and validation

Run commands from the repository root unless a section says otherwise. To set up
a new PC, follow [setup.md](setup.md) first. Agent constraints stay in the
scoped `CLAUDE.md` files; host builds and usage are in
[host/README.md](../host/README.md).

| Topic | Section |
|---|---|
| Build, flash or test one part | [Commands](#commands), [guarded bench builds](#guarded-bench-builds), [JTAG](#jtag-debugging-toolsjtagpy) |
| Run the checks | [Validation](#validation-toolsvalidatepy), [checks before a PR](#checks-before-a-pr), [CI](#ci-githubworkflowsciyml-and-githubworkflowsdocsyml) |
| A copy the `dup` check reports | [Duplication gate](#duplication-gate-toolsduppy) |
| A finding of `lint`, `codeql`, `clang-tidy` or qmllint | [Lint](#lint-toolslintpy), [CodeQL](#codeql-toolscodeqlpy), [clang-tidy](#clang-tidy-toolstidypy), [qmllint](#qmllint-hostguiqmllintini), [suppressing a finding](#suppressing-a-finding) |
| A finding of the `layers` check | [Firmware layers](../firmware/README.md#layers) |
| A tool that isn't found | [Toolchain locations](#toolchain-locations), [Linux packages](#linux-packages-toolssetup_linuxsh), [Windows tools](#windows-tools-toolssetup_windowspy) |
| VS Code, the user guide, the version | [Tasks](#vs-code-tasks-toolsdevpy), [debugging vdev and native tests](#debugging-vdev-and-the-native-tests), [guide](#build-and-preview-the-user-guide), [version](#version-version) |
| GUI and library tests | [Host concurrency and time checks](#host-concurrency-and-time-checks) |

## Commands

**Before a push,** in any shell. It compiles nothing and takes about a minute; CI
tests the rest ([checks before a PR](#checks-before-a-pr)):

```bash
python tools/validate.py quick
```

**One test while coding:** each command builds only the programs its tests need
and fails when no test matches ([single tests](#single-tests)):

```bash
python tools/dev.py native test "allocation places"         # firmware tests, by part of a name
python tools/dev.py aux-native test "LinkSlave: CONFIGURE"  # aux controller tests
python tools/dev.py host test "^host-unit$"                 # a CTest regex
python tools/unit_tests.py test_release                     # the tools' own tests, by file name
```

**Optional,** never required:

```bash
python tools/validate.py --only fw-s3      # one check (--list names them)
python tools/validate.py affected          # the checks CI selects for your changes that this PC can run
python tools/validate.py full              # every check (30 to 45 min)
```

**A one-off command** runs through the launcher, which applies the repo tools'
environment to that invocation and passes the arguments on unchanged. It works
in PowerShell and Git Bash on Windows and in shells on Linux and WSL (use
`python3` where that is the installed command). Use repo-relative paths or the
shell's working-directory option in each tool call.

```text
python tools/devenv.py s3 -- idf.py -C firmware/targets/esp32s3 build
python tools/devenv.py h723 -- cmake -S firmware/targets/stm32h723 --preset h723
python tools/devenv.py h723 -- cmake --build firmware/targets/stm32h723/build
```

The IDF profile exports the SDK when needed. If the export fails, run
`python tools/doctor.py --for fw` to check the real export and its Python.

### ESP32-S3 firmware

```bash
idf.py -C firmware/targets/esp32s3 build                 # target esp32s3, from sdkconfig.defaults
idf.py -C firmware/targets/esp32s3 build flash
idf.py -C firmware/targets/esp32s3 menuconfig            # every component tunable is under its Kconfig menu
idf.py -C firmware/targets/esp32s3 fullclean             # when target or config changes leave the build inconsistent
idf.py -C firmware/test/uart_comm build                  # the HIL test app
```

### ESP32-S3 aux

[aux_controller/targets/esp32s3](../aux_controller/targets/esp32s3/README.md).
The `aux-s3` check builds SPI and both I2C clock variants in separate
directories. Run these from inside the target:

```bash
idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build/i2c -D SDKCONFIG=build/i2c/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board_i2c" build
idf.py -B build/i2c_100khz -D SDKCONFIG=build/i2c_100khz/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz" build
idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -p COM5 flash monitor
```

### STM32H723 firmware

[firmware/targets/stm32h723](../firmware/targets/stm32h723/README.md): a
bare-metal CMake and Ninja build of `drivelink_h723_loader` and
`drivelink_h723_app` with the pinned Arm GNU Toolchain (`14.3.rel1`). On Windows
install it once with `python tools/setup_windows.py arm`.

```powershell
python tools/validate.py --only fw-h723
python tools/bench_fw.py h723 --start
```

### STM32F411 aux

[aux_controller/targets/stm32f411](../aux_controller/targets/stm32f411/README.md):
the WeAct Black Pill aux, built with the same toolchain, CMake and Ninja. The
cache variable `DRIVELINK_F411_LINK` picks the image's link
(aux_controller/D-20):

| `DRIVELINK_F411_LINK`, `bench_fw.py f411 --image` | Link | Folder |
|---|---|---|
| `spi` (default) | SPI2 | `build/`, which refuses an I2C link |
| `i2c` | I2C2 at 400 kHz | `build/i2c/` |
| `i2c_100khz` | I2C2 at 100 kHz | `build/i2c-100khz/` |

The `aux-f411` check builds these three, the IWDG hang image in
`build/startup-hang/` (with the I2C bootloader: `build/startup-hang-i2c/`), and
each image's bootloader. To build by hand, or to
flash over ST-Link or ROM USB DFU ([bench](bench.md#stm32f411-aux-black-pill)):

```powershell
python tools/validate.py --only aux-f411
python tools/devenv.py h723 -- cmake -S aux_controller/targets/stm32f411 --preset f411
python tools/devenv.py h723 -- cmake --build aux_controller/targets/stm32f411/build
python tools/devenv.py h723 -- cmake -S aux_controller/targets/stm32f411 --preset f411-i2c
python tools/devenv.py h723 -- cmake --build aux_controller/targets/stm32f411/build/i2c
python tools/bench_fw.py f411
python tools/bench_fw.py f411 --image i2c
```

`bench_fw.py f411` refuses a folder whose CMake cache names another link or
bench mode, or a binary its stamp doesn't name. `--startup-test hang` is the SPI
image only.

### RP2350 HIL fixture

[fixture/](../fixture/README.md): a bare-metal CMake and Ninja build
(`rp2350-arm-s`) with the pinned Arm GNU Toolchain (`14.3.rel1`), Raspberry Pi
Pico SDK (`2.2.0`) and `vendor/tinyusb`. On Windows install the tools once
(`python tools/setup_windows.py pico` and `picotool`).

```powershell
python tools/validate.py --only fixture
python tools/bench_fw.py fixture --serial <picoboot-serial>
```

### Native unit tests

They need no IDF export: CMake 3.20+, a C++23 compiler, Ninja and Python 3 with
PyYAML.

#### Single tests

```bash
python tools/dev.py native test "allocation places"      # every test with this in its name
python tools/dev.py native test "Link: START*"           # with a *, the pattern covers the whole name
python tools/dev.py native test                          # all of them
```

`aux-native test` does the same for the aux tests, and `host test "<regex>"` for
the host's CTest tests. To step through a case, see
[debugging vdev and the native tests](#debugging-vdev-and-the-native-tests).

- **Only what the tests need is built,** with at most four compile jobs. The
  commands take no [build slot](#concurrency), so they don't wait for another
  session's build (ci_gate/D-15).
- **No match is an error.** doctest itself reports success for a `-tc` pattern
  that matches nothing, and reads a comma in it as the start of a second pattern.
  The command takes a name with commas as it is; case is ignored.

#### Toolchain

**Windows:** `python tools/validate.py --only native --force` runs the check.

- It uses MSYS2 UCRT64's `gcc.exe` and `g++.exe` (GCC 16, version
  checked; `C:\msys64\ucrt64\bin` unless `DRIVELINK_UCRT_BIN` or
  `msys2.ucrt_bin` says otherwise, see
  [Toolchain locations](#toolchain-locations)) with Qt's CMake, CTest and Ninja,
  and builds in `firmware/test/native/build/ucrt64/`.
- It puts the UCRT64 runtime DLLs first on the check's PATH. It never falls back
  to Strawberry or Qt's MinGW compiler; keep their build directories separate.

**Linux** (including the `ubuntu:26.04` CI container):

```bash
cmake -S firmware/test/native -B firmware/test/native/build -G Ninja
cmake --build firmware/test/native/build
ctest --test-dir firmware/test/native/build --output-on-failure
```

**Aux native tests** cover [aux_controller/common](../aux_controller/common/README.md),
the S3 target's board files and its pure helpers. They are their own CMake
project, C++20 without extensions as the aux targets build it, with the same
compilers and tools (`build/ucrt64/` on Windows).

```powershell
python tools/validate.py --only aux-native --force
```

```bash
cmake -S aux_controller/test/native -B aux_controller/test/native/build -G Ninja
cmake --build aux_controller/test/native/build
ctest --test-dir aux_controller/test/native/build --output-on-failure
```

### Generated files

Regenerate and commit the outputs with their sources. The generators need
PyYAML, which the IDF Python env has. `--check` is what CI runs.

| After editing | Run |
|---|---|
| `protocol/defs/` | `python tools/gen/gen.py` ([README](../tools/gen/README.md)) |
| `hwcaps/defs/` | `python tools/hwcaps/gen.py` ([README](../tools/hwcaps/README.md)) |
| `vendor/MANIFEST` or a vendored file | `python tools/vendor.py --check` verifies the files against the manifest |
| Parameter definitions, first-party Kconfig, S3 release image fragments, board capabilities, a target's module list or shared platform limits | `python tools/handbook/reference.py` ([README](../tools/handbook/README.md)) |

```bash
python tools/gen/gen.py --check
python tools/hwcaps/gen.py --check
python tools/handbook/reference.py --check
python tools/unit_tests.py                      # the tests of every script and generator (the tools check)
python tools/unit_tests.py tools/gen            # those whose path contains this
```

`tools/unit_tests.py` runs one process per test file, four at a time, without this
PC's bench inventory. It fails when a file or the filter runs no test.

`tools/handbook/reference.py` writes [settings.md](settings.md),
[platforms.md](platforms.md), the `settings` and `platforms` sections of
`guide/src/data/generated.json`, and the test expectations and shared constants
it owns. The `gen` check runs its freshness check and `tools` its tests, both
without staging guide assets. Guide preparation uses the same reference builders.

### Agent docs

```bash
python tools/agent_docs.py check
python tools/agent_docs.py compare origin/main firmware/components
python tools/decisions.py --check
```

`check` is part of the `docs` check. `compare` shows what a documentation
cleanup lost since a revision: words per file, and the numbers, code
identifiers, decision IDs and link targets no longer there. The PR explains each
one.

### Hardware-in-the-loop and smoke tests

From `firmware/test/uart_comm/`, after `pip install -r requirements.txt`; the
board and its ports are in [bench.md](bench.md).

```bash
pytest pytest_uart_comm.py --port COM3                            # needs the HIL test app flashed
pytest pytest_uart_comm.py --port COM3 -k test_echo_max_payload   # one test
python smoke_protocol_firmware.py --port COM3                     # needs the main firmware flashed
```

### Build traps

- **Only what `main` requires is built.** `firmware/targets/esp32s3/CMakeLists.txt`
  sets `COMPONENTS main esp_driver_usb_serial_jtag`, so an IDF component is
  compiled only when `main`'s `REQUIRES` / `PRIV_REQUIRES` chain reaches it.
  `esp_driver_usb_serial_jtag` stays in `COMPONENTS` so
  `CONFIG_USJ_ENABLE_USB_SERIAL_JTAG=y` keeps built-in USB-JTAG powered at boot
  while `esp_vfs_console` stays excluded. A missing requirement fails the build
  with a header that is not found; a component that is only linked in drops out
  without an error. After changing a requirement, compare
  `idf.py -C firmware/targets/esp32s3 size-components` with the output from
  before.
- **A changed Kconfig default doesn't reach an existing `sdkconfig`.** After a
  pull that changes one, or a committed `sdkconfig.defaults` or fragment, delete
  the generated files before building, or the old values stay:
  `firmware/targets/esp32s3/sdkconfig` and its `build_*/sdkconfig`,
  `firmware/test/uart_comm/sdkconfig` and its `build/sdkconfig`, and
  `aux_controller/targets/esp32s3/build/*/sdkconfig`. `bench_fw.py`, `hil.py`,
  the `fw-s3*` checks and the packaging refuse a main image whose settings are
  old; a plain `idf.py build`, the aux and the test app don't check.
- **Restoring an older sdkconfig.** A copied backup may retain its old
  timestamp, so Ninja can leave the bench settings in generated headers. Restore
  normal firmware with `python tools/bench_fw.py normal` (it reconfigures before
  building), check the generated `sdkconfig.h` in its build directory
  (`build_r8-xip/config/` by default, `build/config/` with `--image generic`)
  and verify bench commands are refused on the board.
- **Zero warnings.** CI fails on any.
- **Parallel builds.** Timing-sensitive native tests can fail while several IDF
  builds run. When running commands by hand, keep builds and those tests
  separate, as `validate.py` does ([concurrency](#concurrency)).
- **A compiler crash in an IDF file** (`internal compiler error: Segmentation
  fault`): run the build again and Ninja resumes. `tools/validate.py` retries
  once and says so in the result.
- **A new pure source file** must also be added to
  `firmware/test/native/CMakeLists.txt` (see
  [test rules](../firmware/test/CLAUDE.md)).

## VS Code tasks (`tools/dev.py`)

The committed `.vscode/tasks.json` covers the everyday commands (Terminal, Run
Task). Ctrl+Shift+B lists the build tasks and "Run Test Task" the test tasks.
Compiler errors go to the Problems panel. Open the repository root as the folder.

| Area | Tasks |
|---|---|
| Firmware | `Firmware build`, `Firmware flash`, `Firmware flash debug`, `Firmware menuconfig`, `Firmware size`, `Firmware fullclean` |
| [JTAG](#jtag-debugging-toolsjtagpy) | `JTAG server`, `JTAG stop`, `JTAG info`, `JTAG backtraces`, `JTAG tasks`, `JTAG decode panic` |
| Host | `Host configure`, `Host build`, `Host tests`, `Host tests (filter)`, `GUI on vdev`, `GUI on board`, `GUI`, `vdev build`, `vdev`, `vdev scenario`, `vdev reset state`, `CLI info on board`, `CLI status on board` |
| Checks | `Native tests`, `Native debug build`, `Aux native debug build`, `Validate affected`, `Validate quick`, `Validate full`, `Validate one check` |
| Generated files | `Generate definitions`, `Generate GUI theme`, `Generate notices`, `Generate check` |
| User guide | `Guide setup`, `Guide build`, `Guide serve` |
| Packages | `Package firmware`, `Package H723 firmware`, `Package Windows installer` (Windows only), `Package deb` |
| Release | `Release version` |

- **Ports are asked,** with `auto` as the default: the board's protocol port
  from `bench.local.toml`, found by USB serial
  ([bench ports](bench.md#ports-on-this-pc)). Type a port such as `COM3` to name
  one. For the flash tasks the prompt is also the confirmation: Escape cancels.
- **Flash tasks** run `tools/bench_fw.py` and build its default image (r8-xip,
  in `build_r8-xip/` and `build_debug_r8-xip/`). `Firmware flash debug` needs
  `Firmware flash` afterwards ([guarded bench builds](#guarded-bench-builds)).
- **`Firmware build`, `menuconfig` and `size`** work on the generic image in
  `build/` with the repo's `sdkconfig`. A menuconfig change therefore reaches
  the board only through `bench_fw.py normal --image generic`.
- **`tools/dev.py`** runs what has no tool of its own, from any shell:
  `python tools/dev.py --help`. It sets up ESP-IDF, Qt and the guide
  dependencies with `validate.py`'s code. On Linux, export ESP-IDF first and
  start VS Code from that shell.
- **`GUI on vdev`** builds both programs, starts a vdev on port 8765 and stops
  it when the GUI closes. The vdev's state (`build/dev/vdev/esp32s3_devkit/`) and that
  GUI's settings are kept in `build/dev/`.
- **`vdev`** starts one with the default board, on port 8765 too, so only one of the two
  runs at a time. In a terminal `python tools/dev.py vdev` takes every option of
  [vdev](../host/vdev/README.md#run); `--port 0` or another port lets a second board run
  beside it. `vdev reset state` removes the kept state of every board.
- **`vdev scenario`** asks for a board and a
  [scenario action](../host/vdev/README.md#scenario-controls) and sends it to the running
  vdev of that board, also to one that the debugger started.
- A new task also goes into the table above; `tools` checks it
  (`tools/tests/test_dev.py`).

### Debugging vdev and the native tests

Run and Debug lists three entries beside the [JTAG](#jtag-debugging-toolsjtagpy) ones. They
need the C/C++ extension and no board, and build their program first (simulation/D-57).

| Entry | Debugs | Asks for |
|---|---|---|
| `vdev: debug` | vdev, with the state folder, port and scenario file of `dev.py vdev` | Board |
| `Native test: debug` | One firmware test program from `build/dev/debug/native/` | Program, part of the case's name |
| `Aux native test: debug` | The aux tests from `build/dev/debug/aux-native/` | Part of the case's name |

- **Setup on Windows,** once: `python tools/doctor.py --write-debug` writes
  `drivelink.hostGdb` (Qt's MinGW, for vdev) and `drivelink.nativeGdb` (MSYS2 UCRT64, for
  the tests) into `.vscode/settings.json`. A program needs the gdb of its own compiler.
  That folder also holds its runtime DLLs, so `drivelink.hostBin` and `drivelink.nativeBin`
  name it and the entries put it first on the program's `PATH`. UCRT64's gdb comes from
  `pacman -S mingw-w64-ucrt-x86_64-gdb`, which the setup doesn't install. On Linux gdb comes
  from `PATH` and nothing has to be set. `python tools/doctor.py --for debug` checks both.
  `--write-debug` and `--write-jtag` don't write to a settings file with comments, which they
  would drop: they print the settings to add.
- **The debug builds** are separate: `python tools/dev.py native debug-build` and
  `aux-native debug-build`. The normal test build has no debug information.
- **The case's name** is part of it, and empty means every case. Write `?`, which stands for
  any character, in place of a comma: doctest reads a comma as the start of a second
  pattern. (`\,` works too where no shell takes the backslash.) `native_tests` holds every case but those of the STM32 driver programs,
  `diag_reporter_tests` and `host_allocation_tests`.
- **An armed vdev disarms at a breakpoint.** The stop makes the control loops late, so the
  safety monitor disarms. Arm again afterwards.
- **`dev.py scenario --board ID`** reaches the vdev under the debugger. While it is stopped
  at a breakpoint no answer comes, and the action may still run when it goes on. Stop
  another vdev first: both would use port 8765.
- **Stop in the debugger kills vdev,** which counts as a crash
  ([persistence and crashes](../host/vdev/README.md#persistence-and-crashes)). The kept
  state starts in safe mode after three in a row, each within 30 s of its start. Leave it with
  the CLI's `exit-safe-mode`, or remove the state with `python tools/dev.py vdev --reset --board ID`.
- **Worktrees:** the host's Debug builds and the native debug builds take no objects from
  another worktree through [ccache](#caches), because those name its source paths and no
  breakpoint would bind. A host build folder from before this rule can still hold some: run
  `cmake --build <build folder> --target clean` once, then build again.

### Hardware tests in the Testing panel

The hardware tests are no tasks. A workspace extension in `.vscode/extensions/drivelink-tests/` shows them in VS Code's
Testing panel and starts them through `tools/hil.py`, with buttons for changed, failed and all cases, the bench status and
the recovery. VS Code asks once whether to install it. [Its README](../.vscode/extensions/drivelink-tests/README.md)
has the setup, the use and how to change it. The extension also runs individual software cases from the tools,
offline HIL and vdev HIL suites. The vdev group uses the configured host build. The check is `vscode`.

## Build and preview the user guide

The user guide under `guide/` is built with Astro 7 and Starlight. It needs
Python 3 with PyYAML, Node.js 22.23.4 or a later 22.x (`node`, `npm`, `npx`) and Playwright's
Chromium, which renders Mermaid diagrams to inline SVG at build time
(`rehype-mermaid`, handbook/D-37).

```bash
sudo sh tools/setup_linux.sh guide   # Ubuntu only: the browser's libraries and fonts
python tools/dev.py guide setup      # npm ci, then Playwright's Chromium
python tools/guide.py build
python tools/guide.py serve          # http://localhost:8000/drivelink_v2/
```

Use `python3` on Linux. On Windows, Python 3 with PyYAML and that Node version must be
on `PATH`. The writing rules are in [guide/CLAUDE.md](../guide/CLAUDE.md).

- **Browser:** `guide setup` puts it in Playwright's cache for your user
  (`~/.cache/ms-playwright` on Linux, `%LOCALAPPDATA%\ms-playwright` on Windows;
  `PLAYWRIGHT_BROWSERS_PATH` moves it). Run it again after
  `guide/package-lock.json` changes Playwright's version.
  `python tools/doctor.py --for guide` checks all of it.
- **`serve`** binds only to localhost. The mount matches the GitHub Pages
  project path and gives Chromium a secure context for Web Serial.
- **Hot reload:** run `python tools/guide.py prepare` once, then
  `npm --prefix guide run dev`.
- **Checking:** `python tools/guide.py check` on existing output, or
  `python tools/validate.py --only guide` for the unit tests, build and check.

### `tools/guide.py` commands

| Command | What it does |
|---|---|
| `prepare` | Writes `guide/src/data/generated.json` from `VERSION`, `packaging/apt/FINGERPRINT`, `guide/screenshots.json`, `protocol/defs/` and the handbook reference builders. Syncs the vendored `esp-web-tools` scripts and third-party notices into `guide/public/` |
| `build` | Prepares a temporary JSON file for Astro (the tracked snapshot stays available to `gen --check`), syncs the public assets, runs `npm run build` (site and Pagefind index), stages `guide/dist/` atomically into `build/guide/` (`--out DIR` overrides) and runs `check` |
| `build --screenshots DIR --firmware DIR` | Takes the scenario output ([Shell screenshots](../host/gui/README.md#shell-screenshots), the scenarios in `guide/screenshots.json`) and an extracted firmware package with `flash_args.json` and the merged image. The package must be the generic `esp32s3` image, which the web flasher installs on any board. Without them a local build shows screenshot placeholders and the esptool fallback |
| `build --release` | Requires both `--firmware` and `--screenshots`, the exact release firmware version, the public Pages apt URL and the committed apt fingerprint. CI supplies the images and firmware packaged for the same tag |
| `combine --apt DIR --out NEW_DIR [--site DIR]` | Copies the signed apt tree and overlays the built guide (default `build/guide/`). It checks every path and SHA-256 digest under `dists/` and `pool/` and `drivelink-archive-keyring.asc` against the original tree, then runs `check`. CI runs apt verification on the result. `serve --site NEW_DIR` previews a downloaded combined site |
| `zip --site DIR --out FILE` | Packs a built guide (default `build/guide/`) for reading offline (handbook/D-39): `drivelink-docs-<VERSION>/` with the site under `drivelink_v2/`, a root `index.html` that redirects there and a `README.txt`. It runs `check` first, refuses the apt repository's paths, and writes sorted entries stamped with `SOURCE_DATE_EPOCH` (or 1980-01-01), so the same site gives the same bytes. To read it, unzip it, run `python -m http.server 8000` in that folder and open `http://localhost:8000/drivelink_v2/` |

- **`overrides` in `guide/package.json`** raise packages above the versions that
  Mermaid 11 (`katex`) and svgo 4 (`css-select`, `css-what`, `domutils`) ask for.
  The `katex` one covers only the stylesheet the renderer loads: Mermaid's bundle
  has its own copy of KaTeX, which changes with Mermaid. Drop each override once
  its parent asks for that version or a later one.
- **Where things live:** sidebar entries in `guide/astro.config.mjs`, pages in
  `guide/src/content/docs/`, synced GUI colour tokens in
  `guide/src/styles/gui-tokens.css` (run `python host/gui/theme/gen_theme.py`
  after updating the Figma tokens).
- **`<ProtocolModules>` and `<ProtocolCodes>`** read module, result, detail and
  diagnostic data that `prepare` takes from `protocol/defs/` through the
  generator's validated model (`tools/gen/model.py`). Edit definitions in their
  source files; [Definitions](protocol/definitions.md) covers the wire
  reference.
- **Firmware download links** name the zips of the release in `VERSION`: one per
  ESP32-S3 image (`tools/s3_images.py`) for releases after v0.3.2, and the
  single 16 MB zip up to v0.3.2, when the guide also says the images are not
  released yet (`firmware_entries` in `tools/guide.py`). The esptool command
  uses that release's flags.
- **PC bench guide figures:** render the scenario list with the packaged desktop
  app and vdev (`scenarios.py` with the packaged `--gui`, `--vdev` and `--cli`
  paths; the figures use mock hardware). Check the wiring diagram links with a
  keyboard and confirm the pin tables are visible in print.
- **Pi journey figures:** run the `remote-` entries in `guide/screenshots.json`
  with `host/gui/tests/remote_scenarios.py` on Linux, with the packaged `--gui`,
  `--agent`, `--vdev` and `--cli` paths and the same `--out` directory as the PC
  scenarios. The discovery screenshot uses simulated discovery; the other
  screens connect to the agent and a virtual device.
- **ROS install preview:** `python tools/validate.py --only deb ros-deb
  ros-deb-install` installs from a test-signed repository and tests the launch
  and recovery with vdev behind the installed agent on both Jazzy and Lyrical.
  The Pi UART and floor runs are deferred in the
  [open hardware checks](../plans/hardware-checks/README.md).
- **CI previews** use a temporary signing key. Try their apt instructions in a
  disposable Ubuntu environment.

## Toolchain locations

`tools/validation/workspace.py` supplies machine settings to the launcher,
validator, packager, doctor and bench tools. Each lookup takes, in order: an
explicit argument, an environment override, the optional gitignored
`workspace.local.toml`, the machine TOML, then detection.

- Invalid explicit settings report the path and how to fix it.
- Relative paths in the machine TOML resolve from that file; relative worktree
  settings resolve from the repo root.
- **The machine file** is `%LOCALAPPDATA%/DriveLink/workspace.toml` on Windows
  and `$XDG_CONFIG_HOME/drivelink/workspace.toml` (default
  `~/.config/drivelink/workspace.toml`) on Linux and WSL.
  `DRIVELINK_WORKSPACE_CONFIG` selects a different file. Give WSL its own Linux
  paths. Hosted CI uses its provisioned tools and job environment.
- **To create it,** copy [workspace.example.toml](workspace.example.toml), or
  preview a minimal file with the settings you need and append `--write-config`
  to write it. Edit an existing file in place.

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
| The lint tools | `lint.ruff`, `lint.shellcheck`, `lint.actionlint`, `lint.zizmor` | `DRIVELINK_RUFF`, `DRIVELINK_SHELLCHECK`, `DRIVELINK_ACTIONLINT`, `DRIVELINK_ZIZMOR` |

| Launcher profile | Environment |
|---|---|
| `host` | Qt MinGW and its runtime on Windows, distro host tools on Linux |
| `native` | MSYS2 UCRT64 tests on Windows, distro compilers on Linux |
| `h723` | Pinned Arm GNU, CMake and Ninja |
| `s3` | ESP-IDF build and Xtensa debug tools |
| `fixture` | Arm GNU and the Pico SDK |
| `bench` | Host CLI environment and resolved flash utilities |
| `debug` | Arm GDB and the configured OpenOCD installation |

**Doctor:** `python tools/doctor.py --for setup|quick|fw|host|bench|debug|guide|cloud|all`
with one goal.

- `guide` checks Node 22 (22.23.4 or later), PyYAML, the guide's npm dependencies and Chromium;
  `all` only informs about those.
- `cloud` checks a [Claude cloud session](cloud.md).
- `--json` reports each result and its fix.
- `--for bench` expects a connected bench. It also shows whether VS Code is new enough for the
  [test panel](#hardware-tests-in-the-testing-panel), which never fails it. `--probe` explicitly checks whether
  the configured probe USB serial enumerates. The Arm probe configuration is
  optional until that debug setup is in use. VS Code's S3 JTAG task uses the
  separate IDF environment.

**Worktrees** pick up the machine file automatically. CMake build trees stay
with the checkout; compiler and dependency caches are reused. For an IDE
launched outside the development environment, generate ignored files with
`--write-presets`, `--write-jtag` and `--write-debug` as needed. Keep source edits independent of
whether a checkout uses LF or CRLF.

## Validation (`tools/validate.py`)

One script holds the list of checks and their commands. CI calls it with
`--only`, so a check runs the same way locally and in CI. It needs only Python 3
(with PyYAML for `gen`, `tools`, `guide`, `docs`, `dup`, `layers`, `native` and `faults`). It never flashes a
board or opens a serial port. How the code is laid out:
[tools/validation/README.md](../tools/validation/README.md).

| Mode | Runs |
|---|---|
| `quick` (the default) | `gen`, `dup`, `lint`, `layers` and `docs`, on every OS: what runs [before a push](#checks-before-a-pr). It compiles nothing and takes about a minute |
| `affected` | Optional. The checks `--affected <base>` would select for CI (`--base`, default `origin/main`), counting uncommitted and untracked files too. It leaves to CI, without failing, the ones this PC can't run (another OS's check, a missing toolchain). A change to the validator itself selects `gen` and `tools`, which runs its tests, not every check as in CI |
| `full` | Optional. Every check but the nightly ones ([sanitizers](#sanitizers-githubworkflowssanitizersyml), [planted faults](#planted-faults-toolsfaultspy)) and the [weekly](#codeql-toolscodeqlpy) one; with nothing left out it is the full gate |

`--only` and `--skip` pick by name. The summary names the checks a run left out.

### Checks

| Check | What it runs | Toolchain |
|---|---|---|
| `gen` | `--check` of every generator (protocol, vendor manifest, `hwcaps`, handbook references, `version.py`, GUI theme, third-party notices of the GUI, the four firmwares and the CLI and agent packages), `protocol.py`, and the rules that read the whole tree (`tools/tests/repo/code`): decision IDs, the guide marker, QML packages, partition tables | The Python that runs the script |
| `tools` | The tests of the scripts, generators and this validator, through [`tools/unit_tests.py`](#generated-files). Selected by `tools/`, `.github/` and the other files those tests read | As `gen` |
| `hil-unit` | Offline bench library, HIL pytest harness and runner tests | Python with pytest and PyYAML |
| `vscode` | The [test panel's extension](#hardware-tests-in-the-testing-panel): its types, its tests in Node, and one in a real VS Code against a fake runner. Selected by a change to it or to the runner's recorded list and events | Node 22 and `npm --prefix .vscode/extensions/drivelink-tests ci`; it downloads VS Code itself, into `build/vscode-test/`. Without a screen also `xvfb-run` |
| `docs` | [Agent docs](#the-docs-check): links, symlinks, READMEs, index, decision IDs, Windows device names | Python with PyYAML |
| `dup` | The duplication tool's tests (`tools/tests/dup`, with a real-jscpd integration test), then the [duplication gate](#duplication-gate-toolsduppy). Selected by a change to any file jscpd scans | jscpd 5.4.4 (`dup.jscpd`): `pip install -r tools/requirements-dev.txt` on Windows, `tools/setup_linux.sh dup` on Linux; Python with PyYAML |
| `lint` | [Lint](#lint-toolslintpy) of the Python, the shell scripts and the workflows, and suppressions without a rule or a reason. Selected by a change to any source file, script or workflow | ruff, shellcheck, actionlint and zizmor (`lint.*`) at the versions of `tools/requirements-lint.txt`: `pip install -r` that file on Windows, `tools/setup_linux.sh lint` on Linux |
| `codeql` | [CodeQL](#codeql-toolscodeqlpy)'s security rules on the Python, the JavaScript and TypeScript, and the workflows. Selected by a change to any of them | CodeQL at the version of `tools/codeql.json` (`python3 tools/codeql.py install`, with Python 3.14) and Node, on Linux; on Windows inside WSL |
| `layers` | The tests of `tools/layers.py`, then the [firmware layers](../firmware/README.md#layers): component dependencies, include paths, cycles and banned calls, against `tools/layers.yaml` | Python with PyYAML |
| `clang-tidy` | [clang-tidy](#clang-tidy-toolstidypy) on the product C++ of the firmware, the aux firmware, `protocol/` and `hwcaps/`, in the native, H723 and F411 builds. Selected by a change to a file these builds read | The compilers of `native` and of `fw-h723`; it downloads clang-tidy itself |
| `clang-tidy-host` | [clang-tidy](#clang-tidy-toolstidypy) on the product C++ under `host/` but the ROS packages, in the Linux superbuild with the GUI and the agent. Selected by a change to a file that build reads, except the host's tests and QML | As `host-linux`, on Windows inside WSL |
| `clang-tidy-ros` | [clang-tidy](#clang-tidy-toolstidypy) on the C++ of `host/ros/`. Selected by a change to it, `host/libdrivelink/`, `protocol/` or `hwcaps/` | As `ros` |
| `guide` | [Guide](#the-guide-check) unit tests, build and check | Python with PyYAML, Node 22, `guide/node_modules` and Playwright's Chromium (`python tools/dev.py guide setup`; on Linux also `sudo sh tools/setup_linux.sh guide`) |
| `native` | Configure, build and ctest of `firmware/test/native` (C++23) | Windows: MSYS2 UCRT64 GCC 16.2 and Qt's CMake, CTest and Ninja, with an isolated `build/ucrt64/` and runtime PATH. Linux: GCC, CMake, CTest and Ninja from `PATH` |
| `aux-native` | The same for `aux_controller/test/native` (C++20, no extensions): the aux common code, `hwcaps` built strictly, the S3 and F411 targets' board files (against the generated aux boards) and pure helpers, the F411's clock plan, DFU serial and session-id mix, the bootloader's and the runtime's pure parts | As `native` |
| `faults` | The [planted faults](#planted-faults-toolsfaultspy) that a change touches: each must make its tests fail. Selected by a change to the tool, the catalog or a file that an entry names. A pass is never reused, because the commit it compares with counts too | As `native`, and as `agent` with pytest. On Windows the compilers of `native` and `host-win`, not WSL |
| `host-win` (Windows) | The `windows-mingw` preset: build, ctest (with the offscreen GUI tests), `install_smoke.py` | Qt's MinGW GCC 13.1.0 (version checked), CMake and Ninja, first on `PATH`; Qt 6.12.0 from `C:/Qt/6.12.0/mingw_64` or [the configured kit](#toolchain-locations). Links with MSYS2's lld when found (`pacman -S mingw-w64-ucrt-x86_64-lld`; `qt.lld`), else GNU ld, which takes one to two minutes per GUI test program instead of about a second. The test `host-app-setup` needs Inno Setup 6, as `installer` does |
| `installer` (Windows) | `tools/package_win.py`: the `windows-mingw-release` preset (always GNU ld), the `windeployqt` staging directory, its notices coverage and a self-contained smoke (Qt and MinGW off `PATH`), then the Inno Setup installer in `build/installer/` | As `host-win`, plus Inno Setup 6 (`ISCC`): `winget install --id JRSoftware.InnoSetup -e` |
| `host-linux` | The `linux` preset (with the GUI against Ubuntu's Qt 6.10): build, [qmllint](#qmllint-hostguiqmllintini), ctest (without label `agent`), `install_smoke.py` | On Windows inside WSL (the default distro, or `DRIVELINK_WSL_DISTRO`). It first runs `tools/setup_linux.sh --check host` and names the fix when a package is missing |
| `agent` | The `linux-no-gui` preset: build `drivelink-agent`, then ctest label `agent` (`agent-unit`, `agent-integration`: the agent against the vdev and the CLI) | As `host-linux`, with `--check agent`: no Qt needed |
| `deb` | [The Linux packages](#deb-and-apt-repo) | As `host-linux`. Off Windows it checks the profile the release needs (`host`, or `agent` without the GUI) |
| `apt-repo` | [The apt repository](#deb-and-apt-repo) from the `deb` check's packages | As `deb`; needs the `base` profile (gpg) and those packages |
| `ros` | [`tools/ros_check.sh`](#the-ros-checks) on the installed ROS 2 (Lyrical through WSL) | The `ros` profile |
| `ros-jazzy` | The same on Jazzy (Ubuntu 24.04, GCC 13) in Docker | Docker (Docker Desktop on Windows; the check names the fix when it is stopped) |
| `ros-deb` | [The ROS Debian packages](#the-ros-checks) for Jazzy and Lyrical | Docker with both images and the `ros-deb` profile |
| `ros-deb-install` | Installs them from a signed repository and runs the bringup launch in both distros | Docker with clean ROS images; the `deb` and `ros-deb` output |
| `fw-s3` | `idf.py build` of the generic image, then `tools/s3_images.py check` of its settings and `paths`, which refuses an image that holds the path of its build folder | ESP-IDF: the caller's export or an automatic one |
| `fw-s3-r8-xip`, `fw-s3-r2-xip` | The same for each XiP image in `build_r8-xip/` or `build_r2-xip/` (`sdkconfig.defaults` plus its fragment), checking the 4 MB flash setting, the `-Os` level, XiP with instruction fetch and rodata in PSRAM, the PSRAM mode, and PSRAM required | As `fw-s3` |
| `fw-s3-hil-app` | `idf.py build` of the HIL test app, then the `paths` check of `fw-s3` | As `fw-s3` |
| `fw-s3-package` | [The three S3 release packages](#firmware-packages) | As `fw-s3` (esptool comes with ESP-IDF) |
| `fw-s3-bench` | `idf.py build` of the generic bench image in `build_bench/`, with the options and the check of the settings of [`tools/bench_fw.py`](#guarded-bench-builds), then the `paths` check of `fw-s3` | As `fw-s3` |
| `qemu-s3` | Builds the CLI without the GUI, then [nine smoke tests in QEMU](qemu.md) on the output of `fw-s3-package` and `fw-s3-bench`. Selected by the S3 firmware, the code that flashes over a cable, the runner and the smoke tests with what they load, not by the rest of the host library or the CLI alone (simulation/D-47) | Linux on x86-64, on Windows inside WSL: the `agent` profile, `python3-serial` and [QEMU's libraries](qemu.md#run-it), without which it is `UNAVAILABLE`; it downloads QEMU itself |
| `aux-s3` | The S3 aux for SPI, 400 kHz I2C and 100 kHz I2C (`build/spi`, `build/i2c`, `build/i2c_100khz` inside the target), each with the `paths` check of `fw-s3`, then [their packages](#firmware-packages) | As `fw-s3` |
| `fw-h723` | `firmware/targets/stm32h723` (`drivelink_h723_loader` and `drivelink_h723_app`): the normal build in `build/`, then each [startup-test image](bench.md#startup-test-images) in `build/startup-<mode>/` | Arm GNU Toolchain `14.3.rel1` (`tools/setup_windows.py arm`, `tools/setup_linux.sh arm`), CMake and Ninja |
| `fw-h723-package` | [The H723 package](#firmware-packages) | As `fw-h723` |
| `aux-f411` | `aux_controller/targets/stm32f411`: the SPI, IWDG hang and two I2C images, each with its bus's bootloader and each checked against its flash region, then [the packages](#firmware-packages) of the SPI and the two I2C images | As `fw-h723` |
| `fixture` | `fixture/` (`drivelink_fixture.elf/.bin/.uf2/.map`) | Arm GNU Toolchain `14.3.rel1`, Pico SDK `2.2.0` (`tools/setup_windows.py pico`, `tools/setup_linux.sh arm`), CMake, Ninja and native GCC (`pioasm`) |
| `codeql-cpp` | [CodeQL](#codeql-toolscodeqlpy)'s security rules on the C++, without a build. Only `--only` runs it | As `codeql`, with `install cpp` and without Node |
| `san-native`, `san-host`, `san-thread` | The [sanitizer builds](#sanitizers-githubworkflowssanitizersyml) of the native, aux, host and agent tests. Only `--only` runs them | GCC on Linux, on Windows inside WSL; the `base`, `host` and `agent` profile |
| `faults-all` | Every [planted fault](#planted-faults-toolsfaultspy) of the catalog. Only `--only` runs it | As `faults` |
| `renode-h723` | Builds the CLI without the GUI and the NOR's seed, then the rules of our models and [eight scenarios in Renode](renode.md) on the output of `fw-h723`. Only `--only` runs it | Linux on x86-64, on Windows inside WSL: the `agent` profile |

Every firmware build fails on any `warning:`. `fw-s3` and the two XiP checks are
local only: CI builds the images in `fw-s3-package`.

#### The `docs` check

`tools/agent_docs.py check`, `tools/hwchecks.py check` (the files of the
[open hardware checks](../plans/hardware-checks/README.md) are complete and name a
real phase), and the tests of the plans' and skills' own content
(`tools/tests/repo/records`): the initiatives and decision logs parse, and each
skill has its stub.

- **Links:** in every agent doc (Markdown outside `guide/`, vendored
  libraries and test data, and every `CLAUDE.md`) relative links and `#anchors`
  resolve, and `blob/main` / `tree/main` links to this repository exist. Frozen
  records (`handoffs.md`, `phase-*.md`, the logs in `docs/decisions/` but not
  the directory README) are not link-checked.
- **Structure:** every `CLAUDE.md` has its `AGENTS.md` symlink; every component
  directory has a README or is exempt or pending in `tools/agent_docs.yaml`; the
  index [docs/README.md](README.md) lists every agent doc.
- **Windows device names:** every file and directory, new ones included, is checked for
  reserved names such as `AUX` and `COM1`, regardless of case or extension.
  Run `python tools/agent_docs.py windows-paths` to check filenames alone.
- **Decision IDs:** in every text file outside `decision_scan_exclude`
  (`plans/`, vendored libraries, the guide's human content and data, the
  decision logs), code and YAML comments included, every decision ID is cited as
  `<initiative>/D-<n>` or `<initiative>/D-<phase>-<n>` and names a row of a log.
  The check also validates decision ID uniqueness and phase log placement.
- **New files** count before their `git add`, unless git ignores them, here and in
  `tools/decisions.py`. What the docs need (a link's target, a README, an
  `AGENTS.md`, an index) must be in git: `not in git yet` names the file to add. A file
  deleted on disk is gone before the deletion is staged.
- **Selected by** any agent doc (`plans/` included), any file of the skills
  (`.claude/`, `.agents/`), `.github/`, the MCP files, and the tools it runs. A code-only
  change doesn't select it: `gen` checks the decision IDs then, so a
  cached `docs` pass can stand beside a failing `gen`.

#### The `guide` check

- The unit tests (`guide/tests/test_build.py`, which runs the Mermaid renderer
  test `guide/tests/mermaid.test.mjs` in Chromium), then
  `tools/guide.py build` and `check`: links, anchors, alt text, duplicate IDs
  including SVG `<defs>`, local assets, apt path collisions.
- **Handbook pages** (`guide/src/content/docs/handbook/`): every page's front
  matter has a `kind:` from `HANDBOOK_KINDS` and a non-empty `sources:` list of
  paths git tracks (only `handbook/index.mdx` may omit it, handbook/D-40).
  Every `<svg>` a screen reader meets in a page's `<main>` has `role="img"`, a
  title and a description (a Mermaid fence's `accTitle:` and `accDescr:`,
  handbook/D-38).

#### `deb` and `apt-repo`

- **`deb`** runs `tools/package_linux.py` for the Ubuntu release it runs on. It
  builds the `linux-release` preset (`linux-release-no-gui` where Ubuntu's Qt is
  below 6.10, so 24.04) and stages each package under `/usr`: stripped programs,
  licence and notices in `/usr/share/<package>`, which minimised systems keep,
  unlike `/usr/share/doc`. The stages bundle no shared library. The staged
  programs are smoked, the agent with the shipped `agent.json` and then with a
  vdev device.
- **Packages:** `build/deb/<package>_<version>~ubuntu<release>_<arch>.deb` for
  `drivelink-cli` (with `host/cli/deploy/`), `drivelink-agent` (with `host/agent/deploy/`) and, on 26.04,
  the GUI's `drivelink`. Depends is `dpkg-shlibdeps`' list plus what it cannot
  see: the QML modules and `drivelink-cli (= version)` for the GUI, `passwd` for
  the agent.
- **Installing them** is CI's `linux-install` job (`installed_packages_smoke.py`,
  `ubuntu_update_smoke.py`, `installed_gui_smoke.py --deb`) or `deploy_check.py` on a host with systemd.
- **`apt-repo`** runs `tools/apt_repo.py` on `build/deb` (or the directory in
  `DRIVELINK_APT_DEBS`) with a throwaway key (`--complete` in CI for the
  architectures in `DRIVELINK_APT_ARCHES`, or both when unset). Then `verify`
  checks the repository with apt itself, rootless: `apt-get update` clean, every
  package listed at its version and hash, the agent and CLI resolve for the
  host's suite, and a copy signed by another key, an unsigned copy and a changed
  index are refused. Layout and signing:
  [packaging/apt/README.md](../packaging/apt/README.md).

#### The ROS checks

- **`ros`:** `tools/ros_check.sh` builds the superbuild's agent, vdev and CLI,
  then runs `colcon build` over `protocol/`, `hwcaps/`, `host/libdrivelink` and
  `host/ros/*` with warnings as errors. `colcon test` runs hardware mapping and
  integration tests, recovery tests, and the installed bringup launch against
  vdev behind the agent. Outputs stay under the build directory.
- **`ros-jazzy`:** `tools/ros.Dockerfile` builds `drivelink-ros:jazzy`
  (`ros:jazzy` plus `setup_linux.sh ros`, cached by Docker). Each phase runs with
  the checkout mounted read-only and the build in the `drivelink-ros-jazzy`
  volume. CI runs `ros` in `ros:jazzy` instead.
- **`ros-deb`:** `tools/package_ros.py` stages the five ROS packages, runs Bloom
  and builds the Debian binaries into `build/ros-debs/<distro>/`. It checks the
  names, versions and exact dependencies between the DriveLink ROS packages. CI
  runs on the native amd64 and arm64 runners. A failed `rosdep update` or
  `bloom-generate` is tried up to five more times over almost seven minutes,
  because their downloads from GitHub sometimes get an HTTP 429 or 503.
- **`ros-deb-install`** builds the Ubuntu 24.04 CLI and agent packages, combines
  them with the Ubuntu 26.04 `deb` output and the two `ros-deb` outputs, and
  signs the repository with a test key. Locally run
  `--only deb ros-deb ros-deb-install` from Ubuntu 26.04, or Windows with WSL set
  up for the `deb` check. CI tests from the signed `apt-repo` artifact on each
  architecture.

#### Firmware packages

Every package is `drivelink-firmware-<version>-<image>/` and the same files in a zip beside
it ([`firmware_package.py`](../tools/firmware_package.py)): the binaries, `package.json`
([the record](../packaging/channels/README.md#package-record)), `README.txt` with the
flashing commands, `LICENSE.txt`, `NOTICE.txt`, `THIRD_PARTY_NOTICES.txt` and `SHA256SUMS`.
The ELF files are in `drivelink-symbols-<version>-<image>.zip`. Each packager refuses a
build of another version, image or board. `python tools/package_record.py check FOLDER`
checks a package.

| Images | Check | Packager | In `build/` | Public |
|---|---|---|---|---|
| `esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip` | `fw-s3-package` | `package_fw.py` | `firmware/` | Yes |
| `s3aux_spi`, `s3aux_i2c`, `s3aux_i2c_100khz` | `aux-s3` | `package_fw.py` | `firmware-s3aux/` | After a [check on a board](../plans/hardware-checks/s3-aux-descriptor.md) (distribution/D-37) |
| `stm32h723` | `fw-h723-package` | `package_h723.py` | `firmware-h723/` | With an assigned USB ID |
| `f411_spi`, `f411_i2c`, `f411_i2c_100khz` | `aux-f411` | `package_f411.py` | `firmware-f411/` | With an assigned USB ID |

- **`fw-s3-package`** builds and packages the three images in turn (generic in
  `build/`, the others in `build_<image>/`, each XiP sdkconfig started fresh):
  `idf.py reconfigure build` (the version is read at configure time),
  `tools/s3_images.py check` and `paths`, then `tools/package_fw.py --image <image>`.
  - The packager checks the build's settings against the image, the 4 MB flash
    size, the app image's embedded version and project name, and the app's size:
    it fails when the app passes 75 % of the smallest app slot in the build's
    partition table (0x1F0000 in the 4 MB table), so local and CI runs agree.
  - The package has a merged image for 0x0, the parts at their offsets (the app is also
    the OTA image) and `flash_args.json`, which the guide's flasher and QEMU read. Its zip
    is the release asset.
- **`aux-s3`** does the same for the aux images, without OTA.
- **`fw-h723-package`** configures and builds the normal app, then
  `tools/package_h723.py` checks the normal-image record, the stamped
  descriptor's board, version and ELF SHA-256, the loader descriptor's boot ABI
  against `memory_map.json` and the slot sizes. The package has the loader, the app,
  `memory_map.json` and `flash_args.json`.
- **`aux-f411`** packages the three normal images: the bootloader of the bus, the app, and the
  installed-image record without which the bootloader doesn't start an app written over DFU
  (aux_controller/D-25).
- **USB IDs.** The H723 and the F411 have IDs that pid.codes reserves for testing
  (multi_controller/D-105). Their records keep the packages out of the public channels, and
  `-DDRIVELINK_H723_RELEASE_ARTIFACT=ON` or `-DDRIVELINK_F411_RELEASE_ARTIFACT=ON` refuses to
  configure ([`DriveLinkUsbIdentity.cmake`](../cmake/DriveLinkUsbIdentity.cmake)).
- **The app's packages** get their record beside them: `installer` writes
  `drivelink-app-<version>-windows-amd64.json`, `deb` one for its Ubuntu release and architecture.

### Concurrency

`--concurrency` picks how checks overlap. Every `Step` is a `build` (configure,
build, `idf.py build`, Bloom, package and Docker image steps) or a `test` (unit,
integration, smoke and verify steps; the default kind).

| Level | Overlap |
|---|---|
| `builds` (local default) | Up to `--max-builds` (default 2) `build` steps from different checks. `test` steps take a global lock and never overlap |
| `serial` (default when `CI` is set) | One check at a time |
| `full` (opt-in) | `test` steps overlap too |

- Each CMake build is capped by `--jobs`; each `idf.py build` takes one build
  slot.
- **Machine-wide slots:** every `build` step also holds one of
  `DRIVELINK_BUILD_SLOTS` slots (default 2; `0` turns them off; off in CI)
  shared by every `validate.py` run on the PC, so several agent sessions'
  worktrees don't all compile at once. A waiting step prints
  `waiting for a build slot`, and the JSON report records the wait as the step's
  `slot_wait_seconds` (a `test` step's wait for the global lock is its
  `lock_wait_seconds`). The slots are lock files in
  `%LOCALAPPDATA%/drivelink/build-slots` (`~/.cache/drivelink/build-slots` on
  Linux), freed by the OS when a run dies.
- **Order:** `Check.after`: `apt-repo` waits for `deb`; `ros-deb-install` waits
  for `deb` and `ros-deb`; `qemu-s3` for `fw-s3-package` and `fw-s3-bench`;
  `renode-h723` for `fw-h723`.
- **Shared folders and caches:** `Check.locks` serializes checks that share one:
  each S3 image's build folder (its `fw-s3*` check and `fw-s3-package`), the bench
  image's (`fw-s3-bench`, `qemu-s3`),
  `firmware/targets/stm32h723/build` (`fw-h723`, `fw-h723-package`, `renode-h723`),
  `linux-deps` (WSL checks), `docker-ros-jazzy` (`ros-jazzy`,
  `ros-deb-install`).
- `--fail-fast` cancels unstarted checks while running steps finish.
- **Host CTest** uses up to four workers in `host-win` and `host-linux`.
  `host-concurrency` (`RUN_SERIAL`) runs alone. On Windows, `gui-backend` and
  `host-hil-vdev-signals` each reserve three worker slots so they run separately
  and have room for their vdev threads. A long test has a `COST` near
  its seconds, so that CTest starts it first. Every host test sets `DRIVELINK_VDEV_NO_SYNC=1`
  (`host/cmake/TestEnv.cmake`, so it holds with or without a preset), and test
  vdevs skip disk flushes
  ([vdev persistence](../host/vdev/README.md#persistence-and-crashes)): a flush
  per blob made SAVE outlast the 1.5 s request deadline on Windows runners.

### Skipped, reused and forced checks

A check that passed shows as `pass (unchanged)` until a file in its inputs
changes. `--force` runs it anyway.

- **What a change reruns:** a change under `plans/`, `.claude/` or `.agents/`
  reruns nothing but `docs` (for the Markdown of `plans/` and any file of
  `.claude/` and `.agents/`), and one under `.github/` nothing but `tools`, `lint`,
  `docs` and, for a workflow, `codeql`. Code in any of these folders or `docs/`, and `dup.yml`, also rerun `dup` and `lint`,
  and Python or JavaScript there `codeql`. A change under `docs/` or to a `.md` file
  reruns `gen` and `docs` (and `guide` for its inputs). A code change reruns
  `gen`, which covers the whole checkout, and the checks whose input paths cover
  the edited subsystem.
- **New files:** an untracked file that git doesn't ignore counts as an input, and
  `git add` or a commit reruns nothing. After you unstage or leave out a file that a
  pass needed, use `--force`.
- **Shared across worktrees:** passes are in
  `$(git rev-parse --git-common-dir)/drivelink-validate/passes.json`, keyed by
  check name and input fingerprint, with atomic writes and a lock on
  `passes.lock`. A match from any worktree is `reused`, with the originating
  worktree and revision in `execution.source` (and `[from <worktree> @ <sha7>]`
  in the console summary). Log paths are verified by SHA-256 before being
  claimed. Corrupt cache files are ignored and healed on the next pass.
- **Packages stay fresh:** when `apt-repo`, `ros-deb-install` or `qemu-s3` is going to run,
  a pass of a check whose output it reads, reused from another worktree or with stale or
  missing local artifacts, runs again first if the same run selects that check. `affected` always selects
  the two builds with `qemu-s3`.
- **Per-worktree state** (the `warned` flag and build directory) is in
  `build/validate/state.json`.
- **Toolchains:** the configured paths are part of the fingerprint. A toolchain
  changed in place is not seen: use `--force` after one.

### Caches

- **Build directories** stay warm between runs. The WSL builds live in
  `~/.cache/drivelink/<worktree>/` inside the distro (on the Linux filesystem,
  outside `/tmp`, which WSL loses when idle), beside a `src` symlink to the
  Windows checkout so `CCACHE_BASEDIR` matches across worktrees. They share
  `~/.cache/drivelink/ccache` and `~/.cache/drivelink/deps-<hash>`. Delete
  `~/.cache/drivelink/<worktree>` when a worktree is gone.
- **ccache:** for every CMake check (`native`, `host-win`, `installer`,
  `host-linux`, `agent`, `deb` and native Linux `ros`) the script sets
  `CMAKE_C_COMPILER_LAUNCHER`, `CMAKE_CXX_COMPILER_LAUNCHER`, `CCACHE_DIR`,
  `CCACHE_BASEDIR`, `CCACHE_NOHASHDIR=1`, `CCACHE_COMPILERCHECK=content` and
  `CCACHE_MAXSIZE` (`20G` locally, also for the WSL cache), so worktrees share
  objects (`%LOCALAPPDATA%/drivelink/ccache` on Windows,
  `~/.cache/drivelink/ccache` in WSL and Linux).
  - The Debug builds of the host (`host-win`, `host-linux`, `agent`, `qemu-s3`, `dev.py host`
    and `devenv.py host`) leave out `CCACHE_NOHASHDIR` outside CI, so that
    [breakpoints bind](#debugging-vdev-and-the-native-tests). The first such build in a new worktree compiles
    everything; building the same worktree again still hits the cache.
  - Windows discovers the pinned DriveLink ccache and accepts the cache
    override. For Windows IDF checks, `validate.py` puts it ahead of IDF's own on
    `PATH` and points it at the same folder. IDF's own
    `%LOCALAPPDATA%/ccache` can be deleted once the shared cache is warm.
  - Missing `ccache` never fails a check: the run reports `ccache: off`.
    `CCACHE_DISABLE=1` opts out everywhere. Cached objects replay their warnings,
    so the warning scan still sees them.
- **FetchContent sources:** outside CI `DRIVELINK_DEPS_CACHE` defaults to
  `%LOCALAPPDATA%/drivelink/deps-<hash>` (`~/.cache/drivelink/deps-<hash>` on
  Linux), so a new worktree's configure reuses them.
  `host/cmake/SharedDeps.cmake` locks that folder while a configure populates it.
- **Docker checks** (`ros-jazzy`, `ros-deb`, `ros-deb-install`) mount persistent
  volumes for `ccache`, `FetchContent` sources and apt package archives, while
  install checks still run in clean `ros:<distro>` containers.
- **Keep sources cacheable:** the GUI tests take the paths of the vdev, the
  agent and the checkout from a small generated source
  (`host/gui/tests/test_paths.hpp`), and the H723 version define reaches only the
  four files that read it, so large sources compile alike in every worktree and
  commit.

### Results and failures

- **Output:** one line per check with its time; a failure prints the end of its
  output. The full output is `build/validate/<check>.log` (`-v` also prints it,
  prefixed `[check] `). `build/validate/summary.txt` is the text for the PR's
  validation section: it has the revision and says what was not run.
- **For agents:** every completed run also writes `build/validate/summary.json`.
  Read it first to establish verification state, then open only the relevant
  log. `--list`, argument errors and interrupted or unhandled failures publish
  no report, so check its timestamps and source before using it as evidence for
  current work.
- **Warnings:** the scan sees only the files compiled in that run. After a run
  that found warnings, the next run deletes that app's build directory and
  compiles everything. So fix the warning; a rerun never makes it go away. CI
  always builds from clean.
- **Compiler crashes:** a step that fails with `internal compiler error` runs
  once more; if it then passes, the result says
  `pass (after one retry of a compiler crash)`. Nothing else is retried: a
  failing test fails the check.
- **Missing tools:** every check's toolchain is looked up before anything runs.
  A check that can't run shows as `UNAVAILABLE` and fails the run (`affected`
  leaves it to CI instead).
- **Process output** goes to a temporary file that the validator tails.
  Completion follows the command's exit, so a crashed test's descendant holding
  stdout cannot leave validation waiting for pipe EOF. Partial final lines and
  nonzero exit codes are retained.
- **Adding a check:** see
  [tools/validation/README.md](../tools/validation/README.md#adding-a-check).

### Checks before a PR

**CI is the only gate** (ci_gate/D-1). On every pull request, CI runs the
path-filtered jobs whose inputs the PR touches, in their `amd64` cells. Pushes to
`main`, `v*` tags and `workflow_dispatch` run every job on both architectures.
Every selected CI job must pass before a merge, which the job
[`CI passed`](#result-of-a-run-ci-passed-main-issue) reports. No local suite is
required.

| When | What runs |
|---|---|
| While coding | The one test closest to the change ([single tests](#single-tests)), or the one target it builds |
| Before a push | `python tools/validate.py quick` |
| After a push | CI's selected jobs. A session turns on Auto-fix for its PR, where its app has it, watches CI and fixes the failures |
| On a CI failure | Read that job's log, reproduce the one failing test, fix and push. **After two failed attempts at the same job, stop and tell the user** what was tried (ci_gate/D-31) |
| Firmware behaviour on the device changes | The bare-board checks, unless [every changed firmware file is free](#when-a-pr-needs-a-bench-run) |

Where Auto-fix is missing or blocked, the session watches with one background loop
over `python tools/pr.py checks <n>`, at least seven minutes between polls.

**Draft and ready** (ci_gate/D-6). A draft runs the quick jobs of what it touches: the
native, tool, docs, duplication, lint, CodeQL, layer, clang-tidy and HIL unit tests, the Linux host tests, the agent
and the firmware builds with the S3 smoke tests in QEMU. Marking it ready runs everything it touches, on that commit
and on every later push. The label `ci:affected` does the same on a draft; add it when
the code is done and the PR stays a draft for another reason, such as its bench part.

**Run a full CI on demand.** The `ci:full` label makes a PR's CI run every job on
both architectures (`validate.py --affected --full`) and restarts CI. Add it only
when a full run is needed:

- a toolchain, dependency or CI image change whose jobs the path filter doesn't
  widen;
- a promote PR from a long-lived branch;
- a change that may behave differently on `arm64` (packages, ROS, native code
  with architecture-specific paths);
- when a reviewer asks.

A change under `.github/`, `tools/validate.py`, `tools/validation/` or
`tools/ci.Dockerfile` already selects every job, though only in its `amd64`
cells.

**What CI selects.** `python tools/validate.py --affected origin/main` prints it for
the commits of the branch. A change only in `plans/` or the skills selects just
`docs` (and `dup`, `lint` and `codeql`, for code there). Decision-log changes
under `plans/` also select `guide`. Otherwise `gen` always runs, and `native` too, unless the change is only
docs or guide. `tools` runs on Linux and Windows for a change to `tools/`,
`.github/` or another file its tests read, this page and [setup.md](setup.md)
among them. `dup` runs for any change to code
jscpd scans; a new copy fails it
([duplication gate](#duplication-gate-toolsduppy)). `lint` runs for any change to code,
a script or a workflow ([lint](#lint-toolslintpy)), and `codeql` for Python, JavaScript,
TypeScript, HTML or a workflow ([CodeQL](#codeql-toolscodeqlpy)).
`layers` runs for any change to the firmware, the aux controller, `protocol/`,
`hwcaps/` or `cmake/`, and `clang-tidy` for the same without the ESP-IDF code, but
with `vendor/` ([clang-tidy](#clang-tidy-toolstidypy)). `clang-tidy-host` runs for
the host and the libraries and components it builds, and `clang-tidy-ros` for the ROS
packages, the host library, `protocol/` and `hwcaps/`. `faults` runs only for the files
that an entry of the [fault catalog](#planted-faults-toolsfaultspy) names, and for the catalog and its tool.

The table names the checks closest to a change, for reading a CI failure or for
an optional `--only` run.

| What changes | Its checks, besides `gen` and `native` |
|---|---|
| ESP32-S3 firmware | `fw-s3`, `fw-s3-bench` and `qemu-s3`; also `fw-s3-r8-xip` and `fw-s3-r2-xip` for anything that may differ between the images (sdkconfig fragments, PSRAM, capture memory, flash layout) |
| `uart_comm`, Kconfig or sdkconfig fragments, the HIL app | also `fw-s3-hil-app` |
| `firmware/targets/stm32h723/`, `firmware/components/fw_update/` | `fw-h723` and `fw-h723-package` (only the package and `gen` when `notices/` changes; `fw_update` also `native`) |
| `firmware/platforms/stm32/` | `fw-h723`, `fw-h723-package`, `aux-f411` and `native` |
| `aux_controller/targets/stm32f411/`, `aux_controller/bootloader/` | `aux-f411` and `aux-native` |
| `aux_controller/targets/esp32s3/`, or the firmware HALs it uses (`motor_hal`, `rotary_encoder_hal`, `servo_hal`), `rtos_util` or `os_base` | `aux-s3` and `aux-native` (the board files and pure helpers) |
| `aux_controller/common/`, `aux_controller/runtime/`, the aux link in `protocol/` | `aux-native` and `native` (DriveLink's aux link node runs against the aux common code there), `host-win` (vdev's `bus.sim` builds it; the aux tests in `host-hil-vdev-aux`), `aux-s3` and `aux-f411`; plus the next row for `protocol/` |
| Definitions, generator output, `protocol/`, the wire | `fw-s3`, `host-win` |
| `hwcaps/`, its generators, or `vendor/` | `native` (`hwcaps` tests), `aux-native` and `gen` (`vendor.py --check`, `hwcaps` generator); a change to `hwcaps/` itself also `fw-s3`, `fw-h723` and `host-win` (core, H723 and `libdrivelink` link it) |
| Host library, CLI, vdev or GUI | `host-win`, `clang-tidy-host`; `host-linux` for Linux, serial or PTY code |
| `tools/qemu_s3.py`, or a smoke test it runs | `qemu-s3`, with `fw-s3-package` and `fw-s3-bench` for its images |
| `tools/renode_h723.py`, its models or the seed; the H723 loader's update or recovery | `renode-h723`, with `fw-h723` for its images |
| Agent, or what it uses of the host library or wire | `agent`, `clang-tidy-host` |
| ROS packages, or what they use of the host library | `ros` |
| Installer, `.deb`, apt, ROS or firmware packages | the check of that package |
| Guide, or text the guide includes | `guide` |
| Agent docs: Markdown outside `guide/`, `plans/` included, and any file of the skills | `docs` |

- On Linux, `host-linux` takes the place of `host-win`.
- **A new or changed check, or its toolchain,** needs no local Windows run
  (ci_gate/D-10): CI's `tools-windows`, `host-windows-tests` and
  `host-windows-package` jobs cover Windows. `native` runs in CI only on Linux, so
  a change to its Windows toolchain is tried with one filtered test on the PC.
- **Run the bare-board checks** if the PR [needs a bench run](#when-a-pr-needs-a-bench-run).
  Follow the [approvals](bench.md#approvals), restore the configuration, and log
  the run. Without the board, motor or sensor the check becomes a file
  in [plans/hardware-checks](../plans/hardware-checks/README.md) and does not block
  the PR.
- **The PR says** which tests ran locally, at which commit, and whether it carries
  `ci:full`.
- **Every selected CI job must pass before a merge** (jobs skipped by the path
  filter count as passing; jobs that run only on a tag aside). Rerun a failure
  that looks unrelated and name it in the PR, whether or not the rerun passes.

### When a PR needs a bench run

When firmware behavior on the device changes, a PR runs the cases that `python tools/hil.py list --changed`
selects for its paths, and the checks by hand that it names. For a file that it shows as not covered, the PR says
which check would show a fault, or that none can. Comments, docs or a new descriptor hash alone need no run.

It also needs **no bench run** when each changed firmware file is one of these (simulation/D-3, simulation/D-43).
A firmware file is any file that a build of a main or aux image reads, `vendor/`, `cmake/`, definitions and
generated files included.

1. A source or definition file with portable code of an area marked `free`, outside the boot, update and safety
   code.
2. An existing build file of a component or target in which only names were added or removed, and each name stands
   for code under 1. A name that moved is neither. A loader, or a component with safety code, takes no name.
3. A line in a target's `main.cpp` or build file that only registers modules or hands over board data, where the
   code that it names falls under 1.
4. Any file, if [`tools/compare_code.py`](#comparing-firmware-code-toolscompare_codepy) shows equal code for every
   affected image and no linker script, link option or section flag changed (simulation/D-25).

- **Who checks.** `hil.py` decides 1 and 2, and prints the free paths with the reason. For 3 and 4 it still selects
  the cases: the PR names the lines under 3 and shows the result for 4, and the review checks both.
- **Any doubt keeps the run.** So do a path that the table doesn't know, an option, definition, flag or Kconfig file,
  a new build file, and vendored code other than the Fusion filter.
- **Boot, update and safety code** is never free: the areas with `safety = true` in
  [areas.toml](../tools/hilrun/README.md#code-areas), and the `disarms` and `blocks_arm` flags of
  `protocol/defs/diag_codes.yaml`. The settings that decide when outputs stop count too, such as the watchdog limits
  and the duty caps (simulation/D-97).
- **Only the user frees an area,** in a PR with its proofs, and not while a full bench run is due
  ([free areas](../tools/hilrun/README.md#free-areas)). A PR can't free its own code (simulation/D-93).
- **Without a run,** the PR quotes what `list --changed` printed and merges on CI alone. The user can ask for a run on
  any PR. A [full bench run on `main`](bench.md#full-bench-run-on-main) covers these PRs together.

### Automated bench runs

`tools/hil.py` runs the [hardware tests](bench.md#hil-runner-and-recovery) of a main board.
Before the first run install pytest and
pyserial for the Windows host Python, build the host tools, and fill in the
untracked `bench.local.toml` from [the inventory template](bench.example.toml).
Verify the selected board's identity, ports and unloaded wiring before starting.

    python tools/hil.py list                        # groups, usual time, last pass; needs no board
    python tools/hil.py list --changed              # what this branch's changes need
    python tools/hil.py run s3 core safety
    python tools/hil.py run h723 everything
    python tools/hil.py run all --changed           # each connected main in turn
    python tools/hil.py run s3 --failed             # what failed last
    python tools/hil.py status s3
    python tools/hil.py status --all
    python tools/hil.py recover                     # after a run that couldn't restore its board
    python tools/hil.py review RUN
    python tools/hil.py log RUN
    python tools/hil.py reruns
    python tools/hil.py ledger            # shared cases a main lacks (host/test/hil/README.md)
    python tools/full_bench.py status     # whether a full bench run on main is due

- **Groups** are named by what a case is for: `core`, `safety`, `outputs`
  ([all of them](../host/test/hil/README.md#groups)). `run s3` without one prints them.
  `everything` holds every group with its [full-only cases](../host/test/hil/README.md#markers-and-deferral),
  which a run of groups leaves out, and on the S3 the cases marked `generic` again on the
  generic image (`normal` and `bench` are r8-xip builds).
- **One part alone:** `run s3 everything --only test_uart_comm` is the UART
  campaign, `run s3 core --only test_conformance` the descriptor-driven module
  conformance. `--ids FILE` takes single cases: `list` prints their IDs.
- **`--changed [BASE]`** selects the cases that the changes in `BASE...HEAD` need
  (default `origin/main`, plus uncommitted changes with `--worktree`). [One table](../tools/hilrun/README.md#code-areas)
  names the cases for each area of the code, and a changed test file selects the cases that use it. Shared host and
  harness code selects a short set on both mains. The report names the areas with their files, checks that are run
  by hand, changed files that no case covers, and the paths that [need no run](#when-a-pr-needs-a-bench-run), with the reason. When no hardware test needs the changes, it prints the reason and
  exits 0 without a run folder or log row. A git error exits 3, so name the groups instead.
- **`--long`** runs each clock case for 180 s instead of 75 s (hw_tests/D-32). It keeps the same case selection.
- **Wired cases** need the user's confirmation of the harness, which holds for 12 hours: `confirm` lists the
  harnesses, `confirm NAME` asks ([wiring confirmation](bench.md#wiring-confirmation)). Cases that need
  a person need `--attended`.
- **In VS Code** the [Testing panel](#hardware-tests-in-the-testing-panel) shows and starts the same cases.
- **`--json` and `--events`** are for other programs: the
  [list](../host/test/hil/README.md#what-exists-and-when-it-last-ran) and the
  [event stream](../host/test/hil/README.md#event-stream) with answers and a stop.
- **Stack headroom** comes from `GetTaskStats` (`cli task-stats`) over the
  protocol link.
- `--cli PATH` names a host binary outside the default build. Writing the
  hardware log needs an explicit `log RUN --write`.
- **Run folders** are created beside the shared lock, in the primary checkout's
  `build/hil/`, from any worktree, or beside the selected board's lock override.
- **Flashing:** the S3's guarded app-slot flash runs in the exported ESP-IDF
  Python. The H723 takes its app over OTA, or falls back to UID-matched ROM DFU
  with STM32CubeProgrammer ([H723 runs](bench.md#h723-runs)); its builds use the
  Arm toolchain.

The `hil-unit` check and CI job need no hardware.

### JSON report (schema version 1)

`build/validate/summary.json`, replaced atomically.

- **Top level:** `schema_version`, UTC `started_at` and `finished_at`,
  `concurrency` (`serial`, `builds`, `full`), `source`, `request` (`mode`,
  `only`, `skip`, `base` in the `affected` mode, `force`, `fail_fast`,
  `concurrency`, `max_builds`), `status` (`passed`, `failed`),
  `full_gate_passed`, `hardware_status` (always `not_run`), `omitted_checks`,
  `left_to_ci`, and `checks` in validator order, for the checks supported on the
  current OS.
- **`source`** always identifies the current invocation, not a cached
  execution: `revision` (full Git SHA), `dirty` and `worktree` (resolved checkout
  path). Revision and dirty are null if unknown.
- **Each check:** `name`; `status` (`passed`, `reused`, `failed`, `unavailable`,
  `not_selected`, `skipped_after_failure`); `input_fingerprint` (null in CI);
  `duration_seconds`; `steps`; absolute `log_path`; `failure_reason`;
  `diagnostic_excerpt`; `execution`; `compiler_crash_retried`; `ccache` (`"on"`,
  `"off"`, or null when ccache does not apply or no step ran); and `concurrency`
  (null when not run). Inapplicable or unknown values are null. An unavailable or
  unexecuted check never points to a stale log; a missing log file gives a null
  path.
- **`steps`** holds the steps executed in this run, up to and including a failing
  one: `title`, `kind`, `started_at`, `finished_at` and `duration_seconds`. A
  `build` step adds `slot_wait_seconds`, its wait for a machine-wide slot, and a
  `test` step `lock_wait_seconds`, its wait for the test lock, the time before its
  check could start included. `steps` is null when none ran.
- **`execution`** is the actual attempt: its `source` (`worktree`, `revision`,
  `dirty`) and UTC start and end. A reused check keeps its original execution,
  also across worktrees, and has a null duration, as no test ran now. Old cache
  entries reuse as before but have null execution and retry provenance.
- **`full_gate_passed`** requires `full` mode, no omitted supported check and no
  failure, unavailable or skipped check. A partial run can have `status: passed`
  while this is false. Hardware and toolchain freshness are not certified; the
  `--force` rules above still apply.
- Under GitHub Actions (`GITHUB_ACTIONS` with `GITHUB_STEP_SUMMARY` set) the
  script also appends a table of selected checks and step timings to
  `$GITHUB_STEP_SUMMARY`.

## Duplication gate (`tools/dup.py`)

[jscpd](https://github.com/kucherenko/jscpd) 5.4.4 finds copied code at 50
tokens and 5 lines or more (code_duplication/D-22). `tools/dup.py` joins its
pairs into copy groups, tags every place with its component
(`tools/dup/components.yaml`) and compares the groups with
`tools/dup/baseline.yaml`, one entry per group. The commands, matching rules,
report files and baseline format are in
[tools/dup/README.md](../tools/dup/README.md); the design is
[plans/code_duplication/design.md](../plans/code_duplication/design.md).

```text
python tools/validate.py --only dup     # the tests, then the gate (what CI runs)
python tools/dup.py gate                # exit 1 on a new, grown, changed or stale copy
python tools/dup.py update              # refresh the baseline after a known copy is edited, renamed or removed
python tools/dup.py accept FILE:LINE --category CATEGORY --reason "why"
```

Read `build/dup/gate/dup-report.txt` first.

**The PR gate** covers exact and renamed copies (same tokens, or same structure
with renamed identifiers). It fails on:

- **a new copy**, or a new place of a known copy: remove the copy, usually by
  moving it to a shared function or library, or `accept` it with a category
  below;
- **a grown copy** (more tokens than its entry): the same choices;
- **a changed copy** (a known copy edited, its file renamed, or its entry taken out
  of the baseline, by a bad merge for example): run `update`, which keeps or
  restores the category and reason;
- **a stale entry** (a copy this change removed): run `update`.

The failure names each place and the command that fixes it. The baseline has no
line numbers (code_duplication/D-65), so code that only moves changes nothing in it.
The gate takes the lines from a scan of the commit the change starts from, which
also keeps an entry that was already out of date on that commit from failing an
unrelated PR.

**How the baseline changes.** Only `tools/dup.py` writes it: `update` after a
known copy is edited, renamed or removed, `accept` for a copy that stays.
In a review, a baseline diff that adds an entry is a copy the PR keeps on
purpose, so its category and reason are part of the review. Edit by hand only a
group's category and its fields.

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

Every entry has one of these categories; the gate fails on any other. The nightly
and deep runs list `temporary` entries
whose date has passed; the gate never fails on a date, so a deadline never blocks
an unrelated PR.

**Components.** Copies that cross components usually belong in a shared library;
the reports list them first. A pair of folders whose likeness is expected (two
implementations of one interface, say) can be listed under `isolated` in
`components.yaml` with a reason, and jscpd then skips copies between them.

### Nightly and deep runs (`.github/workflows/dup.yml`)

The two report levels run on a schedule and never fail on a copy:

| Level | Adds to the gate's kinds | Runs (UTC) | Timeout |
|---|---|---|---|
| `nightly` | near-miss copies: functions with a similar syntax tree (similarity 0.8, 50 tokens or more) | every day at 01:23 | 15 min |
| `deep` | semantic copies (functions an embedding model finds alike: 0.6 across languages, 0.825 within one), a priority score per group, and the trend over the last 30 commits | Sundays at 02:47 | 120 min |

How each level matches, scores and finds its embedding model:
[tools/dup/README.md](../tools/dup/README.md#near-miss-and-semantic-copies).

- **Each run** writes its job summary and uploads its reports as `dup-nightly` or
  `dup-deep`.
- **Pull requests:** one that changes `tools/dup.py`, `tools/dup/jscpd.json`,
  `tools/dup/components.yaml`, the tool's tests or the workflow runs both levels
  and posts nothing. One that only updates `tools/dup/baseline.yaml` runs the
  `dup` gate in `ci.yml`, not `dup.yml`.
- **The tracking issue.** On `main`, each run rewrites its own section of the one
  open issue labelled `duplication-report` (it creates the label and the issue
  the first time) and keeps the other level's section and any text around them.
  It comments only when its counts changed or an expired `temporary` entry
  appeared, so the issue's subscribers hear of changes only.
  `python tools/dup.py issue LEVEL --current FILE` renders the same body and
  comment locally from the level's `dup-report.json`.
- **A run by hand:** Actions › Duplication reports › Run workflow, level `deep`
  (the default) or `nightly`, on `main` to update the issue. Locally,
  `python tools/dup.py nightly` or `deep`.
- **CI caches** the embedding model once per jscpd pin and the vectors after each
  deep run. The nightly job restores the vectors so GitHub doesn't drop them
  between weekly runs. A deep run with no saved vectors embeds every function,
  about 70 minutes on a 4-core runner; one with them takes seconds. The deep job
  checks out full history, which the co-change count needs.

### Agents (`python tools/dup.py mcp` and `jscpd --`)

- **`python tools/dup.py mcp`** runs jscpd's MCP server
  ([details](../tools/dup/README.md#agents)). The project files start it for
  Claude Code (`.mcp.json`), Codex (`.codex/config.toml`, read only when the
  project is trusted) and Antigravity (`.agents/plugins/jscpd/mcp_config.json`,
  packaged as a workspace plugin with `plugin.json`).
- **An agent without a project file,** or one server for every project: start
  `python <checkout>/tools/dup.py mcp` as a stdio server. It takes no arguments
  or environment. For example,
  `claude mcp add --scope user jscpd -- python <checkout>/tools/dup.py mcp`.
- **`python tools/dup.py jscpd -- ARGS`** runs any other jscpd command with the
  repo's settings and exits with jscpd's code; the jscpd skills
  ([agent workflow](agent-workflow.md#duplication)) use it. An `--ignore` in ARGS
  replaces the config's ignore list rather than adding to it.
- **The project files run `python`.** No one name works everywhere: some Linux
  images have only `python3`, and on Windows `python3` can be the Microsoft Store
  stub. Where `python` is missing, add the server yourself with the interpreter
  that works there.

## Lint (`tools/lint.py`)

Four tools and one rule of our own, over the files git tracks and the new ones it
doesn't ignore, without `vendor/` and `firmware/test/native/third_party/`:

| Tool | Reads | Settings |
|---|---|---|
| ruff | Every `.py` | `ruff.toml`: pyflakes, syntax errors, likely bugs and unused `noqa` markers, no style (static_analysis/D-28) |
| shellcheck | Every `.sh`, and every other file that starts with an `sh` or `bash` line, whatever its suffix | None |
| actionlint | `.github/workflows/`, with shellcheck for the `run:` blocks. One message about a key that it doesn't know yet is left out (`ACTIONLINT_IGNORES`) | None |
| zizmor | The workflows, `.github/actions/` and `dependabot.yml` | `.github/zizmor.yml`; offline, so a result depends on the commit alone (static_analysis/D-29) |
| `suppressions` | Every source file | [The rule below](#suppressing-a-finding) |

```bash
python tools/validate.py --only lint          # what CI runs
python tools/lint.py                          # the same, without the pass cache
python tools/lint.py host/test tools/dup.py   # a few files or folders
python tools/lint.py --only ruff              # one tool; --only can repeat
```

- **Output:** `file:line: rule: message`, with the fix or the rule's document below
  it. Exit code 1 is a finding, 2 a tool that is missing, crashed or gave output that
  can't be read.
- **Versions:** `tools/requirements-lint.txt` holds the only pins. The doctor, the check,
  CI and the setup scripts read them there, and another version is refused.
- **Not covered:** actionlint doesn't read the `run:` blocks of `.github/actions/`, and
  nothing checks PowerShell.
- **A zizmor finding** that shows a real weakness is a security finding: it goes to the
  user and into a security report, never into a PR
  ([Feedback](agent-workflow.md#feedback)).

### Suppressing a finding

Fix the finding if you can. Otherwise switch the rule off on that line, with its name
and the reason (static_analysis/D-3). No rule is switched off for a file or a folder.

| Tool | On the line |
|---|---|
| ruff | `import hil  # noqa: F401  (puts host/test on the path)` |
| shellcheck | `# shellcheck disable=SC2086 # a word list`, above the command. Not `source=/dev/null`, which hides SC1091 without naming it |
| zizmor | `run: \|  # zizmor: ignore[github-env] writes a fixed text` |
| mypy | `# type: ignore[arg-type]  # a fake port` |
| clang-tidy | `// NOLINT(bugprone-use-after-move): moved back above`, also `NOLINTNEXTLINE`, `NOLINTBEGIN` and `NOLINTEND` |
| cppcheck | `// cppcheck-suppress nullPointer ; checked by the caller` |
| GCC | `#pragma GCC diagnostic ignored "-Wshadow"  // the vendor header shadows`, between `push` and `pop` |
| CodeQL | `# codeql[py/path-injection] the path is the caller's own`, or with `//`, on a line of its own above the finding |
| ThreadSanitizer | Not on the line: `race:<function>` in `cmake/thread_sanitizer.supp`, with the reason above it (static_analysis/D-69) |
| qmllint | `// qmllint disable unqualified`, with the reason in the comment line above: it reads every word after `disable` as a rule |

`lint` refuses a marker without a rule or a reason, with a wildcard, or for a whole
file, also for cppcheck, which no check runs (static_analysis/D-31). clang-tidy finds
its word anywhere in a line, so a comment in C++ can't mention it. A CodeQL marker that
matches no finding fails the check, but for the C++ (static_analysis/D-54).

## CodeQL (`tools/codeql.py`)

GitHub's analysis, which follows a value through the program, with its extended security
rules (static_analysis/D-49).

| Check | Reads | When |
|---|---|---|
| `codeql` | First-party Python, JavaScript, TypeScript and HTML; the workflows and `.github/actions/` | On a pull request, where a finding fails it |
| `codeql-cpp` | First-party C++, without compiling it | Mondays at 04:41 UTC on `main`: `.github/workflows/codeql.yml` |

```sh
python3.14 tools/codeql.py install        # 345 MB, 800 MB unpacked; `install cpp` for the C++
python tools/validate.py --only codeql    # on Windows it runs in WSL
python3 tools/codeql.py run python        # one language, without the pass cache
```

- **Output:** `file:line: rule: message` and the rule's document. Exit code 1 is a finding, 2 a
  CodeQL that is missing, crashed or couldn't parse a file. The C++ of one microcontroller can be
  beyond it without that chip's SDK, so there the run says how many files it read and fails below three
  quarters. Two runs
  of the C++, or a PC and CI, can also differ by a header and its findings, so there a
  suppression that matches nothing is a note. Remove it when neither finds it any more.
- **A finding** that shows a real weakness is a security finding: it goes to the user and into a
  security report, never into a PR ([Feedback](agent-workflow.md#feedback)). For the others see
  [suppressing a finding](#suppressing-a-finding).
- **The version** is in `tools/codeql.json`, with a SHA-256 for each language
  (static_analysis/D-51). To raise it, take the version and the hashes from the
  [CodeQL bundle releases](https://github.com/github/codeql-action/releases): each
  `codeql-bundle-<language>-linux64.tar.zst` is listed with its SHA-256. New rules can bring findings
  in code that is on `main` already, so run it on a PC before the push.
- **The weekly run** puts its findings in the repository's *Security* tab, which only
  maintainers can read. The public log has their number alone (static_analysis/D-52). While the
  latest run on `main` fails, one issue labelled `weekly-codeql` is open, as for the
  [sanitizers](#sanitizers-githubworkflowssanitizersyml) (static_analysis/D-53). On a pull
  request the workflow runs only when its files change, and uploads and posts nothing. By hand:
  *Run workflow*.

## clang-tidy (`tools/tidy.py`)

Three checks follow the paths through our C++ and apply about 20 rules on likely bugs
(static_analysis/D-55): `clang-tidy` for the firmware and the shared libraries, `clang-tidy-host`
for the host and `clang-tidy-ros` for the ROS packages (static_analysis/D-64). A finding fails them.

```sh
python tools/validate.py --only clang-tidy                       # what CI runs; also clang-tidy-host, clang-tidy-ros
python tools/tidy.py firmware/components/core/src/core.cpp       # one file or several, in seconds
python tools/tidy.py --area host                                 # a whole area with this system's build
```

- **The files of the firmware area:** each product `.cpp` of `firmware/`, `aux_controller/`, `protocol/` and
  `hwcaps/` once, with our headers it includes, in the first build that compiles it: native, aux
  native, H723, F411 (SPI, I2C), then the H723's `selftest` image (static_analysis/D-57). It
  configures them in `build/tidy/` and compiles nothing. Tests, generated headers and the
  folders that only ESP-IDF builds are left out; the tool lists those folders.
- **The host area:** each product `.cpp` under `host/`, once, in the superbuild. The check analyses the
  Linux build, on Windows inside WSL. `tools/tidy.py` on Windows takes the Windows build instead: it sees the `_WIN32`
  branches, which no check does, but not `host/agent/`. Run it by hand after a change to such a branch.
- **The ROS area:** `host/ros/`, on Linux with ROS 2 only. `tools/tidy_ros.cmake` stands in for the installed
  host library, so no colcon build is needed.
- **A file with a header of one MCU family** (`src/family/<family>/`) is analysed in every build
  that has it. Other code is read as its first build sees it: a branch that only a later build
  switches on with a macro isn't analysed.
- **The rules** are in `.clang-tidy`, so an editor with clang-tidy shows the same findings.
  They change only with a decision. The compilers own narrowing, signedness and shadowing
  ([compiler warnings](#compiler-warnings-cmakedrivelinkwarningscmake)).
- **Output:** `file:line: rule: message` and the rule's document. Exit code 1 is a finding. 2 is
  a file that clang can't compile, a product file that no build has, or a crash.
- **A function above the complexity limit** of 75 is a finding too: split it. In the folders that `NOT_SPLIT_YET`
  in `tools/tidy.py` names, such functions are only listed at the end, until a phase of the
  [static analysis initiative](../plans/static_analysis/) has split them.
  Code inside a macro and a macro's arguments don't count (`IgnoreMacros`, static_analysis/D-73).
- **A finding:** fix it without changing what the code does, or
  [suppress it](#suppressing-a-finding). [`tools/compare_code.py`](#comparing-firmware-code-toolscompare_codepy)
  shows whether the machine code changed. A struct that is filled with a brace list keeps its members
  without a default: GCC then refuses a list that leaves one out. Boot, update and safety code keeps its own: there a
  fix that changes it is suppressed instead.
- **A new product file** joins the native tests or a target, on the host a target of the superbuild. Until a build compiles it the check fails.
- **The program** is PyPI's `clang-tidy` wheel, which the first run downloads (about 45 MB) to
  `~/.cache/drivelink/clang-tidy/` and checks against `tools/tidy.json` (static_analysis/D-58). To raise the
  version, copy the address and the SHA-256 of its three wheels (`manylinux` for x86-64 and
  aarch64, `win_amd64`) from `https://pypi.org/pypi/clang-tidy/<version>/json`. New rules of the
  analyser can bring findings in code that is on `main` already, so run the check before the push.

## qmllint (`host/gui/.qmllint.ini`)

Qt's linter for the QML module `DriveLink.Style`, as a step of `host-linux` after the build.
`MaxWarnings=0` makes one warning fail it, and the tests then don't run.

```sh
cmake --build --preset linux --target drivelink_gui_style_qmllint   # in host/superbuild, after a build
```

- **Which Qt decides:** CI's 6.10. The 6.12 of the Windows kit has more rules; its target is the
  same with `--preset windows-mingw`, and nothing runs it for you.
- **A failure without a message:** Qt 6.12 counts some warnings that it doesn't print. Add
  `--json -` to the command that Ninja shows to see them.
- **A delegate or an inline component** that uses an outer `id` needs
  `pragma ComponentBehavior: Bound` at the top of the file. Its model roles are then
  `required property`.

## Compiler warnings (`cmake/DriveLinkWarnings.cmake`)

One CMake function, `drivelink_warnings(<target> [extra flags...])`, holds the warning flags of
all first-party C++, and every warning is an error (static_analysis/D-35). ESP-IDF alone keeps
an unused variable or function a warning.

- **Every first-party target that compiles sources calls it**, tests included. Under
  ESP-IDF call it with `${COMPONENT_LIB}` after `idf_component_register()`, never for a
  whole project: ESP-IDF's own components don't pass the flags.
- **No other CMake file sets a warning flag.** What one target needs beyond the shared set
  is an extra flag of its call.
- **The flags apply to C++.** Vendored C keeps its own.
- **A microcontroller build refuses a stack frame over 1,024 bytes** (`-Wstack-usage`,
  static_analysis/D-8, static_analysis/D-47), and one whose size the compiler can't tell. Any
  build that isn't for Linux, Windows or macOS has the limit, and no target has an exception.
  - Let the caller pass the buffer in, or use storage its owner already has. A buffer that
    becomes `static` or a member must have one user at a time.
  - Where several steps are inlined into one frame, keep them functions of their own
    (`[[gnu::noinline]]`), as `runBoot()` in `fw_update` does.
  - Each function's frame is in a `.su` file beside its object file (`-fstack-usage`), and
    `tools/size_trend.py` shows the [largest ones](#size-and-stack-trend-toolssize_trendpy).
    The limit says nothing about the sum over a call chain: the stack marks on the bench do.
- **A header of others that warns inside our code** gets a wrapper with
  `#pragma GCC system_header`, such as `i2c_ll_system.hpp` of the ESP32-S3 aux. Don't
  suppress a warning in our own code: fix it.
- **Dropping a result is an error too** (static_analysis/D-32). Mark a type that reports a
  failure `[[nodiscard]]`, and each function in a header that returns `core_os::Err` or
  `esp_err_t`. Write an intended discard as `(void)`, after checking that the error can be
  ignored there.

`tools/tests/test_cmake_warnings.py` (the `tools` check) names each target without the call,
each flag elsewhere and each unmarked function, and checks the helper's own flags. Its lists
hold the exceptions with their reasons.

## Comparing firmware code (`tools/compare_code.py`)

It shows that a change which must not change behaviour gives the same machine code
(static_analysis/D-34). It compares the object files of two builds: each function, the data
sections, their alignment, and the symbols that other files see. A moved address doesn't show.
It doesn't compare linker scripts, link options or section flags such as `retain`: look at the
diff for those.

1. Build the old version, and copy its build folder elsewhere.
2. Build the new version **in the same folder** as the old one: object files embed source paths.
3. Compare them:

```bash
python tools/compare_code.py <copy of the old build> <build>
python tools/compare_code.py <copy of the old build> <build> --diff runBoot   # both versions
```

It works for the Arm and the ESP32-S3 builds and takes the `objdump` of their toolchain.
`--skip 'GLOB'` leaves out object files, such as those of a PC tool in the fixture's build. The
exit code is 0 for equal code, 1 for a difference and 2 when something can't be read. The
files that read the version differ between two commits. If all files are byte for byte the same
although the commit changed, the second build probably didn't run.

## Size and stack trend (`tools/size_trend.py`)

The flash, static RAM and five largest stack frames of the 12 firmware images. Each night at
05:11 UTC `.github/workflows/size-trend.yml` builds `main`, measures it and rewrites the open
issue labelled `size-trend` (static_analysis/D-60). No growth fails a run or a pull request.

```sh
python tools/size_trend.py measure                 # the builds that validate.py left, all 12
python tools/size_trend.py measure fixture/build   # the images of one build folder
```

It reads finished builds and needs no toolchain. An image it can't measure is an error, and the
others are still measured.

| Value | What it is | Limit |
|---|---|---|
| Flash | The size of the `.bin` | The region of the link map; the smallest app slot of the partition table on the ESP32-S3; 96 KB for the H723 loader, as its linker script asserts |
| RAM | The ELF's sections in each writable region of the link map: variables, and stacks and heaps that are arrays or sections | The region |
| Largest frame | From the `.su` files of the object files that the link map lists, for the functions with a symbol in the ELF, because the linker drops those that nothing calls. Only first-party C++ has such files | The 1,024 bytes of [the build](#compiler-warnings-cmakedrivelinkwarningscmake) |

- **On the ESP32-S3** internal RAM is one value, because instruction and data RAM are one memory at
  two addresses. PSRAM is another, whose limit is the address range and not the chip's size. The
  code and constants that an XiP image runs from PSRAM count as flash only. RTC memory isn't
  measured.
- **Always full:** `SHARED` of the F411 and `SCRATCH_Y` of the fixture, which their linker scripts
  reserve whole. They are in the table but not in the list of values above 90 % of their limit
  (`RESERVED` in the tool).
- **A missing `.su` file** of a first-party C++ object is an error on the STM32 and the fixture. On the
  ESP32-S3 only an image without any is: ESP-IDF's own C++ has none.
- **A frame shown with a file and a line** has a name that GCC cut off, such as that of a part it split
  off a function. It counts without a look at the ELF.
- **Marks** (static_analysis/D-61): a value that grew by over 1 % of its limit since the last run or
  by over 3 % in 30 days, and a largest frame that grew by over 64 bytes since either. A new mark also
  gets a comment, because GitHub notifies nobody of an edit (static_analysis/D-62): each growth
  since the last run is a new one, while the mark for 30 days is new once and then stays. A mark
  links the commits between which the value grew.
- **The history** is in the issue, in a hidden block: a point per measured commit for 35 days, then
  one per month for a year. Don't edit that block by hand: one that can't be read starts a new
  history, and the text says so. Keep the issue open: after it is closed the next run opens another
  with a new history.
- **The table of images** is `IMAGES` in the tool. A new image needs a row there and its folder in the
  workflow; tests fail for a target without one.
- **On a pull request** the workflow runs only when it, the tool or `cmake/DriveLinkWarnings.cmake`
  changes. It then posts nothing, and the text is in the job summary (static_analysis/D-44). By
  hand on `main`: *Run workflow*.

## Version (`VERSION`)

The root `VERSION` (semver) is the one version of the repository.
`python tools/version.py` prints the full version. `--check` (in `gen`) fails when
a `package.xml` copy differs or a CMake build it lists (the firmware targets, the
fixture, `protocol/`, `hwcaps/`, `libdrivelink/`, the superbuild and the ROS
packages) doesn't take its version from `cmake/DriveLinkVersion.cmake`. It doesn't
read the GUI's and agent's CMake files, nor the installer and `.deb` scripts,
which take the version from `VERSION` when they run.

- **Who uses it:** `cmake/DriveLinkVersion.cmake` gives it to every CMake project
  before `project()`: the firmware and HIL app as `PROJECT_VER` (GET_INFO's
  `firmware_version`; `bench_fw.py`'s `-D PROJECT_VER` wins), `protocol/`,
  `libdrivelink/` and the superbuild, the GUI's About, the installer and the
  `.deb` packages (with `~ubuntu<release>` appended). vdev reports
  `<VERSION>-vdev`. The five `package.xml` files repeat it literally.
- **The full version:** a build at a clean checkout of tag `v<VERSION>` uses it as
  is. Any other build appends `+g<sha7>`, and `.dirty` with modified tracked
  files (git is read at configure time).
- **A Main build** is `<next patch>-main.<count>+g<sha7>`, such as
  `0.3.3-main.2982+g1234567` after the release 0.3.2, with the number of commits
  up to it (distribution/D-21). It sorts after the last release and before the next one; Debian
  packages write it `0.3.3~main.2982+g1234567` for the same order.
  The job `changes` computes it for a push to `main` (`tools/version.py --main`) and passes
  it to every job that builds.
- **`DRIVELINK_VERSION_FULL`** (`<VERSION>[+suffix]`, or a Main version) in the environment wins in
  both: `validate.py` passes the Windows checkout's version to the `deb` build in
  WSL, whose git cannot read a Windows worktree.

**To release:**

1. Write the [text for users](../packaging/releases/README.md):
   `python tools/release.py notes <VERSION>` drafts it. Then run
   `python tools/release.py <VERSION>` (or the VS Code task
   `Release version`) on `main`. After a confirmation it updates `VERSION` and the
   five `package.xml` files, runs `gen` (`--validate` picks another set), commits,
   tags, and pushes `main` and the tag. Or by hand: edit those files, merge, then
   push tag `v<VERSION>` on that commit.
2. Before the tag, every hardware case must pass at that commit on the bench PC, on both
   mains ([how](bench.md#hil-runner-and-recovery), under "Before a `v*` tag"). No workflow
   checks this, nor does `release.py`, which commits and tags in one go: `--no-push` leaves
   both local until the check passes.
3. CI runs every job on the tag. When all the check jobs pass, the `release` job
   checks the tag against `VERSION`, the text, and that every package has a right record and carries the
   plain version (`tools/channel_write.py collect`). It fills a draft, compares every file's SHA-256 with what
   GitHub has, and publishes the GitHub Release last, with:
   - one firmware zip per public image, now the three of the ESP32-S3
     (`drivelink-firmware-<version>-esp32s3.zip`, `-esp32s3-r8-xip.zip` and
     `-esp32s3-r2-xip.zip`, as `fw-s3-package` wrote them), and the zip of its symbols
     (`drivelink-symbols-<version>-<image>.zip`). A package whose record
     doesn't allow a public channel stays out;
   - `DriveLink-<version>-setup.exe`;
   - 30 `.deb` packages: the CLI and agent for Ubuntu 26.04 and 24.04, the GUI
     for 26.04, and the five DriveLink ROS packages for Lyrical and Jazzy, all
     for amd64 and arm64;
   - `drivelink-docs-<version>.zip` and `SHA256SUMS`.
4. `apt-publish` then signs those packages into the apt repository on GitHub
   Pages ([packaging/apt/README.md](../packaging/apt/README.md)) and the version into the
   [index of the channel Release](../packaging/channels/README.md#how-a-version-is-published).

A Main build is published once a day, without any of this ([`main-channel.yml`](#main-channelyml-withdrawyml-and-pagesyml)).

## Linux packages (`tools/setup_linux.sh`)

The one list of Ubuntu packages, for the WSL distro and the CI containers (26.04;
the `agent` profile also on 24.04, where CI builds the packages without the GUI).
It installs only what is missing and never removes or upgrades anything.
The ROS archive key, Arm toolchain and Pico SDK downloads retry transient
errors up to five times.

| Profile | Packages for | Used by |
|---|---|---|
| `base` | compilers, CMake, Ninja, `ccache`, Python 3, PyYAML, git, gpg | `gen`, `native`, `aux-native` (CI native-tests), `apt-repo` |
| `agent` | `base` plus the development packages of libcurl and libusb (the GUI-less superbuild; no Qt) | `agent` (WSL and CI), `deb` on 24.04 (CI) |
| `host` (default) | `agent` plus pytest, Ubuntu's Qt 6.10 development packages, the QML modules and the offscreen platform plugin | `host-linux` and `deb` on 26.04 (WSL and CI) |
| `ros` | `agent` plus ROS 2 (Lyrical on 26.04, Jazzy on 24.04), with `ros-base`, `ros2-control`, `ros2-controllers`, `ament-cmake-gtest`, `xacro`, `robot-state-publisher` and `ros-dev-tools` (colcon, rosdep). The setup script adds the ROS apt source when needed and checks the key fingerprint | `ros` (WSL and CI), `ros-jazzy` (its image) |
| `ros-deb` | `base` plus Bloom, rosdep, Debian packaging tools and the ROS build dependencies (`hardware_interface`, `controller_manager_msgs`, `diagnostic_msgs`, `pluginlib`, `rclcpp_lifecycle`). Any additional Build-Depends from the generated control file are installed on demand | `ros-deb` |
| `arm` | `base` plus the pinned Arm GNU Toolchain `14.3.rel1` in `/opt/arm-gnu-toolchain-14.3.rel1` (`x86_64` and `aarch64`) and Pico SDK `2.2.0` in `/opt/pico-sdk-2.2.0` | `fw-h723`, `fw-h723-package`, `aux-f411`, `fixture` (`amd64`-only in CI) |
| `guide` | `python3`, `python3-yaml`, `ca-certificates`, and the libraries and fonts Playwright's Chromium needs (its `install-deps chromium` list for Ubuntu 24.04 and 26.04, `fonts-liberation`); a note when Node 22 is missing. The browser itself comes from `python tools/dev.py guide setup`, as the user | `guide` (local and CI) |
| `dup` | `python3`, `pipx`, `ca-certificates`, then the pinned jscpd 5.4.4 through pipx (in `/opt/pipx`, the program in `/usr/local/bin/jscpd`) | `dup` (local; CI installs jscpd with pip) |
| `lint` | `python3`, `pipx`, `ca-certificates`, then the tools of `tools/requirements-lint.txt` through pipx, as for `dup` | `lint` (local; CI installs them with pip) |

```bash
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh host
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh ros    # the ros check
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh dup    # jscpd for the dup check
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh lint   # the lint tools
```

`sh tools/setup_linux.sh --check <profile>` only reports what is missing;
`host-linux` runs it first. `.gitattributes` keeps `*.sh` at LF, because WSL runs
the scripts from the Windows checkout.

## Windows tools (`tools/setup_windows.py`)

It downloads, SHA-256-verifies and unpacks the pinned Windows tools into
`%LOCALAPPDATA%/drivelink/tools/`: `ccache` (`ccache-<ver>/`), `arm` (Arm GNU
Toolchain, `arm-gnu-toolchain-14.3.rel1/`), `pico` (the Pico SDK) and `picotool`.
Append `--check` to verify an installation only:

```powershell
python tools/setup_windows.py ccache
python tools/setup_windows.py arm
python tools/setup_windows.py arm --check
```

On Windows, `validate.py` uses the pinned `ccache` by default. Set `cache.ccache`
or `DRIVELINK_CCACHE_BIN` for a different installation.

## CI (`.github/workflows/ci.yml` and `.github/workflows/docs.yml`)

Each job provides a toolchain and calls `tools/validate.py --only <checks>`; the
commands are in the script.

**`ci.yml` runs on** every pull request (`opened`, `synchronize`, `reopened`,
`ready_for_review`, `labeled`, where only a label that starts with `ci:` restarts
CI), pushes to `main`, pushed release tags (`v*`), a monthly UTC schedule (`0 3 1 * *`) and
`workflow_dispatch`.

- **Timeouts:** every job sets a job-level `timeout-minutes` of roughly 3× its
  measured runtime (10-minute floor). `host-windows-tests` and
  `host-windows-package` keep 45- and 30-minute step timeouts inside 55- and
  60-minute job timeouts, so diagnostic artifacts still upload on a step timeout.
- **Timings:** `validate.py` appends its per-step timings to the job summary.
- **Actions are pinned** to a commit, with the version in a comment
  (`uses: owner/name@<40 hex digits> # v1.2.3`); a tool test fails on anything
  else. `.github/dependabot.yml` proposes updates each month.
- **Permissions:** a workflow defaults to `contents: read`; a job that must write
  asks for it itself.

### Which jobs run (`changes`)

The first job, `changes`, checks all tracked paths for Windows reserved device
names on Linux before running `tools/validate.py --affected` and `--ci-images`.
It emits the selected `jobs`, `arches`, the `matrices` of
`linux-package`, `linux-install`, `ros-deb` and `apt-install`, whether the run is a
`draft`'s, and the image refs below.

| Event | Jobs | Architectures |
|---|---|---|
| Ready pull request, or a draft labelled `ci:affected` (`--affected <base sha>`) | Those whose checks' inputs (the fingerprint pathspecs) or own `inputs` in `CI_JOBS` (such as the smoke scripts of `linux-install`) the commits touch, and the jobs they need | `amd64` |
| Draft pull request (`--affected <base sha> --draft`) | The same without `host-windows-tests`, `host-windows-package`, `linux-package`, `linux-install`, `ros`, `ros-deb`, `apt-repo`, `apt-install` and `guide-preview` (`draft=False` in `CI_JOBS`) | `amd64` |
| Pull request that touches `.github/`, `tools/validate.py`, `tools/validation/` or `tools/ci.Dockerfile` | Every job; on a draft, every draft job | `amd64` |
| Pull request labelled `ci:full` (`--full`) | Every job | Both |
| Push to `main`, `v*` tag, `workflow_dispatch`, schedule, or a git error (with a warning) | Every job | Both |

- A plans-only or skills-only PR runs `changes` and `docs`. A docs-only PR adds
  `native-tests` (for `gen`), and `tools-linux` and `tools-windows` when it touches
  a page the tool tests read (this one, `docs/setup.md`, `docs/protocol/`,
  `docs/boards/`). Skipped jobs count as passing.
- **The guide:** on a pull request the `guide` check doesn't select
  `guide-preview`, because that job needs `host-linux-tests`, `firmware-package`
  and `apt-repo` (so the Linux and ROS `.deb` builds too). `docs.yml` triggers on
  every input of the `guide` check and builds and checks the guide there, so a
  guide-only PR runs `native-tests` and `docs.yml`. `guide-preview` still runs on
  a PR when its own inputs (`tools/apt_repo.py`, `tools/package_fw.py`,
  `guide/screenshots.json`) or the CI itself change, with `ci:full`, and on every
  other event.
- **Locally,** `python tools/validate.py --affected origin/main` prints the
  selection for the current branch's commits (`--draft` shows a draft's, `--full`
  the `ci:full` one) and `python tools/validate.py --ci-images` the image refs.

### Result of a run (`CI passed`, `main-issue`)

Both use `tools/ci_result.py` (tests: `python tools/unit_tests.py test_ci_result`).

- **`CI passed`** (job `ci-passed`) runs last and always. It fails when a job failed
  or was cancelled, and when a selected job was skipped, as `linux-install` is after
  a failed `linux-package`. A ruleset can require this one check on `main`
  (ci_gate/D-23): Require status checks to pass, with `CI passed` from GitHub
  Actions, and Repository admin in the bypass list, because `tools/release.py`
  pushes the version commit straight to `main`. Give it a ruleset of its own: a
  bypass covers its whole ruleset, and `main_protection` also forbids deleting and
  force-pushing `main`.
- **Its name changes** when the run says nothing about a merge into `main`. GitHub
  keeps a check with the commit, whichever run made it, and counts a skipped one as
  passed. So it is `Draft checks` on a draft without `ci:affected` or `ci:full` (green when the
  run was cancelled, as marking the PR ready does), `No CI for this label` when a label without the prefix `ci:` was added,
  and `Checks passed, base is not main` on a PR into another branch.
- **After a base change to `main`** `CI passed` is missing, because the change starts
  no run. Push, or close and reopen the PR.
- **`ci:full`** isn't enforced: a `CI passed` from before the label stays valid while
  the full run goes. Wait for that run.
- **`docs.yml` isn't covered:** it is a workflow of its own, which most PRs don't
  start. Look at its result in a PR that touches the guide's inputs.
- **`main-issue`** runs after every run on `main` (ci_gate/D-11), also a scheduled or
  manual one. While CI fails there, one
  open issue labelled `main-broken` names the commit, the failed jobs and the first
  red run. Each run edits it, and the first green run closes it with a comment. A
  cancelled run, or one whose commit is no longer the head of `main`, changes
  nothing.

### Prebuilt images (`images-build`, `images`)

The Linux and ROS jobs with a `setup_linux.sh` profile run in prebuilt public
GHCR images (`ghcr.io/<owner>/drivelink-ci`), built from `tools/ci.Dockerfile`
(`ubuntu:<release>`) and `tools/ros.Dockerfile` (`ros:<distro>`) with
[`tools/setup_linux.sh`](#linux-packages-toolssetup_linuxsh), and verify them
with `sh tools/setup_linux.sh --check <profile>`. So `ci.yml` holds no package
list.

- **Tags** are `<profile>-<base>-<hash>`; the hash covers the monthly UTC
  `YYYY-MM` epoch, `tools/setup_linux.sh` and the relevant Dockerfile.
- **A missing tag or architecture** on a non-tag `push`, `workflow_dispatch` or
  `schedule` (a changed `tools/setup_linux.sh`, a new month): `images-build`
  builds it natively on `ubuntu-latest` (`amd64`) and `ubuntu-24.04-arm`
  (`arm64`) and refuses to overwrite an existing tag, then `images` publishes the
  manifest tags before the jobs that use them run. When every needed tag exists,
  both are skipped. A GHCR lookup error fails `changes` instead of rebuilding.
- **Pull requests never push to GHCR.** Where a selected image is missing (forks
  and `setup_linux.sh` edits included), `changes` emits the stock
  `ubuntu:`/`ros:` image and the job installs its profile.
- **`v*` tag builds** always pass `--stock` and install on stock images, so
  releases never depend on mutable GHCR tags.
- **Outside CI,** a Linux machine without a check's toolchain runs it in the same
  image ([cloud sessions](cloud.md#cis-images)).
- **Always stock:** `linux-install`, `apt-install`, `release-guide`, `release`, `apt-publish` and
  `guide-deploy`, so the clean-system install checks remain authentic;
  `firmware`, `aux-s3`, `firmware-package` and `qemu-s3` use `espressif/idf:v5.5.2`;
  `guide-preview` uses stock `ubuntu-24.04`, where `setup_linux.sh guide` is
  faster than a container pull.

### Compiler and FetchContent caches (`.github/actions/ccache`)

- **Every compiling job** restores `ccache` through this action: pinned Windows
  `ccache` (`tools/setup_windows.py ccache`), `setup_linux.sh`'s on Linux and
  ROS, and `IDF_CCACHE_ENABLE=1` in the IDF containers. It exports `CCACHE_DIR`,
  `CCACHE_BASEDIR`, `CCACHE_NOHASHDIR=1`, `CCACHE_COMPILERCHECK=content` and a
  per-job `CCACHE_MAXSIZE` (300 to 600 MB, under the 10 GB repository cache
  budget), and appends `ccache -s` to the job summary. Keys are separate per job,
  OS, architecture and toolchain or config (Debug and Release included).
  The ESP-IDF builds of `validate.py` drop `CCACHE_BASEDIR` in CI: its relative paths would
  hide from the `paths` check of `fw-s3` what a build without ccache stores. A local build with
  ccache keeps it, so its image stores paths relative to the build folder, not to the repository:
  the size doesn't depend on the checkout's folder there either, but can differ from CI's by a few
  bytes, and only CI's `paths` check finds a source path that comes back.
- **The eight FetchContent jobs** (`host-windows-tests`, `host-windows-package`,
  `host-linux-tests`, `agent`, `ros`, `linux-package`, `ros-deb`, `qemu-s3`) also restore
  `DRIVELINK_DEPS_CACHE`, keyed by `tools/validate.py --deps-key` from `changes`.
- **`size-trend.yml`**, `faults.yml`, `renode.yml` and the job `faults` restore the caches of the jobs that build the same code and save none.
- **Saving** runs only on pushes to `main`; PRs only restore. `v*` tag builds set
  `CCACHE_DISABLE=1` and skip both caches, so release builds compile from clean
  (they keep the pinned `windows-qt` kit cache and the npm cache).

### Jobs

| Job | Checks and environment |
|---|---|
| `native-tests` | `gen`, `native`, `aux-native` in the `base` image (`ubuntu:26.04`) |
| `tools-linux`, `tools-windows` | `tools` on `ubuntu-latest` and `windows-2025`, with Python 3.12 and PyYAML |
| `docs` | `docs` on `ubuntu-latest` with Python 3.12 and PyYAML. The `gen` run in `native-tests` checks the whole tree's decision IDs and README rules, so a bare ID in code or a new component without a README fails there |
| `hil-unit` | `hil-unit` on `ubuntu-latest` with Python 3.12, pytest and PyYAML |
| `vscode` | `vscode` on `ubuntu-latest` with Python 3.12, Node 22 and the runner's `xvfb-run`. It caches VS Code by its version; only `main` saves that cache |
| `dup` | `dup` on `ubuntu-latest` with Python 3.12 and the PyYAML and jscpd pins of `tools/requirements-dev.txt`. Appends `summary.md` to the job summary and uploads the reports as `dup-reports`, also when the gate fails |
| `lint` | `lint` on `ubuntu-latest` with Python 3.12 and `pip install -r tools/requirements-lint.txt` |
| `codeql` | `codeql` on `ubuntu-latest` with Python 3.14, after `tools/codeql.py install`. It uploads nothing |
| `layers` | `layers` on `ubuntu-latest` with Python 3.12 and PyYAML |
| `clang-tidy` | `clang-tidy` in the `amd64`-only `arm` image, which has both compilers |
| `clang-tidy-host` | `clang-tidy-host` in the `host` image. It restores the dependencies that `host-linux-tests` saves |
| `clang-tidy-ros` | `clang-tidy-ros` in the `ros` image of `lyrical`, with the dependencies that `ros` saves |
| `faults` | `faults` in the `host` image, with the entries that differ from the commit a PR or push starts from. It restores the compiler cache of `native-tests` and the dependencies that `host-linux-tests` saves. The job summary holds a table of the entries |
| `firmware` | `fw-s3-hil-app` and `fw-s3-bench` in `espressif/idf:v5.5.2`, a matrix. Uploads the bench image's flash parts as `s3-bench-image`, which never reaches a release |
| `aux-s3` | `aux-s3` in the same container. Uploads `drivelink-firmware-s3aux`, which isn't public yet |
| `firmware-package` | `fw-s3-package` in the same container (git marked safe, so the version has its `+g<sha7>`). Uploads `drivelink-firmware`: each image's folder, zip and symbols. The guide's web flasher gets the generic (`esp32s3`) package |
| `qemu-s3` | `qemu-s3` in the same container, which has QEMU's libraries, on the images of `firmware` and `firmware-package`. `amd64` only, 20-minute limit, also on drafts. Uploads `qemu-s3-failures` when it fails ([reading a failure](qemu.md#read-a-failure)) |
| `fw-h723` | `fw-h723`, `fw-h723-package` and `aux-f411` in the `amd64`-only `arm` image. Uploads `drivelink-firmware-stm32`, which isn't public yet |
| `fixture` | `fixture` in the same image |
| `host-linux-tests` | `host-linux` in the `host` image (`ubuntu:26.04` with Ubuntu's Qt 6.10, the GUI's API floor). Also covers the installed CMake packages, the Linux PTY serial path and SIGINT during testgen START. It skips the `agent` ctest label, so each test runs once. Except on a draft, it then renders the guide's scenario list against vdev and uploads `guide-screenshots` (ci_gate/D-24) |
| `host-windows-tests` | `host-win` on `windows-2025` with Python 3.12 (45-minute limit) and MSYS2's lld (`DRIVELINK_LLD`), so it links as it does locally |
| `host-windows-package` | `installer` on `windows-2025` (30-minute limit), with GNU ld and Inno Setup 6.7.1 from Chocolatey when the runner lacks it. Uploads the setup exe and its record as `drivelink-windows-installer`, renders the installed GUI's screens and runs `app_release_smoke.py` |
| `agent` | `agent` in the `agent` image (no Qt). Uploads `agent-validation` on failure |
| `ros` | `ros` in the `ros` images, a matrix of `lyrical` and `jazzy`. Uploads `ros-<distro>-validation` |
| `linux-package` | `deb` in the `host` (26.04) and `agent` (24.04) images, per architecture. The 24.04 build also holds the GCC 13 floor on Linux. Uploads `drivelink-debs-<release>-<arch>`: the CLI and agent packages, plus the GUI on 26.04, and their record |
| `linux-install` | [Clean-container installs](#install-and-publish-jobs) of each `linux-package` artifact |
| `ros-deb` | `ros-deb`: the five Bloom packages per ROS distro and architecture |
| `apt-repo` | `apt-repo` on the `linux-package` and `ros-deb` output, with `DRIVELINK_APT_ARCHES` from `changes`: 15 packages for `amd64`, 30 for both. Uploads the throwaway-signed repository as `apt-repo-test` |
| `apt-install` | `ros-deb-install` from that repository, in clean ROS containers |
| `guide-preview` | `guide` on stock `ubuntu-24.04` with Node 22. Builds the guide with CI-built firmware and screenshots, combines it with the test-signed apt tree and uploads `guide-preview` |
| `release-guide`, `release`, `apt-publish`, `guide-deploy` | [Only on a `v*` tag](#install-and-publish-jobs) |

- Host tests and host packages are separate jobs, so a test failure never hides
  the package's result and each job finishes sooner.
- Both host checks run the CLI replay and device-model CTest cases. The installed
  consumer uses typed model headers with JSON package discovery disabled.
- **The Qt kit on Windows** (`.github/actions/windows-qt`) caches Qt 6.12.0
  `win64_mingw`, Qt's MinGW 13.1.0, CMake and Ninja under `C:/Qt` and verifies
  the SDK version. The validator and the preset enforce that compiler; the
  runner's default cannot replace it.
  - It uses aqtinstall pinned to upstream commit
    `5a49f2b391ae8ee1d3c0dd87f8b33c1d49a4deb7`: released 3.3.0 does not handle
    the split Windows Qt 6.11+ repositories. The workflow names the exact Qt
    version and the `tools_mingw1310` variant; aqt verifies the archives.
  - Bump the cache key when changing the kit or the installation recipe; no
    fallback cache may supply a different kit.
- **Windows logs:** validation logs and JSON/text summaries are uploaded even on
  failure or timeout.
- **Chromium for the guide jobs** (`docs.yml`, `guide-preview`, `release-guide`, all
  `amd64`): `.github/actions/guide-browser` caches `~/.cache/ms-playwright`,
  keyed on the `playwright-core` version in `guide/package-lock.json`, and
  `tools/dev.py guide setup` installs the browser only on a cache miss.

### Install and publish jobs

- **`linux-install`** installs each `linux-package` artifact in a clean container
  of its release and architecture that has only git and Python.
  `installed_packages_smoke.py` covers the install; an upgrade from a relabelled
  lower version, during which the service is never restarted; remove, reinstall
  and purge; `systemd-analyze verify` and `udevadm verify`; and on 26.04 the
  upgrade from the older single `drivelink` package. On 26.04
  `installed_gui_smoke.py --deb --vdev` also renders every screen of the
  installed GUI against the installed vdev, with an image chosen in the file
  picker; the screenshots are uploaded as `drivelink-installed-screens-<arch>`.
  `host-windows-package` runs the same test on the installer it built
  (`--installer`, installed per user and removed again; its screenshots are
  `drivelink-installed-screens-windows`). Then `app_release_smoke.py` builds the
  same source as a newer Main version and updates the installed app to it, goes
  back with the CLI and repairs a killed installation, per user and for all users.
- **`apt-install`** runs `host/test/apt_repo_smoke.py --ros`: install and purge,
  the GUI resolves on 26.04, a copy signed by another key is refused, and the
  packaged launch runs against the installed agent and vdev. `release` waits for
  it.
- **`release-guide`** builds the guide of the release and `drivelink-docs-<VERSION>.zip` (`tools/guide.py
  zip`, stamped with the tag commit's time).
- **`release`** runs after every check job of `ci.yml` and `release-guide` passed; a job that was
  skipped does not count. [Version](#version-version) says what it checks and
  publishes. Started again, it replaces a draft and leaves a published release as it is.
- **`apt-publish`** runs after `release` in the environment `apt-repo`, which
  holds the apt key and the index key (`APT_SIGNING_KEY`, `INDEX_SIGNING_KEY`; only `v*` tags may deploy to it, so
  no other job can read them). It signs the apt tree, checks the key against `packaging/apt/FINGERPRINT`, combines
  the tree with the guide, and signs the index.
- **`guide-deploy`** hands the result to `pages.yml`.

### `main-channel.yml`, `withdraw.yml` and `pages.yml`

What they publish and how to use them is in
[packaging/channels](../packaging/channels/README.md#how-a-version-is-published).

- **`main-channel.yml`** runs every day at 01:23 UTC and by hand from `main`. It takes the packages of the newest push to
  `main` whose CI passed and builds nothing. **On a pull request** that touches the publishing tools it does the same with
  throwaway keys, runs apt against the result, compares the other parts of the website, and publishes nothing. Its job
  `dry-run` uploads the index as `main-channel-dry-run`.
- **`withdraw.yml`** runs by hand, from `main` or from a `v*` tag. It publishes the index also when apt or the web flasher
  can't go back, and its last job then fails.
- **`pages.yml`** is the only workflow that changes the website and the branch `gh-pages`. `docs.yml`, `ci.yml` on a tag,
  `main-channel.yml` and `withdraw.yml` call it with an artifact and the name of their part
  (`tools/pages_tree.py`). One job reads the branch, replaces the part, checks both indexes and every apt suite, pushes
  one commit and deploys. The jobs wait for each other in the group `pages`, and none is dropped (`queue: max`).
  If only the deployment failed, start the job again.
- Only jobs that no pull request reaches have `contents: write`, and only single steps see a signing key
  (`PublishingTest` in `tools/tests/validate_tests/test_workflows.py`).

### `docs.yml`

Runs on pull requests touching any input of the `guide` check, on pushes to
`main` touching guide, protocol, handbook-tool, decision-log or version files, and
on `workflow_dispatch`. Each branch and pull request has its own concurrency group.

1. It installs Node 22 (cached on `guide/package-lock.json`), Chromium's
   libraries (`setup_linux.sh guide`), `npm ci` and Chromium.
2. It runs the guide tests with `DRIVELINK_REQUIRE_CHROMIUM=1`, so the Mermaid
   renderer test can't skip, and the GUI Theme generator tests with
   `DRIVELINK_REQUIRE_NODE=1`, so the `export_tokens.js` hash parity test can't.
3. It checks out `gh-pages` when present and runs
   `tools/guide.py build --out guide/dist`, with `--from-published build/gh-pages`
   to reuse the published light and dark GUI screenshots and Web Flasher
   firmware.
4. **On a pull request** it uploads that site as the `guide-site` artifact, kept
   14 days: download it and run `python tools/guide.py serve --site <folder>` to
   review it (handbook/D-39).
5. **Otherwise** it hands the site to [`pages.yml`](#main-channelyml-withdrawyml-and-pagesyml), which replaces
   the guide on the website and on `gh-pages` and leaves the apt suites and the indexes as they are.

### `feedback.yml`

Every day at 04:11 UTC, and by hand from `main`, it runs
`python tools/feedback.py report --post`, which rewrites the issue labelled
`feedback-summary` ([what it shows](../tools/feedback/README.md#the-summary-issue)).
On a pull request that changes the workflow or the code behind the report it prints
the summary in the job summary and posts nothing.

## Sanitizers (`.github/workflows/sanitizers.yml`)

The tests built with GCC's sanitizers, each night on `main` at 03:17 UTC
(static_analysis/D-7). No pull request waits for them.

| Check | Runs | Finds |
|---|---|---|
| `san-native` | Every test of `native` and `aux-native` | Memory errors, leaks and undefined behaviour |
| `san-host` | Every host and agent test but the GUI's, with the vdevs, CLIs and probes they start | The same |
| `san-thread` | `host-unit`, `host-vdev-unit`, `host-vdev-models` and `host-concurrency` | Data races |

```sh
python tools/validate.py --only san-native   # needs WSL on Windows
```

- **The build** is `-DDRIVELINK_SANITIZE=address` (with undefined behaviour) or `=thread`, from
  `cmake/DriveLinkSanitize.cmake`. It uses `-O1`, has three times the time limits of the host
  tests and doesn't fail on warnings, because GCC reports false ones there
  (static_analysis/D-42). The folder is `build/san-<name>`, or
  `~/.cache/drivelink/<worktree>/san-<name>` in WSL.
- **The run** is `tools/sanitizers.py <build folder>`. A report of any process fails it, also
  when every test passed. Each different report is printed once, as
  `file:line: rule: message` with the programs it came from and its text. The raw files are in
  `sanitizer-reports/` of the build folder.
- **Leaks** are looked for only when a program exits normally. The tests end each vdev that way,
  but one they kill or restart on purpose, and most agents of `agent-integration`, only report
  memory errors and undefined behaviour. The run says how many threads the leak checker could not
  read, as on GitHub's runners: it may miss leaks there.
- **The control:** first `sanitizer_control` runs one planted bug of each kind
  (`cmake/sanitizer_control.cpp`). One that goes unreported fails the run, because such a build
  would call every test clean.
- **Known false reports** of the thread sanitizer are in `cmake/thread_sanitizer.supp`, one function
  each with the reason (static_analysis/D-69). Everything else is a finding to fix.
- **One test again:** `python3 tools/sanitizers.py <build folder> -- -R '^host-unit$'`, in WSL
  on Windows.
- **The issue:** while the latest run on `main` fails, one issue labelled `nightly-sanitizers` is
  open. It names the failed jobs and the first red run; the next green run closes it. An older run that
  is run again changes nothing. Its code,
  `ci_result.py nightly-issue`, serves any nightly workflow under a label of its own. Results
  are never retried.
- **On a pull request** the workflow runs only when the sanitizer files change, and posts nothing
  (static_analysis/D-44). By hand: *Run workflow*.

## Planted faults (`tools/faults.py`)

An entry of the fault catalog names a bug that could really happen and the tests that must fail with it.
The tool plants it in a copy of the tree under `build/faults/`, never in the checkout, and runs them.
Commands, the format of an entry and the outcomes: [tools/faults/README.md](../tools/faults/README.md).

```sh
python tools/faults.py run --changed          # the entries that the branch touches, as the job does
python tools/validate.py --only faults-all    # the whole catalog, as each night
```

- **The job `faults`** runs the entries whose own text, fault file, test file or test helper a pull request or a
  push to `main` changes, also on a draft (simulation/D-54). A pull request that touches none of these files doesn't start
  it. One that starts every job, such as a change to `.github/`, ends it without a build.
- **Each night** at 04:41 UTC, `.github/workflows/faults.yml` runs the whole catalog on `main`, because a change to a
  file that no entry names can weaken a test too. While its latest run fails, one issue labelled `nightly-faults`
  is open. Results are never retried. On a pull request it runs only when the tool or the workflow changes, and
  posts nothing. By hand: *Run workflow*.
- **Red in your PR?** Run the entry alone: `python tools/faults.py run ID`.

  | Outcome | What to do |
  |---|---|
  | `survived` | The tests no longer notice the fault. If you changed a test, it lost a check: put it back. If you changed the code, see whether the fault still breaks the behavior there, and move it to where it does |
  | `wrong failure` | The tests fail in another way than the entry names, such as a crash in place of an assertion. Find out why before you change `fails_by` |
  | `no effect` | The fault's code is no longer built into the test's programs. Name a test that builds it |
  | `bad test` | The test fails, or doesn't run, without the fault. Fix that first |
  | Exit code 2 | The tool couldn't judge: the output names the text that no longer matches once, the renamed test or the build that failed. For a changed text write the same fault for the new code. `gen` finds this too |

  Never loosen a test or `fails_by` to get an entry green. Drop an entry only when its behavior is gone.

## Host concurrency and time checks

### GUI shell checks

<a id="gui-shell-checks-h2a-2"></a>

- **In both host checks** the GUI's tests run offscreen with software rendering:
  `gui-quick`, `gui-gallery`, `gui-backend` (C++/Qt model and real-vdev
  lifecycle, arm, DISARM and ack, uncertain outcomes, and key, popup and scrim
  flows), `gui-monitor`, `gui-tune`, `gui-panels` (custom panels on vdev),
  `gui-settings`, `gui-aux-page`, `gui-drive` and `gui-aux-update` (on vdev's simulated
  aux), `gui-remote` (the remote rules on both OSes; on Linux also through
  `drivelink-agent` and vdev), `gui-screenshots` (Connect and Device at both
  sizes and themes) and `gui-options` (the command lines that `drivelink-gui`
  refuses). Linux also checks an in-place Boot over the vdev PTY.
- **Run them alone:** `ctest --preset windows-mingw -R '^gui-'` (or `linux`) from
  `host/superbuild`. The full scenario render, which can repeat the backend tests
  and writes four dimension-checked PNGs per scenario, is in
  [host/gui/README.md](../host/gui/README.md#shell-screenshots).
- **On the bare board:** `gui_backend_tests benchBoard` with
  `DRIVELINK_GUI_BENCH_ENDPOINT=serial://COM3` (see the GUI README).
- **Watchdogs:** each suite's QtTest function timeout (60 or 90 seconds) is below
  its CTest limit, so Qt can report a blocked function before the outer timeout.
  The safe-mode and link-loss test records its teardown and reconnect stages in
  failure logs.
- **State:** scenario provisioning and fault injection use fresh temporary vdev
  state. The GUI app's direct `--endpoint ... --out DIR` mode uses the supplied
  device without scenario injection. Native arming fixtures save slower loop
  rates and watchdog settings so they survive a simulated reboot.

### Library checks

| CTest | Covers |
|---|---|
| `host-hil-vdev-aux`, `-motor`, `-signals`, `-core`, `-h723`, `-h723-motor` (`host/test/hil/`) | The HIL suite against vdev, in parts that run beside each other; `-core` holds every file that no other part names (`host/test/CMakeLists.txt`), and `-h723` and `-h723-motor` the cases that depend on the board, on vdev as an H723. `test_identity.py` covers CLI Unicode and byte limits, SAVE, reboot, REVERT, the immutable device id, and an armed rename with a mock actuator through `async_probe` |
| `host-concurrency` | Single and batched typed admission racing close. Transport cancellation runs outside operation-owner locks, to avoid an I/O-join lock cycle. This is stress coverage, not a forced scheduling interleaving. On MinGW, `test_thread_exit.cpp` fills thread storage as libgcc frees it and fails if a service thread's exit reads it |
| `host-async` | A separate real-vdev consumer of the async API |
| `host-link` | The link trial and the baud auto-detection of `libdrivelink` (`link_probe`) against vdev: over TCP, and on Linux also over a PTY, where vdev drops the traffic of every other rate and of moved wires, and where a lost first frame or read must cost less than the 1 s command watchdog |

They run beside the unit, model, CLI replay, integration and install tests.

- **Identity on the bare board:**
  `python host/test/identity_smoke.py --cli <cli> --endpoint serial://COM3 --probe <async_probe>`
  runs the same workflow. It requires clean saved settings and idle groups and
  restores them.
- **`host/test/async_probe`** takes one endpoint. On a bare loops-only serial
  device it also reboots it and restores the original idle groups. On a UART link it
  checks Boot invalidation and the reload of the same model. On USB, where the port
  goes away, it checks that the model reports the lost link, then loads a new one on
  the same endpoint. Its preconditions and the native scheduling distinction are in
  [host/README.md](../host/README.md).
- **`link_probe`** also drives the
  [link-trial bench procedure](bench.md#link-trial).
- **`time_smoke.py`** checks the production mapped-time fields and the held-out
  residual and drift gates. Run it idle and with `--traffic` for the CH343.

`python tools/validate.py --only san-thread` runs `host-unit`, `host-vdev-unit`, `host-vdev-models` and
`host-concurrency` with the [thread sanitizer](#sanitizers-githubworkflowssanitizersyml).

### Loop-affinity checks

<a id="loop-affinity-checks"></a>

Bench builds record each loop's initial and first pinned post-callback affinity
and CPU in fixed internal storage and return them in `GetTaskStats`
(`cli task-stats`; -1 means no affinity). Normal builds omit the bench affinity
fields.

- `firmware/test/uart_comm/smoke_safety_firmware.py --any-core` checks automatic
  initial placement and restores the original placement.
- `host/test/loop_affinity_smoke.py --cli <cli> --endpoint serial://COM3` checks
  discovered choices, the Any-core default, pending edits, persistence and
  ticking mocks, then restores a clean loops-only layout. `--stacks` adds stacks
  above 1 KiB via `cli task-stats`; `--bench` (needs `--stacks`) also requires
  initial no-affinity and post-tick FPU pinning. Restore normal afterward.
- Without serial options the workflow runs on vdev in host integration.
- Native loop tests cover requested affinity, saved 0/1 values, missing params,
  invalid choices, DISCARD/REVERT and safe-mode edits.

## Guarded bench builds

Use `python tools/bench_fw.py <mode>` rather than editing the normal sdkconfig.
Read the [bench ports and traps](bench.md) and check the
[board state](bench.md#board-state) before a run.

- The helper exports IDF. The ESP32-S3 flashing modes default to `--port auto`.
- `--dry-run` after a subcommand prints its commands without exporting IDF,
  building or flashing.
- Logs are in `build/bench_fw/<mode>-<image>.log` (`<mode>.log` for `hil-app`,
  `h723`, `f411` and `fixture`).

**ESP32-S3.** `bench`, `normal`, `debug` and `ota-image` take
`--image generic|r8-xip|r2-xip` (default `r8-xip`, the bench board's N16R8).

- Each builds `sdkconfig.defaults`, the image's fragment and the mode's overlay in
  its own directory inside `firmware/targets/esp32s3/`: the generic image keeps
  the mode's directory below, an XiP image adds its name (`build_r8-xip/` for
  normal, `build_bench_r8-xip/`, `build_debug_r8-xip/`, `build_ota_r8-xip/`).
- Before flashing, each checks the image's settings with `tools/s3_images.py`:
  the 4 MB flash setting, the optimisation level (`-Os`, `-Og` for `debug`), XiP
  with instruction fetch and rodata relocation on
  exactly for the XiP images, and the PSRAM mode. All also verify rollback and
  the custom dual-slot partition layout.
- NVS stays at 0x9000/0x6000. Never erase flash as an update step.
- **Always restore `normal`** after bench or debug checks and verify the board
  refuses bench commands.

| Mode | Purpose |
|---|---|
| `bench` | Builds and flashes the image plus `sdkconfig.bench` in isolated `build_bench/` (generic) or `build_bench_<image>/`; enables BenchCrash and BenchStall |
| `normal` | Reconfigures, builds and flashes the image in `build/` (generic, with the repo's `sdkconfig`) or `build_<image>/`, and refuses to flash if bench is on or the image's settings are off |
| `debug` | Builds and flashes the image plus `sdkconfig.debug` in isolated `build_debug/` or `build_debug_<image>/` for [JTAG debugging](#jtag-debugging-toolsjtagpy): both hardware watchpoints free, heap poisoning and a compiler stack guard on |
| `ota-image` | Builds a distinct candidate of the image in `build_ota/` or `build_ota_<image>/`, verifies bench off and the image's settings, and never flashes. Upload its `drivelink_v2.bin` (the path is printed) through the CLI OTA workflow |
| `hil-app` | Builds the isolated UART test app for the [HIL runner](bench.md#hil-runner-and-recovery) |

XiP measurements are in
[the F7b record](https://github.com/drivelinkorg/drivelink_v2/blob/5027f7ab079f423ec29ab62528ca7dd3919473c8/plans/archive/f7b-implementation.md).
OTA commands and recovery are in [host/README.md](../host/README.md#ota) and
[the OTA spec](protocol/ota.md).

**`h723`** builds `firmware/targets/stm32h723/` and flashes
`drivelink_h723_loader.bin` and `drivelink_h723_app.bin` over ROM USB DFU (`USB1`
by default) at the addresses from `memory_map.json`, under a separate
`bench-h723.lock`.

- Options: `--no-build`, `--loader-only`, `--app-only`, `--erase` (the target
  slot's sectors), `--erase-all`, `--start` (default) or `--no-start`,
  `--read-option-bytes`, `--startup-test`.
- `--via-port COMx` updates the running board on its CDC port: with `--app-only`
  over OTA when its app takes it (`--dfu` never uses OTA), otherwise by rebooting
  it into ROM DFU and flashing the DFU device whose serial matches its UID.
- Before an app-only DFU write it reads the loader descriptor and refuses a
  loader older than the app's boot ABI
  ([pairing](../firmware/targets/stm32h723/README.md#loader-and-app-pairing)).

**`f411`** builds `aux_controller/targets/stm32f411/` and, over
[ST-Link](bench.md#st-link) or with `--dfu` over ROM USB DFU, writes the bootloader of the image's bus, the
app and then the installed-image record that names it, and starts the bootloader.
The addresses come from its `memory_map.json`
([F411 bench](bench.md#stm32f411-aux-black-pill)).

- Options: `--no-build`, `--image spi|i2c|i2c_100khz` (default `spi`),
  `--no-record` (bootloader and app only: the bootloader holds), `--erase-bootloader`
  (nothing else, for the recovery case), `--app-only`
  (keeps the bootloader and the record).
- Over ST-Link it writes only to the chip whose unique ID the inventory's F411 entry
  names, under the locks of both STM32 boards while it searches.
- With `--dfu` it picks the DFU device by serial (`--serial`, or the inventory's F411 entry),
  refuses one an H723 entry's UID gives, and connects first to read the chip's
  device ID: anything but `0x431` (STM32F411) is refused before a write.
- `--startup-test hang` builds and flashes the IWDG test image from
  `build/startup-hang/`; with `--image i2c`, the one with the I2C bootloader from
  `build/startup-hang-i2c/`.

**`fixture`** builds `fixture/` and flashes the RP2350 HIL fixture with
`picotool`; `--serial` (the 16-hex PICOBOOT serial) is required for flashing and
`--build-only` skips it ([fixture bench](bench.md)).

## JTAG debugging (`tools/jtag.py`)

OpenOCD and GDB over the ESP32-S3's built-in USB-JTAG on the native USB port (the
firmware console is disabled). The protocol UART stays free. Read the rules and
traps in [bench.md](bench.md#jtag) first. Setup, once:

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
| `info` | The running firmware and the ELF that matches it |
| `bt`, `tasks` | Every task's backtrace; or priority, core, smallest free stack and position |
| `print EXPR...` | GDB expressions. An assignment or a function call changes the board |
| `break LOC`, `watch EXPR` | Stop, dump backtrace, arguments and locals, run on. `--count` stops, `--timeout` seconds, `--dump EXPR` extra values |
| `server`, `stop` | Keep OpenOCD running for GDB or VS Code (GDB port 23333); end it |
| `gdb` | Interactive GDB, on a running server or its own |
| `decode [FILE]` | Source lines for a panic backtrace or `crash-record` addresses, of an H723 too. Needs no board |

- **The ELF must match.** The tool reads the ELF SHA-256 from the running app and
  searches `firmware/targets/esp32s3/build*` and the older `firmware/build*` in
  every worktree. No match is refused (exit 2); `--elf FILE --allow-mismatch`
  overrides. `decode` does the same with the full SHA-256 in a
  `drivelink-cli --json crash-record` response or the SHA prefix in a panic log;
  for an H723 record it searches `firmware/targets/stm32h723/build*`. A released
  image has no local ELF: build and flash it.
- **Normal or debug build.** Debug the normal firmware by default: it is the code
  that ships. It is `-Os` with symbols, so stepping can jump between lines and
  some locals read as optimized out, and its stack watchpoint uses one of the two
  hardware watchpoints. `bench_fw.py debug` builds at `-Og`, frees that watchpoint
  and adds heap and stack checks.
- **Hardware breakpoints only**, two per core: a session never writes flash.
- **Every session ends with the board running**, also after an error, a timeout,
  Ctrl+C or a killed OpenOCD. The log is `build/jtag/openocd.log`.
- **VS Code** (C/C++ extension): "JTAG: start server and attach" starts the
  server, attaches and stops the server afterwards. "JTAG: attach to a running
  server" uses one you started. Run `python tools/doctor.py --write-jtag` once to
  write `drivelink.jtagGdb` into `.vscode/settings.json` for
  `.vscode/launch.json`. The ESP-IDF extension's own debugger bypasses the ELF
  check and `tools/jtag/openocd.cfg`; don't use it.
- `validate.py` never runs the tool; `gen` runs its tests.

## Serial adapter in WSL (`tools/wsl_serial.py`)

`drivelink-agent` is Linux only, so hardware tests lend the board's CH343
(1a86:55d3) to WSL through usbipd-win. Setup, once:

- In an admin shell, `usbipd bind --busid <id>`
  (`python tools/wsl_serial.py status` shows the id).
- In WSL, add your user to `dialout` (`sudo usermod -aG dialout $USER`); without
  it the tty refuses to open: "Permission denied".

| Subcommand | Purpose |
|---|---|
| `status [--json]` | Matching adapters: busid, state (not connected, not shared, shared on Windows, attached to WSL) and the WSL tty. Exit 3 if none is plugged in |
| `attach` | Refuses (exit 2) when the adapter is missing, ambiguous without `--busid`, or not bound; else attaches and prints the Linux tty |
| `detach` | Detaches and waits until Windows has it back; a no-op when it is not attached |
| `run [--] CMD...` | Attaches, runs `CMD` with `DRIVELINK_WSL_TTY` set (passed into `wsl.exe` through `WSLENV`), then always detaches, also on Ctrl+C or when `CMD` fails. Returns `CMD`'s exit code, or 4 if the detach failed |

- Options (before `CMD`): `--busid`, `--vid-pid`, `--distro`, `--timeout`,
  `--usbipd`, and `--dry-run`, which prints the commands that would change
  anything and runs none.
- Give the board back with `detach` before flashing or using the host on Windows.
- The tool never binds and needs no admin. `validate.py` never runs it.
