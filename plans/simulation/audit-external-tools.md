# External tools audit: emulators, host builds, models and other projects

Evidence of [SIM1c](phase-sim1c.md) for the [report](roadmap.md#sim1d--audit-report) of SIM1d. Images
come from `main` at `b1fb0781`, built at `028d0386`, which adds plans only. Trials and web sources are
of 2026-12-28. The trials ran without a board, and their code isn't kept (D-7).

Labels: **verified** (run or read in the source here), **documentation-only**, **inferred**,
**hypothesis**, **estimate**. In the trial tables everything is verified unless marked. Options and
recommendations for the project are SIM1d's. The verdicts here are about the tools (D-22).

## Short answer

- **The real S3 image runs in Espressif's QEMU without a change,** at real-time speed. Our own smoke
  tests for settings, capture and OTA with rollback pass on the release image, and the crash loop into
  safe mode passes on the bench image.
- **The real H723 loader and app run in Renode, but only after work on the emulator.** Stock Renode
  lacks the H723 and its OCTOSPI and has errors in clocks, USB and more. With throwaway models
  the loader installs an update, rolls it back, and recovers from an app that crashes or hangs.
- **The real F411 bootloader and app run in Renode, and the wired pair of H723 and F411 links up.** A motor
  command reaches the F411's timer, and pulling the emulated cable disarms the H723 and stops the output.
- **Emulation notices faults only in what its models know.** Of eight planted driver faults, three were
  noticed, one of them only because of a trial fix. Baud rate, cache attributes, DMA channel, one clock
  enable and the S3's task watchdog weren't.
- **No emulator here can judge timing, signals or analog behavior.** Runs without host traffic repeat
  exactly, in QEMU only with its instruction clock.
- **No tool tried here covers all our controllers.** LabWired lists them all, also the three families of
  D-12, but ran only the S3 image, about 16 times slower than the board. Otherwise the STM32G474 needs work in Renode, where
  ArduPilot has a start, the ESP32-C6 has a machine in Espressif's QEMU without an aux bus, and the RP2350
  has a small community emulator.

## Verdicts

| Candidate | Purpose | Verdict | Reason |
|---|---|---|---|
| **Espressif's QEMU** (`esp-develop-9.2.2-20261109`) | S3 image | **Adopt** | Gain shown on the release image with existing tests, no changes needed, a 16 MB download, 6 s to 2 min per test. Not for SPI, I2C, PWM, PCNT, the task watchdog or timing |
| **Renode** (1.17.1) | H723, F411 and the pair | **Consider** | The largest gain of all candidates, also shown on real images. The cost is the open point: about 660 own or changed lines for this trial, half of them for USB, in copies that must follow each Renode release and be checked against the boards |
| Renode, ArduPilot's build | Faster Renode | **Reject** | Speed isn't our limit, its USB interface is older and refused our models, and it is a third party's development build. Its list of Renode bugs is worth reading |
| QEMU (upstream) | STM32 | **Reject** | No H7, G4, F411, S3 or RP2350 machine. Its STM32 machines lack DMA, USB, flash and watchdog (documentation-only) |
| ESP-IDF Linux target | S3 platform code on the PC | **Reject** | Preview state; drivers are mocks, critical sections are mutexes. QEMU runs the real drivers |
| Zephyr `native_sim`, bus emulators | Whole firmware on the PC | **Reject** | Needs Zephyr as the OS. The idea of simulated time that stands still while code runs is useful for vdev |
| FreeRTOS POSIX port | FreeRTOS backends on the PC | **Consider** | Could run our FreeRTOS backends, most of which no software test compiles today ([parity](audit-simulation-parity.md#shared-freertos-backends)). Threads and signals give no exact order. Not tried |
| CMock | Mocked drivers | **Reject** | Our fakes and register shims do the same, and SIM1b shows that calls alone miss rules of the hardware |
| FMI, OpenModelica | Plant models | **Reject** | A tool chain and exchange format for plants of a few equations |
| MuJoCo, Gazebo | Robot and contact physics | **Reject** | No contact or multi-body question in our tests |
| A small motor model in C++, as in moteus or VESC | Plant | **Consider** | The same kind as `aux_plant`; useful for closed loops with current. The model is ours to write, so no tool to adopt |
| rp2350js | RP2350 image | **Consider** | Runs USB, PIO, DMA and flash images (documentation-only). One small project with 9 stars, not tried, and no RP2350 firmware of ours but the fixture |
| Renode_RP2040 | RP2040 image | **Reject** | RP2040 only |
| Fuzzware, HALucinator, icicle-emu, Unicorn, nviennot's stm32-emulator | Firmware fuzzing, CPU emulation | **Reject** | They replace or guess peripherals to find crashes, and don't answer whether a driver is right |
| Verilator with Renode, cocotb | Peripherals from hardware sources | **Reject** | Needs the chip's hardware source code, which ST and Espressif don't publish |
| rr, thread sanitizer | Repeatable or checked thread runs | **Reject** here | The sanitizers belong to [static_analysis](../static_analysis/). rr is Linux-only and records a run; it doesn't choose an order |
| **LabWired** (0.28.0) | All our controllers, by its file list | **Consider** | Boots the S3 from its real ROM to steady status frames, and lists MCPWM, PCNT, I2C and SPI, which QEMU lacks. But 16 times slower than the board, no way found to send the S3 serial input, and neither STM32 image gets far. Started in February 2026, nearly all by one author |
| Wokwi CI | Hosted simulator | **Reject** | Breaks D-9 |

"Consider" for Renode would become "adopt" with an owner for the models, a check of each model
against a board, and a first use whose value covers the upkeep. SIM1d weighs that.

### Licence, activity and cost

| Tool | Licence | Last push or release | Use in CI | Download |
|---|---|---|---|---|
| Espressif's QEMU | GPL-2.0 | Release 2026-11-09 | Linux and Windows binaries; runs without a display | 16 MB (Xtensa) |
| Renode | MIT | 1.17.1 of 2026-11-23, push 2026-12-28 | Portable Linux build | 73 MB, 204 MB unpacked |
| ArduPilot's tools for Renode | GPL-3.0, with MIT and LGPL parts | 83 commits, 2026-09-02 to 2026-12-22 | Runs on its PRs | Own server |
| LabWired | MIT | 0.28.0 of 2026-12-26, push 2026-12-28 | Linux, macOS and Windows binaries, made for CI; ran here offline and without an account | 29 MB (Linux) |
| rp2350js | MIT | 2026-12-28 | Node.js | Not tried |
| Zephyr | Apache-2.0 | 2026-12-27 | Yes | – |
| Fuzzware / HALucinator / stm32-emulator | Apache-2.0 / GPL / GPL-3.0 | 2026-06-27 / 2026-08-19 / 2022-09-12 | Not judged | – |
| FMI / OpenModelica / MuJoCo | BSD style / OSMC-PL / Apache-2.0 | FMI 3.0.2 of 2024-11, MuJoCo 4.2.0 of 2026-12-16 | Yes | – |

Licence and last push of the rest, from the repositories: FreeRTOS with its POSIX port MIT, 2026-12-01.
moteus Apache-2.0, 2026-12-23. VESC GPL-3.0 or later (file headers), 2026-12-27, so its model may be read but not
copied. ESP-IDF Apache-2.0, 2026-12-26. Upstream QEMU GPL-2.0, 2026-12-28. CMock MIT, 2026-12-23. Gazebo
Apache-2.0, 2026-12-27. Renode_RP2040 MIT, 2026-12-05. icicle-emu Apache-2.0, 2026-12-15. Unicorn GPL-2.0,
2026-11-10. Verilator LGPL-3.0, 2026-12-28. cocotb BSD-3-Clause, 2026-12-28. rr MIT style, 2026-12-21.
Wokwi's simulator is a hosted service and wasn't looked at further.

We would run QEMU and Renode as programs and not ship them, so their licences put no condition on our
code (inferred). Code copied from ArduPilot's models would come under its GPL-3.0.

### Fit for each controller family (D-12)

On the examples of [SIM1b](audit-simulation.md#extension-on-paper). "Good" means that a machine exists with most of what our
image needs to boot and talk; "work" that the family's core exists and models must be written; "none"
that the core or chip is missing. "Independent" tools run code on the PC and know no chip.

| Candidate | STM32G474 | ESP32-C6 | RP2350 | Any other family |
|---|---|---|---|---|
| Espressif's QEMU | none | **good** as a main over UART, **work** as an aux: models for UART, flash, DMA, GPIO and timers in the source, none seen for I2C, PWM or PCNT, and no sign of an SPI slave | none | Other Espressif chips |
| Renode 1.17.1 | **work:** no G4 platform file; F4 and H7 models as a start | **none** for a boot: some Espressif groundwork in the changelog | **none** in the release | Broadest: many Arm and RISC-V parts, each with gaps |
| ArduPilot's build and files | **good** for its own firmware: a G474 platform file, on which one of its images boots (documentation-only). GPL-3.0 | none | none | STM32: F1, F3, F4, F7, G4, H7, L4 |
| LabWired | **work:** a chip file with 23 blocks, without SPI2 or USB | **work:** 69 blocks, with I2C, SPI, MCPWM and PCNT | **work:** 29 blocks, with PIO, DMA and USB | Many chip files. All documentation-only: the files for the H723 and F411 exist too, and weren't enough |
| Upstream QEMU | none | none | none | Few boards |
| rp2350js | none | none | **good** (documentation-only) | none |
| ESP-IDF Linux target | none | good for portable parts | none | none |
| FreeRTOS POSIX port, small motor model, FMI, OpenModelica, MuJoCo, Gazebo, CMock, sanitizers, rr | Independent | same | same | same |
| Zephyr `native_sim` and bus emulators | Independent, but needs Zephyr as the OS; a board folder exists for all three | same | same | same |
| Fuzzware, HALucinator, Unicorn, icicle-emu, stm32-emulator | Core only | none or core only | Core only | Core only |
| Renode_RP2040 | none | none | none | RP2040 only |
| Verilator, cocotb | none: no public hardware source for the peripherals (inferred) | none | none | none in reach |
| Wokwi CI | Not rated: excluded by D-9 for every family | same | same | same |

A second emulator is needed as soon as both an Espressif and an STM32 part are to be covered (inferred).

### Effort for a missing peripheral

| Tool | How | Seen here |
|---|---|---|
| Renode | One C# file, compiled when the script loads it; no build of Renode | OCTOSPI with a NOR behind it: 89 lines. SPI slave with DMA and the cable: 63 lines. Fix of the DMA model: 7 lines. Clocks: 49 lines. USB device: up to 344 lines, some of them only moved. About 20 s of the pair's start go into loading and compiling |
| LabWired | A chip file in YAML for known blocks; a new block is Rust code in its source, or a plug-in | Not tried |
| Espressif's QEMU | A C device in the QEMU source and an own build | Not tried. More effort than in Renode (estimate), and an own build to maintain |

## Trials

### Set-up

- PC: Ryzen 7 8845HS, Windows 11, WSL Ubuntu 26.04. Each run in a fresh `ubuntu:24.04` container with
  WSL's `/usr` mounted read-only, `--network none`, no device, no capabilities, 3 to 6 CPUs, 3 or 4 GB.
- The host side is our Linux `drivelink-cli` and the unchanged Python smoke tests from `host/test`. On the
  H723 the tests call the CLI through a wrapper with a longer timeout.
- Speed is given as PC seconds for each emulated second: under 1 is faster than the board.
- Archives (SHA-256):

| File | Checksum |
|---|---|
| Espressif QEMU, xtensa, `esp_develop_9.2.2_20261109`, Linux | `fbc3bffa9fa71192847969a627a584aabe2e86d85bed4902a096ff06c2b8a815` |
| Renode 1.17.1 Linux portable (build `e91f8232b`) | `ac94177678f0ad8f76f0a95bb1b8ad666b448d9a71545b1a06c80b3a847f8d9c` |
| LabWired 0.28.0, Linux x86-64 | `fbf1f096f8419dd45c68a6a112b71cdb212575f55360c8fb14ae6a33e541f342` |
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

- **Speed:** 1.0 s for each emulated second. A CLI command takes longer than with vdev: `info`
  64 ms against 6 to 8 ms. The cause wasn't looked for.
- **Timing isn't usable.** The 1 kHz loop counted 81 overruns in 13 s on an idle PC.
- **Two runs:** the bytes that two plain boots send differ after 237. With `-icount
  shift=3,sleep=off` (time counts instructions) two boots sent the same 8,459 bytes, and the loop had 1 overrun.
- **Stack marks can be read, but not trusted as a floor** (S3-19). `main` shows 400 B more free than on
  the board, so an image could pass here and fail there. The load differs from that of the test. Free
  bytes against [the baseline](../../host/test/hil/stack_baseline.json):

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

```
renode --console --disable-xwt --plain h723.resc      # h723.resc, shortened:
include @OctoSpiNor.cs                                 # and the changed clock and USB models
mach create "h723"
machine LoadPlatformDescription @h723.repl
sysbus LoadELF @drivelink_h723_loader.elf
sysbus LoadBinary @drivelink_h723_app.bin 0x08020000
macro reset                                            # writes 0 to the RCC enables 0xD4 to 0xF0
"""
    sysbus.rcc WriteDoubleWord 0xD4 0
    sysbus.cpu VectorTableOffset 0x08000000
"""
runMacro $reset
sysbus SetHookBeforePeripheralWrite sysbus.nvic "<makes a 4 GB MPU region 2 GB>" <0xDA0, 0xDA3>
emulation CreateServerSocketTerminal 5555 "hostlink" false
connector Connect sysbus.usb_uart hostlink
start
```

Then `drivelink-cli --endpoint tcp://127.0.0.1:5555 info`, a smoke test such as `hardware_smoke.py`, or
`ota-upload <app.bin> --no-confirm`. Some runs add `emulation SetAdvanceImmediately true`, without which Renode
waits for the PC's clock.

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

- **Speed:** about 0.8 s for each emulated second with an idle link. Every instruction is emulated, because our
  idle task never sleeps.
- **Two runs** without a host: in 50 ms after 3 s of emulated time, both made the same 3,215 register
  accesses with the same values, after the same number of instructions.
- **Stack marks** (H7-03) against [the baseline](../../host/test/hil/stack_baseline_h723.json): `timer` 2,780
  and 2,780, `watchdog` 2,712 and 2,704, `diag` 1,876 and 1,940, `core_cfg` 3,856 and 4,456.
- **Limits:** no caches; flash programming takes no realistic time; step sizes above the default break USB.
- **ArduPilot's build** couldn't compile the USB models, whose interface changed since 1.16. Its speed
  on our image is therefore unknown.

### T-3: F411, then H723 and F411 as a wired pair

**Question:** does the aux boot, and does the link come up? **Yes to both.**

```
include @pair_models.cs                                # SPI slave with cable, DMA fix
include @h723.resc
machine LoadPlatformDescriptionFromString "auxend: SPI.PairH7 @ spi2"
mach create "f411"
machine LoadPlatformDescription @f411.repl
sysbus LoadELF @drivelink_f411_boot_spi.elf
sysbus LoadBinary @f411_record_spi.bin 0x08008000      # the image record that bench_fw.py makes
sysbus LoadBinary @drivelink_f411_app.bin 0x0800C000
emulation SetGlobalSerialExecution true
emulation SetGlobalQuantum "0.0001"
emulation SetAdvanceImmediately true
```

The layout was made with the CLI: `bus.spi`, `link.aux`, `aux.motor`, `aux.encoder` and a PID on the pins of the
bench pair, a 1 kHz loop, then `save`, `reboot`, `arm` and `cmd-run`. The compare value was read with `sysbus
ReadDoubleWord 0x40000434` on the F411, and the cable cut with `spi2 Connected false`.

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
- **Two runs** of 5 s without a host executed the same number of instructions on both controllers.
- **Not tried:** I2C aux, F411 recovery and update, corrupted frames, the S3 as main (QEMU has no SPI).

### T-4: Fault probes

**Question:** which one-line driver faults does the emulator notice? One line of production code was
changed for each, the image built with the usual build, run, and the line restored. **This isn't the proof
of D-5.** The unchanged images passed the same checks:

- H723: `status` twice, 6 s apart, `save`, `reboot`, `status`, `crash-record`, and the watchdog resets in Renode's log.
- F411: the link of T-3 over 40 further exchanges.
- S3: `status` four times over 9 s, and for P-7 the calls of `esp_task_wdt_impl_timer_feed` and `task_wdt_isr`
  counted through QEMU's debug port.

| Probe | Changed line |
|---|---|
| P-1, P-2 | `stm32/core_os/src/clock.cpp`: `family::enableTim5Clock()` removed; `TIM5->PSC` from `timer_hz / 500'000` |
| P-3 | `stm32/core_os/src/watchdog.cpp`: `stm32_iwdg::feed()` removed |
| P-4 | `stm32h723/src/mpu_config.cpp`: region 4 (D2 DMA memory) as write-back |
| P-5, P-6 | `stm32/spi_v1_slave/src/units_f411.cpp`: `.channel = 3`; `.rcc_syscfg_bit` of TIM11 |
| P-7 | `esp_idf/core_os/src/periodic_task_idf.cpp`: `esp_task_wdt_reset()` removed |
| P-8 | `esp32s3/main/main.cpp`: `cfg.baud_rate` divided by 3 |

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

P-7: the registers show the watchdog enabled with 5 s and its interrupt on, so the chip should fire
(inferred, not tried on a board). QEMU's watchdog model is the same file in today's source. The cause wasn't found.

### T-5: LabWired

Found late and added with the user's yes. **Question:** do the unmodified S3, H723 and F411 images boot and
answer? **Only the S3 boots, and it can't be asked.**

```
LABWIRED_ESP32S3_FLASH=flash.bin labwired run --chip esp32s3.yaml --firmware drivelink_v2.elf --rom-boot
labwired test --script f411.yaml --output-dir out      # firmware, chip and max_steps; out/snapshot.json has the CPU state
```

| Image | Outcome |
|---|---|
| S3 release image | The real boot ROM loads our bootloader and app. 181 status frames in 285 s, up to 18.05 s of device time |
| S3 with fault P-7 | Not noticed in 18 s of device time |
| F411 bootloader, record and app | Still in the bootloader after 4,000 million cycles, about 42 s at 96 MHz. In Renode the app starts. The cause wasn't looked for |
| H723 loader | Stops with a fault at the flash controller's option register (0x5200201C), which the chip file doesn't have |
| H723 app alone | Ends in our hold loop. The chip file has no USB, OCTOSPI, TIM5 or DMA |

- **Speed:** 15.8 s for each emulated second on the S3.
- **Two runs** of the S3 sent the same 2,766 bytes in 105 s.
- **No serial input:** the command line and the test script write out what the S3 sends, but no option to send
  bytes to its UART was found. Our CLI can't connect, so no smoke test ran.
- **Not tried:** its MCPWM, PCNT, I2C and SPI models, for which it would be interesting, and its fault injection.

## What this means for SIM1a's open classes

[SIM1a](audit-hardware-tests.md) left five classes and four past defects to this phase. The class stays SIM1d's to change.

| Item | Result |
|---|---|
| S3-23, crash loop into safe mode | The existing test passes on the bench image in QEMU, so the software path works. The counter lives in RTC memory, and whether that survives a reset on the chip isn't shown |
| S3-19, H7-03, stack floor | Marks can be read from the real images. The tightest task shows 44 B (S3) and 64 B (H723) less than the board. In the unsafe direction, the S3's `main` shows 400 B too much, so a floor needs the same load or a margin above that |
| AX-16, F411 bootloader handoff | Runs with the real images over SPI. ROM, update and recovery weren't tried |
| `s3-r2-and-no-psram` | The image boots without PSRAM. Quad PSRAM wasn't tried |
| HD-06, HD-22, small stacks of two auxes | Perhaps in reach through stack marks (hypothesis). Neither aux image's marks were read, and the S3 aux image wasn't run |
| HD-21, vector table overwritten | In reach: Renode uses the vector table register (inferred, not injected) |
| HD-23, task pinned to a stalled core | Possible: QEMU runs both cores with ESP-IDF's scheduler (hypothesis) |

## How other projects reduce hardware testing

Primary sources, read on 2026-12-28.

| Project | What it does | Note for us |
|---|---|---|
| [ArduPilot](https://github.com/ArduPilot/ardupilot/tree/master/Tools/renode) | Runs unmodified STM32 images in Renode, also a main and an IO controller as a pair; a PR job flies a mission. Watchdog, lockup and crash-dump tests | Closest to T-2 and T-3. Needed its own models for clocks, USB, DMA, I2C, timers and more. The last four successful runs on `master` took 41 min to 4.5 h, wait included. Stock Renode was 33.6 times slower than real time on its benchmark, 5.1 times with its patches |
| [PX4](https://github.com/PX4/PX4-Autopilot/blob/main/.github/workflows/sitl_tests.yml) | Builds the flight code for the PC, in step with a simulator, with address, thread and undefined-behavior sanitizers. Hardware in the loop is a separate, manual mode | Tests above the drivers |
| [Zephyr](https://docs.zephyrproject.org/latest/boards/native/native_sim/doc/index.html) | `native_sim`, emulated I2C and SPI parts behind the real drivers, BabbleSim for radio. Its test runner also has QEMU boards and can start Renode | The documentation of `native_sim` says it can't find races between hardware and software or missed deadlines |
| [Chrome OS EC](https://chromium.googlesource.com/chromiumos/platform/ec/+/HEAD/docs/unit_tests.md) | Unit tests on a `host` board and on `native_sim` | No emulator in the two documents read |
| [moteus](https://github.com/mjbots/moteus/tree/main/fw/test) | The real servo control class against a simulated motor | The pattern for closed loops with current |
| [VESC](https://github.com/vedderb/bldc/blob/master/motor/virtual_motor.c) | A virtual motor inside the firmware, on the target | Needs a board |
| [Betaflight](https://github.com/betaflight/betaflight/blob/master/.github/workflows/ci.yml) | Unit tests and a build for the PC in CI | – |
| [Crazyflie](https://github.com/bitcraze/crazyflie-firmware) | Builds and unit tests in CI; no Renode in its workflow. Two outside projects run it in Renode | – |
| [rusEFI](https://github.com/rusefi/rusefi/blob/master/.github/workflows/hardware-ci.yaml) | PC simulator and unit tests, plus jobs on real boards | Keeps boards for what is left |

The pattern (inferred): most projects move logic to the PC and keep boards for drivers. Of these nine, only
ArduPilot was seen to run its unmodified product images for real boards in an emulator as a regular job, and it
pays with a set of models of its own.

## Findings for SIM1d

### Verified

| Id | Finding | Effect |
|---|---|---|
| XT-01 | In QEMU the unmodified S3 release image passes three of our smoke tests, and the bench image a fourth | Runs the ESP-IDF sources that no software test compiles today: boot, UART, flash, OTA, crash and reset |
| XT-02 | The unmodified H723 and F411 images run in Renode, alone and as a pair | Loader, OTA install, watchdog, SPI slave, link task and disarm on link loss become testable in software |
| XT-03 | Renode, and QEMU with its instruction clock, repeat a run exactly when no host is connected | A step towards replaying failures. Whether a test with a host repeats wasn't tried: the CLI's input comes in PC time (hypothesis: only with the host in the same clock) |
| XT-04 | Five of eight planted driver faults passed unnoticed | A pass in emulation proves a driver only as far as the model checks it. D-5's fault proof is needed case by case |
| XT-05 | Three of the unnoticed faults (P-4, P-5, P-7) hit the most tempting uses: the S3's task watchdog, and DMA and cache set-up on the STM32 | These stay bench cases with the tools as they are |
| XT-06 | Stock Renode needed fixes in clocks, USB, DMA, MPU and pins before our images ran | The upkeep is ours. Models need tests of their own |
| XT-07 | Tests that measure in PC time fail in both emulators (`motor_smoke.py`), and the CLI's 1.5 s request timeout is tight for a SAVE in Renode | Tests need device time, or a mode for slow targets |
| XT-08 | LabWired boots the S3 image, but offers no serial input and is about 16 times slower than the board | No use for us today. Worth another look if S3 outputs and encoders are to be simulated |

### Limits and assumptions

- Three controllers and one version of each tool. `ota_smoke.py` didn't run to its end on the H723.
- Not covered by any tool here: signal quality, real flash wear and power loss, ROM bootloaders, PC
  drivers, analog values, exact timing.
- The CI time of an emulator job is an **estimate**: the four S3 tests took 209 s in
  sequence here, so 4 to 7 min on a slower runner, or 2 to 4 min in parallel. A Renode job with one or two
  scenarios: 2 to 4 min. The firmware build comes on top. Within D-10 only in parallel with other jobs.

### Opportunities, without a recommendation

- An S3 job with the existing smoke tests in QEMU needs no change to the firmware and little test code.
- A Renode job for the H723 loader and the H723 and F411 pair would aim at the wired runs that cost the
  most (D-11), and needs the models kept in the repository.
- vdev could use the idea behind both: a clock that only the simulation moves.
