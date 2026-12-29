# SIM3 — Dependable tests, easier use

[Roadmap](roadmap.md#sim3--dependable-tests-easier-use) · Decisions D-46, D-55 to D-58 ·
Findings SF-09 and SF-11 to SF-13 of the [audit](audit-simulation.md#findings).

**Two parts.** Part 1 is the code, in a cloud session. Part 2 runs on the user's Windows PC with `/bench-run`.
No board takes part in either, and no file under `firmware/components/`, `firmware/targets/` or `firmware/platforms/` changes.

**Size:** about 900 lines (*estimate*), one PR.

## What PR #548 already did

| Point of the scope | State |
|---|---|
| Four load-sensitive native cases | They retry a withdrawn request. On Windows under load each ran 60 to 108 times without a failure |
| Stall sweep of the MPU6050 | All combinations still run on each PR, in the same case. No nightly run is needed |
| Refused scenarios | `REFUSED <sequence> <action>: <reason>`. `Vdev.scenario()` raises on it, with tests |
| Time of the native suite in CI | 166.3 s before ([job](https://github.com/drivelinkorg/drivelink_v2/actions/runs/52338354766)), 32.0 s after ([job](https://github.com/drivelinkorg/drivelink_v2/actions/runs/52347901764)), so under half |

Left are the 200 runs, the check with wrong states, and the last point of the scope: `dev.py` and VS Code.

## Steps of Part 1

### 1. vdev writes its answer to a file

- `Server::scenario()` in `host/vdev/src/main.cpp` writes the line that it prints (`SCENARIO ...` or `REFUSED ...`) to
  `<scenario file>.answer` as well, replacing the last one. It writes the file before it prints, as `stats` does. Stdout stays as it is.
- New `host/test/bench/scenario.py`, standard library only, holds the one way to send an action:
  - `publish(path, sequence, action)`: the atomic replace with the retry for Windows. It moves here from `Vdev.scenario()`
    and from `_replace` in `imu_smoke.py`.
  - `send(path, action, timeout=10)`: takes a sequence number from the clock in ms, as `file_scenario` does, always above the last one
    it sent. It publishes, waits for the answer with its own number and ignores any other. It raises `ScenarioRefused` with
    vdev's reason, or `ScenarioTimeout` that says no vdev reads this file. In every case it removes the scenario file afterwards, so
    the next vdev on that path doesn't run an old action.
- `file_scenario()` in `imu_smoke.py` uses `send()`: the sleep of 1 s goes, and a refusal fails the check at once.
  `Vdev.scenario()` keeps waiting on stdout.
- **Tests:** `host/test/bench/tests/test_scenario.py` with a thread that plays vdev: accepted, refused, no answer, an old answer in the file, a
  half-written line, the file removed after each. `check_scenarios` in `host/test/integration.py` sends one valid and one unknown action
  with `send()` to the real vdev.
- **Docs:** [vdev README](../../host/vdev/README.md#scenario-controls), [bench helpers](../../host/test/bench/README.md).

### 2. `dev.py vdev` passes its options on (D-55)

- Everything after `dev.py vdev` goes to `drivelink-vdev`, as with `dev.py cli`. `dev.py` keeps no list of vdev's options. `--help` shows vdev's own.
- `dev.py` reads only `--board`, `--state`, `--port`, `--pty` and `--scenario-file`, and fills in what is missing:

| Left out | Default |
|---|---|
| `--state` | `build/dev/vdev/<board>`, with `esp32s3_devkit` when no board is named |
| `--port` | 8765; nothing with `--pty` |
| `--scenario-file` | `scenario` in the state folder |

- It refuses a port that is in use, as today, for the port that will be used. `--port 0` and `--pty` skip that check.
- Before the start it removes a scenario file left over in its default place.
- `--reset` stays `dev.py`'s own: it removes the kept state of `--board`, or of every board without one. With any other option it is refused, so it
  never deletes a folder that the user named. The old `build/dev/vdev-state` goes with a reset of every board.
- `dev.py gui --vdev` keeps its way, on the new default state, and its vdev takes scenarios too.
- **Tests** in `tools/tests/test_dev.py`: the command for each default and each override, an unknown option passed on, port 0, `--pty`, `--reset`
  with and without a board and with a foreign option, the old scenario file removed and one that the user named kept.

### 3. `dev.py scenario` (D-56)

- `dev.py scenario [--board ID | --state DIR | --scenario-file PATH] ACTION [ARGUMENT...]` sends one action to a running vdev through
  `send()`. The action may be one quoted string or several words, and `imu-motion -0.5` works.
- It builds nothing and needs no toolchain. It prints vdev's answer, and for `stats` and `aux-outputs` also the content of the `.stats` file.
- Exit codes: 0 ran, 1 refused or no answer.
- **Tests:** arguments, the path for each option, exit codes, a negative number, the output of `stats`.

### 4. Debug builds and debugger paths

- `dev.py native debug-build` and `aux-native debug-build` build the test programs with `CMAKE_BUILD_TYPE=Debug` in `build/dev/debug/native` and
  `build/dev/debug/aux-native`, through `cmake_native_steps(..., build=...)`. The normal test build has no debug information and stays as it is.
- `doctor.py --write-debug` writes `drivelink.hostGdb` (Qt's MinGW) and `drivelink.nativeGdb` (MSYS2 UCRT64) into `.vscode/settings.json`,
  and keeps every other setting. Each program needs the gdb of its own compiler, whose folder also holds the runtime DLLs.
  - A missing gdb is `missing` with its fix. For UCRT64 that is `pacman -S mingw-w64-ucrt-x86_64-gdb`, which the setup doesn't install.
  - Linux needs no setting: gdb comes from `PATH`, and the command says so.
  - `--for debug` reports both settings as it does `drivelink.jtagGdb`. The two writers share their code with `--write-jtag`.
- **Tests:** `test_dev.py` for the steps, `test_doctor.py` for both systems.

### 5. VS Code (D-57)

| Entry in `launch.json` | Builds first | Asks for |
|---|---|---|
| `vdev: debug` | task `vdev build` | Board |
| `Native test: debug` | task `Native debug build` | Program (`native_tests` first, then the STM32 driver programs and `host_allocation_tests`), name of the case |
| `Aux native test: debug` | task `Aux native debug build` | Name of the case |

- Type `cppdbg` with gdb. Only the `windows` part has `miDebuggerPath` and the `.exe`; Linux takes gdb from `PATH`.
- vdev starts with the defaults of step 2, so `dev.py scenario --board ID` reaches it. The case name goes to doctest as `-tc=*<name>*`.
- A new task `vdev scenario` asks for the action and sends it. The three build tasks and this one go into the table in
  [development.md](../../docs/development.md#vs-code-tasks-toolsdevpy).
- **Tests** in `test_dev.py`: every entry's task exists; the programs equal the `add_test` names of `firmware/test/native/CMakeLists.txt`; the boards equal
  the main boards of `hwcaps`; paths and arguments equal the defaults in `dev.py` and the folders of `CMakePresets.json`; every input is used. `test_jtag.py` checks the JTAG
  entries only, still exactly two.
- **Docs:** a section on debugging vdev and native tests in `docs/development.md`, `--write-debug` where `--write-jtag` is described there and in `docs/setup.md`.
  It says that a stop at a breakpoint makes the loops late, so an armed vdev disarms (SIM5 changes that), and that a name with a comma needs `\,`.

### 6. Proof for the four cases, on Linux

- **200 runs each** under load with the [script](#script-loadedpy) below, on the session's own compiler. Pass: no failure.
- **Wrong states.** For each case one temporary fault in the production code that the case is about, never in the test. The case must fail at the check
  of that state, not at a refused request. Then the fault is taken back; `git diff` shows nothing.

| Case | Fault (or an equal one) |
|---|---|
| `Testgen terminal event cannot be replaced by a concurrent restart` | A start drops or overwrites the terminal event that nobody has read yet |
| `IMU calibration torn and failed SAVE retains a complete generation` | Boot takes the newest generation without checking that it is complete |
| `IMU REVERT restores staged calibration without applying it` | REVERT leaves the staged calibration as it is |
| `IMU calibration actions persist through SAVE and reboot and reject malformed data` | SAVE leaves out the calibration blob |

- The PR lists each fault as a small diff with the line that failed. They may later become entries of the fault catalog (SIM9).

## Gate

`validate.py quick`, the affected CI jobs, no `ci:full`. No CI job is added; the new tests cost a few seconds (named in the PR).

## Review and hand-over

After step 6 and green CI a subagent with a fresh context runs `/review-pr` on the PR (D-58). The session fixes its findings, or says in the PR why one is
wrong, and waits for CI again. Then the PR stays a **draft** with the label `ci:affected`, for Part 2.

## Part 2 (Windows PC, no board, no lock)

- **B0.** `python tools/dev.py vdev --board weact_mini_stm32h723`, and in a second terminal
  `python tools/dev.py cli --endpoint tcp://127.0.0.1:8765 info`,
  `python tools/dev.py scenario --board weact_mini_stm32h723 fault`, the same with `nonsense`, and with `stats`. Pass: `info` names the board, `fault` runs (exit 0), `nonsense` is refused with
  its reason (exit 1), `stats` prints the counters. After Ctrl+C, `scenario fault` reports that no vdev answers, and a new start doesn't run an old action.
- **B1.** `python tools/doctor.py --write-debug`. Pass: both paths written, the user's other settings unchanged.
- **B2.** The user starts each debug entry in VS Code: `vdev: debug` with a breakpoint in `Server::scenario()`, `native_tests` and one STM32 driver
  program with a breakpoint in a case, and the aux entry. Pass: it stops there and shows locals; no DLL is missing; no program is left running.
- **B3.** 200 runs under load: `python tools/devenv.py native -- python <folder>/loaded.py firmware/test/native/build/ucrt64/native_tests.exe`, after
  `python tools/dev.py native test`. About 5 minutes (*estimate* from #548), with no other heavy program. Pass: exit code 0.

## Exit criteria

- The four cases passed 200 loaded runs each on Linux and on Windows, and each failed with its planted fault.
- The PR names the suite's times before and after, and where the sweep's combinations run.
- Tests show a refused scenario through `Vdev.scenario()`, `send()` and `dev.py scenario`.
- Each option of the vdev README reaches vdev through `dev.py vdev`.
- Both debug builds work on Linux in the session, and B0 to B3 passed.
- No firmware source changed, no assertion got weaker.

## Script `loaded.py`

Keep it outside the repository. It starts 14 busy processes and stops them itself.

```python
import subprocess, sys
program, runs = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 200
CASES = ['Testgen terminal event cannot be replaced*', 'IMU calibration torn and failed SAVE*',
         'IMU REVERT restores staged calibration*', 'IMU calibration actions persist through SAVE*']
load = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(14)]
good = True
try:
    for case in CASES:
        failed = retried = 0
        for _ in range(runs):
            result = subprocess.run([program, f'-tc={case}'], capture_output=True, text=True, errors='replace')
            assert '1 passed' in result.stdout or '1 failed' in result.stdout, result.stdout
            retried += 'withdrawn, repeated' in result.stdout
            if result.returncode:
                failed += 1
                print(result.stdout)
        good &= not failed
        print(f'{"FAIL" if failed else "PASS"} {case} {failed} of {runs} runs failed, {retried} needed a retry', flush=True)
finally:
    for process in load:
        process.kill()
sys.exit(not good)
```
