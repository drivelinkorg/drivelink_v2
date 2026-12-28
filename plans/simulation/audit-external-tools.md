# External tools audit: emulators, host builds, models and other projects

Evidence of [SIM1c](phase-sim1c.md) for the [report](roadmap.md#sim1d--audit-report) of SIM1d. Images
come from `main` at `b1fb0781`, built at `028d0386`, which adds plans only. Trials and web sources are
of 2026-12-28. The trials ran without a board, and their code isn't kept (D-7).

Labels: **verified** (run or read in the source here), **documentation-only**, **inferred**,
**hypothesis**, **estimate**. In the trial tables everything is verified unless marked. Options and
recommendations for the project are SIM1d's. The verdicts here are about the tools (D-22).

## Short answer

- **The real S3 image runs in Espressif's QEMU without a change,** at real-time speed. Our own smoke
  tests for settings, capture, OTA with rollback, and the crash loop into safe mode pass against it.
- **The real H723 loader and app run in Renode, but only after work on the emulator.** Stock Renode
  lacks the H723 and its OCTOSPI and has errors in clocks, USB and more. With throwaway models
  the loader installs an update, rolls it back, and recovers from an app that crashes or hangs.
- **The real F411 bootloader and app run in Renode, and the wired pair of H723 and F411 links up.** A motor
  command reaches the F411's timer, and pulling the emulated cable disarms the H723 and stops the output.
- **Emulation notices faults only in what its models know.** Of eight planted driver faults, three were
  noticed. Baud rate, cache attributes, DMA channel, one clock enable and the S3's task watchdog weren't.
- **Neither emulator can judge timing, signals or analog behavior.** Both can repeat a run exactly.
- No tool covers all three families of D-12. The STM32G474 needs work in Renode, where ArduPilot has a start, the ESP32-C6 has a
  machine in Espressif's QEMU, and the RP2350 only has a small community emulator.

## Verdicts

| Candidate | Purpose | Verdict | Reason |
|---|---|---|---|
| **Espressif's QEMU** (`esp-develop-9.2.2-20261109`) | S3 image | **Adopt** | Gain shown on the release image with existing tests, no changes needed, a 16 MB download, 6 s to 2 min per test. Not for SPI, I2C, PWM, PCNT, the task watchdog or timing |
| **Renode** (1.17.1) | H723, F411 and the pair | **Consider** | The largest gain of all candidates, also shown on real images. The cost is the open point: about 660 own or changed lines for this trial, half of them for USB, in copies that must follow each Renode release and be checked against the boards |
| Renode, ArduPilot's build | Faster Renode | **Reject** | Speed isn't our limit, its USB interface is older and refused our models, and it is a third party's development build. Its list of Renode bugs is worth reading |
| QEMU (upstream) | STM32 | **Reject** | No H7, G4, F411, S3 or RP2350 machine. Its STM32 machines lack DMA, USB, flash and watchdog (documentation-only) |
| ESP-IDF Linux target | S3 platform code on the PC | **Reject** | Preview state; drivers are mocks, critical sections are mutexes. QEMU runs the real drivers |
| Zephyr `native_sim`, bus emulators | Whole firmware on the PC | **Reject** | Needs Zephyr as the OS. The idea of simulated time that stands still while code runs is useful for vdev |
| FreeRTOS POSIX port | FreeRTOS backends on the PC | **Consider** | Could run our FreeRTOS backends, which no software test compiles today (SF-01, SF-02). Threads and signals give no exact order. Not tried |
| CMock | Mocked drivers | **Reject** | Our fakes and register shims do the same, and SIM1b shows that calls alone miss rules of the hardware |
| FMI, OpenModelica | Plant models | **Reject** | A tool chain and exchange format for plants of a few equations |
| MuJoCo, Gazebo | Robot and contact physics | **Reject** | No contact or multi-body question in our tests |
| A small motor model in C++, as in moteus or VESC | Plant | **Consider** | The same kind as `aux_plant`; useful for closed loops with current. The model is ours to write, so no tool to adopt |
| rp2350js | RP2350 image | **Consider** | Runs USB, PIO, DMA and flash images (documentation-only). One small project with 9 stars, not tried, and no RP2350 firmware of ours but the fixture |
| Renode_RP2040 | RP2040 image | **Reject** | RP2040 only |
| Fuzzware, HALucinator, icicle-emu, Unicorn, nviennot's stm32-emulator | Firmware fuzzing, CPU emulation | **Reject** | They replace or guess peripherals to find crashes, and don't answer whether a driver is right. The last push of two of them was in 2021 and 2022 |
| Verilator with Renode, cocotb | Peripherals from hardware sources | **Reject** | Needs the chip's hardware source code, which ST and Espressif don't publish |
| rr, thread sanitizer | Repeatable or checked thread runs | **Reject** here | The sanitizers belong to [static_analysis](../static_analysis/). rr is Linux-only and records a run; it doesn't choose an order |
| Wokwi CI, LabWired | Hosted or partly closed simulators | **Reject** | Break D-9 |

"Consider" for Renode would become "adopt" with an owner for the models, a check of each model
against a board, and a first use whose value covers the upkeep. SIM1d weighs that.

### Licence, activity and cost

| Tool | Licence | Last push or release | Use in CI | Download |
|---|---|---|---|---|
| Espressif's QEMU | GPL-2.0 | Release 2026-11-09 | Linux and Windows binaries; runs without a display | 16 MB (Xtensa) |
| Renode | MIT | 1.17.1 of 2026-11-23, push 2026-12-28 | Portable Linux build | 73 MB, 204 MB unpacked |
| ArduPilot's tools for Renode | GPL-3.0, with MIT and LGPL parts | 83 commits, 2026-09-02 to 2026-12-22 | Runs on its PRs | Own server |
| rp2350js | MIT | 2026-12-28 | Node.js | Not tried |
| Zephyr | Apache-2.0 | 2026-12-27 | Yes | – |
| Fuzzware / HALucinator / stm32-emulator | Apache-2.0 / GPL / GPL-3.0 | 2026-06-27 / 2021-10-06 / 2022-09-12 | Not judged | – |
| FMI / OpenModelica / MuJoCo | BSD style / OSMC-PL / Apache-2.0 | FMI 3.0.2 of 2024-11, MuJoCo 4.2.0 of 2026-12-16 | Yes | – |

We would run QEMU and Renode as programs and not ship them, so their licences put no condition on our
code (inferred). Code copied from ArduPilot's models would come under its GPL-3.0.

### Fit for each controller family (D-12)

On the examples of [SIM1b](audit-simulation.md#extension-on-paper). "Good" means that a machine exists with most of what our
image needs to boot and talk; "work" that the family's core exists and models must be written; "none"
that the core or chip is missing.

| Candidate | STM32G474 | ESP32-C6 | RP2350 | Any other family |
|---|---|---|---|---|
| Espressif's QEMU | none | **good:** UART, flash, DMA, GPIO and timer models in the source; no I2C, PWM or PCNT model seen | none | Other Espressif chips |
| Renode 1.17.1 | **work:** no G4 platform file; F4 and H7 models as a start | **none** for a boot: some Espressif groundwork in the changelog | **none** in the release | Broadest: many Arm and RISC-V parts, each with gaps |
| ArduPilot's build and files | **good** for its own firmware: a G474 platform file, on which one of its images boots (documentation-only). GPL-3.0 | none | none | STM32: F1, F3, F4, F7, G4, H7, L4 |
| Upstream QEMU | none | none | none | Few boards |
| rp2350js | none | none | **good** (documentation-only) | none |
| ESP-IDF Linux target | none | good for portable parts | none | none |
| FreeRTOS POSIX port, small motor model, FMI, MuJoCo, CMock, sanitizers | Independent of the family | same | same | same |
| Zephyr | A board folder exists; `native_sim` needs Zephyr as the OS | same | same | same |
| Fuzzware, HALucinator, Unicorn, icicle-emu, stm32-emulator | Core only | none or core only | Core only | Core only |
| Renode_RP2040 | none | none | none | RP2040 only |
| rr, Verilator, cocotb | No difference between families | same | same | same |

A second emulator is needed as soon as both an Espressif and an STM32 part are to be covered (inferred).

### Effort for a missing peripheral

| Tool | How | Seen here |
|---|---|---|
| Renode | One C# file, compiled when the script loads it; no build of Renode | OCTOSPI with a NOR behind it: 89 lines. SPI slave with DMA and the cable: 63 lines. Fix of the DMA model: 7 lines. Clocks: 49 lines. USB device: up to 344 lines, some of them only moved. About 20 s of the pair's start go into loading and compiling |
| Espressif's QEMU | A C device in the QEMU source and an own build | Not tried. More effort than in Renode (estimate), and an own build to maintain |

## Trials

### Set-up

- PC: Ryzen 7 8845HS, Windows 11, WSL Ubuntu 26.04. Each run in a fresh `ubuntu:24.04` container with
  `--network none`, no device, no capabilities, 4 CPUs, 3 GB.
- The host side is our Linux `drivelink-cli` and the unchanged Python smoke tests from `host/test`.
- Archives (SHA-256):

| File | Checksum |
|---|---|
| Espressif QEMU, xtensa, `esp_develop_9.2.2_20261109`, Linux | `fbc3bffa9fa71192847969a627a584aabe2e86d85bed4902a096ff06c2b8a815` |
| Renode 1.17.1 Linux portable (build `e91f8232b`) | `ac94177678f0ad8f76f0a95bb1b8ad666b448d9a71545b1a06c80b3a847f8d9c` |
| ArduPilot's Renode, 1.16.1+20261016gitfbea4f40f | `8bd644bb5b55d1a77912f99cb4dd7311a01f0ff85436657f44b2832fc604e5fb` |

### T-1: S3 in Espressif's QEMU

**Question:** does the unmodified release image answer our CLI over UART0? **Yes.**

```
qemu-system-xtensa -display none -monitor none -machine esp32s3 -m 8M \
  -global driver=ssi_psram,property=is_octal,value=true \
  -drive file=flash.bin,if=mtd,format=raw -serial tcp:127.0.0.1:5555,server,nowait
drivelink-cli --endpoint tcp://127.0.0.1:5555 info
```

`flash.bin` is the 4 MB image merged from the release build. `-serial pty` serves the tests that open a port.

| Check | Outcome | Time |
|---|---|---|
| Boot to the first answer | Works, device time about 1.1 s | – |
| `hardware_smoke.py`: descriptors, typed values, SAVE, reboot, reload | Pass | 62 s |
| `capture_smoke.py --expect-psram` | Pass | 23 s |
| `ota_smoke.py`: interrupted upload, wrong board, bad hash, confirm, rollback, restore | Pass | 118 s |
| `smoke_core_firmware.py --safe-mode` on the bench image: three crash resets, safe mode, recovery (S3-23) | Pass | 6 s |
| `motor_smoke.py` | **Fail:** its commands come 1.74 s apart, later than the 1 s command watchdog, so the device disarms as designed. The velocity loop had reached its target | – |
| Without PSRAM (no `-m`, no property) | Boots and answers. Other PSRAM types weren't tried | – |
| Task watchdog after the loop stops feeding it | **Doesn't fire** (probe P-7) | – |

- **Speed:** real time; 3.0 s of device time in 3.0 s. A CLI command takes longer than with vdev: `info`
  64 ms against 6 to 8 ms. The cause wasn't looked for.
- **Timing isn't usable.** The 1 kHz loop counted 81 overruns in 13 s on an idle PC.
- **Two runs:** the bytes that two plain boots send differ after 237. With `-icount
  shift=3,sleep=off` (time counts instructions) two boots sent the same 8,459 bytes, and the loop had 1 overrun.
- **Stack marks come close to the board's** (S3-19), free bytes, against
  [the baseline](../../host/test/hil/stack_baseline.json). The load differs from that of the test:

| Task | `diag` | `link_rx` | `link_tx` | `timer` | `core_loop_0` | `core_loop_1` | `main` | `core_cfg` |
|---|---|---|---|---|---|---|---|---|
| QEMU | 1,152 | 2,908 | 2,952 | 3,272 | 3,244 | 3,152 | 3,688 | 3,468 |
| Board | 1,196 | 3,060 | 3,056 | 3,352 | 3,172 | 3,240 | 3,288 | 3,972 |

- **Missing:** general SPI, I2C, LEDC, USB and the GPIO matrix (documentation-only: Espressif's feature
  table), MCPWM and PCNT (no model in the source), RTC watchdog. The device ID reads as zeros.
  So the S3's outputs, encoders, IMU and aux bus can't be tried in it.

### T-2: H723 in Renode

**Question:** do the unmodified loader and app reach the host over USB or UART? **Yes, over USB, after
changes to the emulator only.**

The platform is Renode's H743 file with changes. What had to be fixed or added, found by booting the image:

| Area | Stock Renode 1.17.1 | Trial fix |
|---|---|---|
| OCTOSPI and the NOR | Missing | New model, 89 lines |
| Clocks (RCC, PWR) | Kernel clock and PLL fields aren't stored, every peripheral clock starts enabled, 8 MHz crystal assumed | Changed copy, reset macro, 25 MHz |
| USB device | No "setup done" or "out complete" entries, missing registers, packets of any length, no re-enumeration, a buffer without a lock | Changed copies of two files |
| MPU | Its rules also hit the core's private registers | Write hook on one register |
| GPIO, SPI2, TIM5 | Reset values, the interrupt or the frequency missing | Platform file |

| Check | Outcome | Time |
|---|---|---|
| Loader starts the app; CLI over emulated USB | Works | – |
| `hardware_smoke.py`, through a wrapper with a 12 s request timeout and waits after a reboot | Pass | 19 s |
| OTA: upload, install by the loader from NOR into internal flash, boot unconfirmed, reboot, rollback | Pass | 31 s |
| Update to an app that crashes at start (`DRIVELINK_H723_BENCH_STARTUP=fault`) | The loader puts the old app back | 28 s |
| Update to an app that hangs at start (`hang`) | The independent watchdog resets it, and the loader puts the old app back | 19 s |
| `ota_smoke.py` | **First half passed,** then the reconnect failed on an early USB model. Not repeated with the later one | – |
| `motor_smoke.py` | **Fail** on its averaging by PC time, with the crystal still wrong; reached 1.963 of 2. Not repeated | – |

- **Speed:** about 1.3 times real time with one CLI connected. Every instruction is emulated, because our
  idle task never sleeps.
- **Two runs:** in 50 ms after 3 s of emulated time, two separate runs made the same 3,215 register
  accesses with the same values, after the same number of instructions.
- **Stack marks** (H7-03) against [the baseline](../../host/test/hil/stack_baseline_h723.json): `timer` 2,780
  and 2,780, `watchdog` 2,712 and 2,704, `diag` 1,876 and 1,940, `core_cfg` 3,856 and 4,456.
- **Limits:** no caches; flash programming takes no realistic time; step sizes above the default break USB.
- **ArduPilot's build** couldn't compile the USB models, whose interface changed since 1.16. Its speed
  on our image is therefore unknown.

### T-3: F411, then H723 and F411 as a wired pair

**Question:** does the aux boot, and does the link come up? **Yes to both.**

- **F411 alone:** the unmodified SPI bootloader boots, checks the image record and starts the app. The app
  needed a USB block, an ADC flag and the right timer clocks in the platform file. Stock Renode's F4
  file downloads a register list from the vendor's server at start; that line has to go.
- **Pair:** both controllers in one emulation, in fixed order, in steps of 100 µs. A 63-line
  model joins the H723's SPI2 to the F411's SPI slave and can cut the cable.

| Check | Outcome |
|---|---|
| Link with a 1 kHz loop | Cyclic. 2,751 good exchanges, 1 lost |
| ARM, then duty 0.25 through an `aux.motor` | TIM3 on the F411 shows compare 960 of 3,839, which is 25 % |
| Cable cut while driving | Compare value 0. The H723 disarms with a fault and refuses to arm |
| Cable back | The link recovers, the fault can be acknowledged, and arming works |

- **An emulator bug looked like ours at first.** The link broke after about 100 exchanges, because
  Renode's DMA model keeps its position when a transfer stops early, and then writes beyond the buffer.
  With the position reset the link stays up. ArduPilot documents the same bug. A wrong model costs time
  before it saves any.
- **Speed:** 1.9 s for each emulated second, plus about 20 s to start.
- **Two runs** of 5 s executed the same number of instructions on both controllers.
- **Not tried:** I2C aux, F411 recovery and update, corrupted frames, the S3 as main (QEMU has no SPI).

### T-4: Fault probes

One-line faults in production code, built, run and reverted. **They show what emulation notices and
aren't the proof of D-5.** The unchanged images passed the same checks.

| Probe | Fault | Platform | Noticed? | Why |
|---|---|---|---|---|
| P-1 | TIM5 clock never enabled | H723 | **Yes:** never answers | Only since the trial's reset macro turns the clocks off. Stock Renode starts them enabled (inferred) |
| P-2 | TIM5 prescaler doubled | H723 | **Yes:** repeated watchdog resets | The timer model follows its prescaler |
| P-3 | Watchdog never fed | H723 | **Yes:** 5 watchdog resets | The IWDG model works |
| P-4 | DMA memory made cacheable | H723 | No | No cache model |
| P-5 | Wrong DMA channel for SPI2 | F411 | No | The channel field isn't checked |
| P-6 | Wrong clock enabled instead of SYSCFG | F411 | No | The F4 model doesn't gate clocks |
| P-7 | Real-time loop never feeds the task watchdog | S3 | No | The firmware stops feeding the timer (0 feeds in 25 s, 91 without the fault), but QEMU's watchdog never fires |
| P-8 | Baud rate divided by 3 | S3 | No | The serial line of QEMU has no bit rate |

P-7 is a gap of the tested release and of today's source, whose watchdog model is the same file. Its
cause wasn't found.

## What this means for SIM1a's open classes

[SIM1a](audit-hardware-tests.md) left five classes and four past defects to this phase. The class stays SIM1d's to change.

| Item | Result |
|---|---|
| S3-23, crash loop into safe mode | The existing test passes on the bench image in QEMU |
| S3-19, H7-03, stack floor | Marks can be read from the real images. The tightest task is 44 B (S3) and 64 B (H723) off the board. `core_cfg` is off by 504 and 600 B, so a floor needs a margin or the same load |
| AX-16, F411 bootloader handoff | Runs with the real images over SPI. ROM, update and recovery weren't tried |
| `s3-r2-and-no-psram` | The image boots without PSRAM. Quad PSRAM wasn't tried |
| HD-06, HD-22, small stacks | In reach through stack marks (inferred) |
| HD-21, vector table overwritten | In reach: Renode uses the vector table register (inferred, not injected) |
| HD-23, task pinned to a stalled core | Possible: QEMU runs both cores with ESP-IDF's scheduler (hypothesis) |

## How other projects reduce hardware testing

Primary sources, read on 2026-12-28.

| Project | What it does | Note for us |
|---|---|---|
| [ArduPilot](https://github.com/ArduPilot/ardupilot/tree/master/Tools/renode) | Runs unmodified STM32 images in Renode, also a main and an IO controller as a pair; a PR job flies a mission. Watchdog, lockup and crash-dump tests | Closest to T-2 and T-3. Needed its own models for clocks, USB, DMA, I2C, timers and more. The last four successful runs on `master` took 41 min to 4.5 h, wait included. Stock Renode was 33.6 times slower than real time on its benchmark, 5.1 times with its patches |
| [PX4](https://github.com/PX4/PX4-Autopilot/blob/main/.github/workflows/sitl_tests.yml) | Builds the flight code for the PC, in step with a simulator, with address, thread and undefined-behavior sanitizers. Hardware in the loop is a separate, manual mode | Tests above the drivers |
| [Zephyr](https://docs.zephyrproject.org/latest/boards/native/native_sim/doc/index.html) | `native_sim`, emulated I2C and SPI parts behind the real drivers, BabbleSim for radio | Its documentation says it can't find races between hardware and software or missed deadlines |
| [Chrome OS EC](https://chromium.googlesource.com/chromiumos/platform/ec/+/HEAD/docs/unit_tests.md) | Unit tests on a `host` board and on `native_sim` | No emulator in the two documents read |
| [moteus](https://github.com/mjbots/moteus/tree/main/fw/test) | The real servo control class against a simulated motor | The pattern for closed loops with current |
| [VESC](https://github.com/vedderb/bldc/blob/master/motor/virtual_motor.c) | A virtual motor inside the firmware, on the target | Needs a board |
| [Betaflight](https://github.com/betaflight/betaflight/blob/master/.github/workflows/ci.yml) | Unit tests and a build for the PC in CI | – |
| [Crazyflie](https://github.com/bitcraze/crazyflie-firmware) | Builds and unit tests in CI; no Renode in its workflow. Two outside projects run it in Renode | – |
| [rusEFI](https://github.com/rusefi/rusefi/blob/master/.github/workflows/hardware-ci.yaml) | PC simulator and unit tests, plus jobs on real boards | Keeps boards for what is left |

The pattern (inferred): most projects move logic to the PC and keep boards for drivers. Of these nine, only
ArduPilot runs real images in an emulator as a regular job, and it pays with a set of models of its own.

## Findings for SIM1d

### Verified

| Id | Finding | Effect |
|---|---|---|
| XT-01 | The unmodified S3 release image passes four of our smoke tests in QEMU | Runs the ESP-IDF sources that no software test compiles today: boot, UART, flash, OTA, crash and reset |
| XT-02 | The unmodified H723 and F411 images run in Renode, alone and as a pair | Loader, OTA install, watchdog, SPI slave, link task and disarm on link loss become testable in software |
| XT-03 | Both emulators repeat a run exactly, QEMU only with its instruction clock | Failures can be replayed, unlike with vdev |
| XT-04 | Five of eight planted driver faults passed unnoticed | A pass in emulation proves a driver only as far as the model checks it. D-5's fault proof is needed case by case |
| XT-05 | Two of the unnoticed faults hit the most tempting uses: the S3's task watchdog, and DMA and cache set-up on the STM32 | These stay bench cases with the tools as they are |
| XT-06 | Stock Renode needed fixes in clocks, USB, DMA, MPU and pins before our images ran | The upkeep is ours. Models need tests of their own |
| XT-07 | Tests that measure in PC time fail in both emulators (`motor_smoke.py`), and the CLI's 1.5 s request timeout is tight for a SAVE in Renode | Tests need device time, or a mode for slow targets |

### Limits and assumptions

- Three platforms and one version of each tool. `ota_smoke.py` didn't run to its end on the H723.
- Not covered by any tool here: signal quality, real flash wear and power loss, ROM bootloaders, PC
  drivers, analog values, exact timing.
- The CI time of an emulator job is an **estimate**: 1 to 3 min for the S3 tests above, 2 to 4 min for a
  Renode job with one or two scenarios, plus the firmware build. Within D-10 only beside other jobs.

### Opportunities, without a recommendation

- An S3 job with the existing smoke tests in QEMU needs no change to the firmware and little test code.
- A Renode job for the H723 loader and the H723 and F411 pair would aim at the wired runs that cost the
  most (D-11), and needs the models kept in the repository.
- vdev could use the idea behind both: a clock that only the simulation moves.
