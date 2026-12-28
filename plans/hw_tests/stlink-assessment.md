# ST-Link assessment

The project constraint changed: two ST-Link probes are available, one per STM32
controller. This page lists what the earlier absence shaped, what a probe could
change, and what it must not replace. No decision is made here.

## State today

| Fact | Label | Evidence |
|---|---|---|
| The old rule is still written down: no SWD probe | verified | multi_controller/D-30, D-37, D-39; aux_controller/D-1 |
| ST-Link has been used on both boards since 2026-12-25 | verified | Hardware log rows P5 B2, P5 B4, Q4 B3, X5 B1, X5 B4, Q2b B1, Q2b B3 |
| One committed tool uses it | verified | `Stm32SwdReader`, `host/test/pin_drive_bench.py:160` |
| Everything else was one-off scripts in run folders | verified | `run_aux_swd.py`, `run_aux_boot.py`, `measure_f411_boot_stack.py` under `C:/hil/state/q2b-bench-20261226` |
| The inventory, `bench_fw.py` and `hil.py` don't know the probe | verified | No field, no SWD route |
| The probe is an ST-Link V2 clone, firmware V2J38S7 | verified | Programmer output in the retained reports |
| **Its serial is `000000000001`, a placeholder** | verified | Same outputs; Windows device list |
| This PC has only ever listed one ST-Link | verified | Windows device list, 2026-12-27 |
| The second clone may report the same serial | **hypothesis** | Common with clones; it would make `sn=` selection useless |

The last three matter most. All present code and plans pick a probe by serial
(`--main-stlink-sn`, `--aux-stlink-sn`).

## Reliability seen so far

| Use | Setting | Result |
|---|---|---|
| Register reads, H723 and F411 | Hot-plug, 25 kHz, two equal reads | Works; the code comment says single reads were sometimes shifted by 4 words |
| Attach to the H723 | Hot-plug, 25 kHz | One retained trace: "Unable to get core ID" after 15 s |
| H723 reset | Normal, 4000 kHz | Worked |
| F411 erase, program, verify, reset | Normal and under-reset | Worked in at least two sessions |
| F411 RAM reads | OpenOCD, `stlink.cfg`, `stm32f4x.cfg` | Worked |

- Flash programming with verify worked at full speed while reads needed 25 kHz.
  The cause isn't known: wiring length, the probe, or hot-plug on a running core.
