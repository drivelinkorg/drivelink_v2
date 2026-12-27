# Aux controller parity: ESP32-S3 and STM32F411

Case IDs (`AX-nn`) are from the [inventory](test-inventory.md). Run counts are
from the 119 retained `aux_hil_bench` reports, 2026-12-17 to 2026-12-26.

**Short answer.** Common aux behavior is written once, in `aux_hil_bench.py`,
and reused for both aux MCUs. That is better than the main-controller side. The
problems are elsewhere: nothing runs in a suite, every wired run needs a person,
two of the possible board pairs can't be tested, and the harness is written
around the wires of one bench.

## Combinations

| Main × aux | SPI | I2C | State |
|---|---|---|---|
| S3 × S3 | supported | supported | No retained run since the inventory era. Last logged 2026-12-06 and 2026-12-07; rerun is the open check `s3-main-aux-pair` |
| S3 × F411 | **not supported** | **not supported** | The parser fixes `aux_kind` to `esp32s3` for the S3 main (`aux_hil_bench.py:1655`) |
| H723 × S3 | supported | supported | Active |
| H723 × F411 | supported | supported | Active; the most-run pair |
| H723 × (S3 + F411), one bus | – | `pair`, `update`, `recover` | Active |

The S3 × F411 gap has the least risk of the four (**inferred**): each half is
tested in another pair, and the wire protocol is shared. What it would add is
the ESP-IDF bus master against the F411 slave timing.

## Case coverage by aux and bus

`P` passed in a retained report, `D` device checks passed but the run stayed
pending on a waveform or meter reading, `F` only failures retained, `x` refused
or deferred by the script or docs, `–` not applicable, blank no retained run.
All with the H723 main.

| Case | S3 SPI | S3 I2C | F411 SPI | F411 I2C |
|---|---|---|---|---|
| `steady` | P (3) | P (7) | P (5) | P (8) |
| `hello` | D | D | D | deferred |
| `reset` | P | P | P (3) | deferred |
| `reject` | P | P | x | x |
| `closed-loop` | D | D | F (1 report); passes logged by hand | deferred |
| `link-loss` | D | F | D | deferred |
| `watchdog` | D | | D | deferred |
| `request-cut` | | | x | x |
| `sda-held`, `sda-release`, `scl-held` | – | fixture work | – | D (2 each) |
| `i2c-abort` | – | D | – | D (2) |
| `peer` | – | F | – | P (5) |
| `pair` | – | with F411 | – | D, F |
| `boot`, `hold` | – | – | P (3 + 3) | P (3 + 3) |
| `update` | – | – | P (2) | P (4) |
| `recover` | – | – | P (1) | P (1) |
| `motor`, `servo`, `reversal` | not run | not run | x | x |

`D` matters. 41 of 119 runs ended pending: 19 wait for a scope or logic trace that
this bench cannot record, 7 stopped at the wiring prompt, 5 at an NRST, BOOT0 or
flash step, 4 at a meter reading and 6 for other reasons. In the 19, the
device-side checks were done and the verdict still isn't a pass
([automation](automation-audit.md)).

## What is common and what is specific

| Layer | Examples | Where it is tested | Assessment |
|---|---|---|---|
| Common aux behavior | HELLO, CONFIGURE, cyclic exchange, watchdog, disarm, closed loop | Native (`test_link_slave`, `test_configure_check`, `test_runtime_*`, `test_conformance`), vdev, then AX cases | Shared body, good |
| MCU-specific | F411 SPI2 DMA and NSS edge, I2C2 reset per transfer, TIM driver; S3 SPI slave and LEDC | Native target tests with fakes; AX `steady` counters on hardware | Specific, justified |
| Bootloader, update, ROM recovery | F411 only (AX-16 to 19) | Native `test_bootloader`, vdev `test_aux_update_vdev`, AX cases | Specific by design: the S3 aux keeps USB flashing |
| Transport | SPI and I2C timing, stuck lines | AX `I2C_ONLY`, `SPI_ONLY` | Specific, justified |
| Electrical | Signal integrity, pull-ups, drive speed | `steady` counters, `pin_drive_bench.py`, scope checks | Found real defects (below) |
| Integration | Main's `link.aux` with a real peer | AX cases; vdev model | Needs hardware for timing, not for protocol logic |

## SPI against I2C

- Both are first-class on the H723 main. 400 kHz and 100 kHz images exist for
  both aux MCUs.