- ST's errata page names under-reset programming as unstable in some
  CubeProgrammer versions and recommends Normal mode
  ([errata](https://wiki.st.com/stm32mcu/wiki/STM32CubeProgrammer_errata_2.22.x)).
- No timing was recorded.

## Hardware needs

| Line | H723 | F411 | Notes |
|---|---|---|---|
| SWDIO, SWCLK | PA13, PA14 | PA13, PA14 | Marked `reserved` in hwcaps on both boards, so no module can take them |
| GND, 3V3 sense | yes | yes | The board stays powered by USB. Don't feed 3.3 V from the probe |
| NRST | Shared with the fixture (`GP22`, open-drain, straight, 4.7–10 kΩ pull-up) | Shared with the main's reset line (H723 PD10, open-drain) | Every driver must be open-drain. Whether the clone's NRST is, and whether it moves when the PC or probe restarts, is **not known** |
| Series resistors, short leads | – | – | Worth trying against the 25 kHz limit |

SWD alone can reset by software request. That is enough for most uses, so NRST
can stay unconnected at first. Without it, a target that disables SWD pins or
sleeps deeply can't be caught; the firmware does neither (**inferred** from the
reserved pins).

## Where it would help

| Area | Today | With ST-Link | Gain |
|---|---|---|---|
| **F411 flashing** | ROM DFU: BOOT0 and NRST by hand; crystal detection can be unreliable; the USB data cable must be in place | Program over SWD at any time | Removes the biggest manual step in aux tests |
| F411 record and bootloader states (`hold`, `recover`) | DFU erase or `--no-record` by hand | Erase one sector over SWD | AX-17 unattended; AX-19 without the cable swap for the *erase* |
| F411 reset | Finger on NRST | Reset by the probe | AX-04, 15, 16 (NRST half), 18 |
| H723 recovery | K1 or BOOT0 when the app is dead and the fixture binding is missing; double NRST with it | Program over SWD in any state | A last resort that always works |
| H723 flashing before tests | OTA 26–37 s, DFU fallback | Direct write | Little. OTA is unattended, and it tests the update path |
| Old loader or other odd images | DFU sequences | Write any sector | `h723-loader-pairing` |
| Startup and self-test results | Count LED blinks | Read the status word in RAM | `selftest` was read this way on 2026-12-26 |
| Registers | Pin drive bench only | Shared reader for tests and failure evidence | Checks for clock, timers, pin drive |
| Stack marks before the app runs | Not possible over the link | Read RAM | Done once for the F411 bootloader |
| Failure evidence | LED, crash record after a reboot | PC, fault registers, RCC reset flags, RAM at the moment of failure | Better diagnosis of a silent board |
| Debugging | S3 only (JTAG tasks) | OpenOCD and GDB on both STM32 | VS Code debug configurations |
| Option bytes, blank-NOR checks | Never written | Possible, still needs approval | `h723-blank-nor-and-iwdg` |

## Where it must not replace the present path

| Keep | Why |
|---|---|
| H723 OTA as the runner's normal flash | It exercises the shipped update path on every run |
| ROM DFU cases for both boards | It is the user's recovery path |
| Fixture NRST in the recovery suite | A real pin reset sets PINRSTF; the loader decides on it (double NRST, multi_controller/D-150). A software reset sets another flag |
| Aux recovery through the main | The feature under test |
| Real power loss | A debugger reset keeps RAM, backup domain and the NOR powered |
| IWDG and stall tests | A halt changes them, see below |
| Tests of timing | A halt stops control; attach only before or after the measured window |
| K1 and BOOT0 as features | Physical inputs |

## How a probe can change the result

- **Halt and the watchdog.** The firmware sets no debug-freeze bits (**verified**:
  no `DBGMCU` reference in `firmware/` or `aux_controller/`). If a tool halts the
  core without setting them, the IWDG resets the board after about 4 s. OpenOCD's
  own target files for both chips set them so the watchdog stops during a halt.
  CubeProgrammer's behavior in each mode is not established.
- **These bits outlive a session** until a power-on reset (**hypothesis**, from the
  usual STM32 behavior). A board that was debugged may then differ from a fresh
  one in sleep and watchdog behavior.
- **Motor outputs hold their last value during a halt.** The JTAG rule applies:
  cut power or disarm first.
- **Hot-plug reads** don't halt, but they use the bus. No effect on timing was
  looked for.
- **Reset flags.** A test that reads the reset cause must know the reset kind.
- **OTA state.** Programming slot content behind the loader's back leaves its NOR
  records stale. A direct write needs the same rule as DFU: the loader adopts the
  app without a rollback only when its record says confirmed.

## Tool choice

| | STM32CubeProgrammer CLI | OpenOCD |
|---|---|---|
| In use | Yes: DFU, SWD reads and writes | Bundled with ESP-IDF; used once for the F411 |
| Flash both chips | Yes | Yes |
| Debug server for VS Code | Through ST's GDB server, a separate tool | Yes, like the S3 setup |
| Many reads in one session | A new process for each batch | Persistent session |
| Watchdog on halt | Not established | Handled in the target file |
| Under reset | Mode `UR`, needs NRST | On the H7, access while reset is held is limited |

The [CLI reference](https://dev.st.com/stm32cube-docs/prog/2.23.0/en/docs/markup/CubeProg_Command_Lines.html)
and the [connection page](https://dev.st.com/stm32cube-docs/prog/2.23.0/en/docs/markup/STLink_Connection_page.html)
describe the modes: hot-plug attaches without reset or halt, and `UR` needs the
probe's NRST wired.

## Approval

A probe can write flash, option bytes, RAM and registers, which is more than any
present tool on the STM32. The JTAG rules in
[bench.md](../../docs/bench.md#jtag) cover the S3 only: attach, halt, read and
resume are free on a bare board; writes, calls and resets ask. No text covers
SWD.

**Direction given** ([user, 2026-12-27](open-questions.md#answered-by-the-user-2026-12-27)):
ST-Link may be used for anything without approval, because no motors are
connected on this bench. This ends when a motor or driver supply is connected.
Whether it includes option bytes is open; their danger is a locked chip, so a
guard against accidental writes stays useful. The written rules need an update.

## Decisions and documents to revisit

Listed, not changed.

| Where | What it says |
|---|---|
| multi_controller/D-30 ([log](../../docs/decisions/multi_controller.md), line 58) | No SWD probe on hand |
| multi_controller/D-37 (line 65) | "No SWD probe is bought for now"; the software loader command itself stays valid |
| multi_controller/D-39 (line 67) | No probe up front; escalation is `debugprobe` on a spare Pico |
| aux_controller/D-1 ([log](../../docs/decisions/aux_controller.md)) | F411 flashed through ROM DFU; no probe |
| aux_controller [`implementation.md:41`](https://github.com/drivelinkorg/drivelink_v2/blob/6625d032aa5c500b94f1121249763a6abaf6dea9/plans/aux_controller/implementation.md), [`phase-9a.md:15`](https://github.com/drivelinkorg/drivelink_v2/blob/6625d032aa5c500b94f1121249763a6abaf6dea9/plans/aux_controller/phase-9a.md) | No logic analyzer or SWD probe |
| [bench.md](../../docs/bench.md) JTAG, H723 and F411 sections | No SWD rules, wiring or route |
| `docs/bench.example.toml`, `inventory.py` | No probe field |
| `plans/hardware-checks/`: `h723-loop-starvation`, `h723-loader-hardware`, `h723-loader-pairing`, `h723-runner-recovery`, `f411-recovery-wired-boot0` | Written for hands and LEDs |
| `fixture/CLAUDE.md:39`, `docs/bench.md:1019` | "Never repurposed as a debugprobe": still right |

## Before relying on it

None needs approval on the motorless bench. None has been done.

1. Connect both probes and record their serials, firmware and USB locations.
2. If the serials match: select by index or USB port, replace or re-serialize one
   probe, or connect one at a time.
3. Measure 20 program-verify-reset cycles per board at 4000, 1800, 950 and
   240 kHz; count failures and time.
4. Repeat register reads at the same speeds and find where the 4-word shift
   starts.
5. Check NRST with the fixture and the main attached, also while the probe
   restarts.
6. Halt each board for 10 s with each tool and read the reset cause afterwards.