- The F411 on I2C lacks `hello`, `reset`, `watchdog`, `link-loss` and the
  disarmed `closed-loop` (deferred by aux_controller/D-21 to Phase 12). The F411
  on SPI lacks `reject` and `request-cut` (aux_controller/D-16).
- The S3 main at 400 kHz needs external pull-ups (`s3-main-aux-i2c-400khz`).
- Bus-fault cases need a hand on the wire. The fixture phase E would hold the
  lines instead (planned, not built).

## Coupling to a main and to this bench

| Coupling | Evidence | Effect |
|---|---|---|
| S3 main path uses fixed port names, a fixed console and a fixed device ID | `aux_hil_bench.py:37`, 1652–1654 | Ignores the inventory; breaks on another PC or another board |
| H723 path uses the inventory | `h723_args` | The better pattern exists in the same file |
| `--main h723` holds the S3's lock, not the H723's | `main()`, line 1756 (HWT-07) | An H723 HIL run can start during a wired aux run |
| Wiring tables are constants for each aux kind | `F411_WIRING`, `H723_WIRING`, lines 52–62 | A new aux needs code, not only an inventory entry |
| Allowed cases are sets per board | `H723_CASES`, `F411_CASES` | Coverage limits are hidden in sets |
| Prompts assume one operator at the bench | `checkpoint`, 35 sites | No unattended use |

## Duplicated logic

- `pin_drive_bench.py aux-drive` repeats the `aux_hil_bench.py` setup: locks,
  bus and node creation, cyclic wait.
- `aux_bus_bench.py`, `aux_hil_bench.py --case bare` and `test_aux_bus_bench` are
  three doors to one body (`bare_board`). This is reuse, not duplication.
- Bench sessions wrote their own wrappers around the script. `run_aux_swd.py` and
  `run_aux_boot.py` in one retained run folder replace `checkpoint` and `print`
  to press NRST and flash through ST-Link. They are not in the repository. They
  prove that `update`, `hold` and the flash steps can run without hands, and they
  show the pressure that the prompts create (HWT-05).

## Defects these runs found

From the hardware log and PR records. "Software-only?" asks if native or vdev
tests could have found the same defect.

| Defect | Case | Software-only? |
|---|---|---|
| F411 SPI NSS edge glitch and drive speed (SPI loss at 10 MHz) | `steady` | No |
| F411 I2C recovery overrun on a stale BUSY flag | `sda-held` family | Unlikely |
| F411 bootloader stack, vector table and console stack | `boot`, bring-up | No |
| F411 USB string overflow, IWDG register drain | Bring-up | No |
| 10 MHz jumper ringing on the S3 aux | `pin_drive_bench.py` | No |

The wired aux runs are among the most productive hardware tests in the project,
and they are the least automated.

## Scaling

- The matrix is main × aux × bus × rate × case. With 2 × 2 × 2 and about 12
  common cases it is near 100 cells before rates; a third main or aux adds about
  half as many again.
- Most cells repeat the same protocol logic. The cells that carry new
  information are: each main's bus driver, each aux's bus driver, and one full
  pass per pair as an integration check.
- A pairwise plan would hold `steady` for each pair and bus, and run the fault
  cases once per *driver* rather than once per pair. This needs a stated rule on
  which driver each case exercises, which does not exist today.
- Only one harness can be wired at a time on this bench, except the shared I2C
  bus. Rewiring, not run time, limits how often a pair is tested.

## Solution directions (none selected)

| Direction | Benefit | Cost and risk |
|---|---|---|
| A. Fill `aux-pair` with the prompt-free cases (`steady`, `closed-loop` without the meter step, `update`, `hold`, `boot`) through the runner | Locks, recovery, reruns and reports come for free | Asks for the wiring once per run; a second board under the runner |
| B. Replace prompts by an *operator* interface with several backends: a person, ST-Link, the main's NRST line, the fixture | Same cases for manual and unattended use | Each backend must prove that it does the same thing as a hand |
| C. Give each case a list of what it exercises (driver, protocol, electrical) and select pairs from it | Controls the matrix | Needs upkeep |
| D. Describe aux wiring in the inventory only | New aux boards without new constants | Validation moves to the loader |
| E. Split device-side verdict from waveform verdict | The 19 trace-pending runs become usable results | Must not hide that the electrical check is open |
