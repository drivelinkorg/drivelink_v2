# The STM32H723 loader and app in Renode

`tools/renode_h723.py` boots the real H723 loader and app in [Renode](https://renode.io) and drives them with the real
CLI over the UART link. It shows the parts of an update that no host test reaches: the loader with its flash and NOR drivers,
the hand-off through resets, the rollback, and the hold after three failed starts. It replaces no bench run:
[what a pass doesn't show](#what-a-pass-doesnt-show) is at the end.

Phase SIM14 measured what it finds ([result](../plans/simulation/renode-result.md)), and the user keeps it (simulation/D-107). The models
belong to Tarun, and a PR that changes the loader or its drivers updates them too where they need it (simulation/D-108). The
rest of the upkeep is in the [design](../plans/simulation/design.md#upkeep-of-the-renode-models).

| Scenario | Passes when |
|---|---|
| `install` | The variant image B is uploaded and installed, and runs pending in slot 1. CONFIRM keeps it over a pin reset |
| `rollback` | B isn't confirmed: one pin reset brings A back, confirmed in slot 0, without the diagnostic `OtaLoaderResumed` |
| `install-cut` | A pin reset comes during a NOR erase of the backup, between two flash words of the program phase, and after the last sector before the trial record. Each time the next boot resumes: B pending, one `OtaLoaderResumed` |
| `rollback-cut` | The same during the first sector's erase and in the last sector's program phase of the rollback: A confirmed, one `OtaLoaderResumed` |
| `crash-update`, `hang-update` | The update to the image `fault` or `hang` ends with A back, confirmed. For `hang` the watchdog did the reset |
| `crash-hold`, `hang-hold` | `fault` or `hang` in the app slot: after three starts the loader holds on 7 or 8 blinks, and again after one pin reset, with the times measured on the board within 10 % |

After each scenario the runner compares the whole app slot with the expected image, and the loader's sector with the
loader. The LED's pattern is decoded as on the bench (`host/test/bench/h723_led.py`).

## Run it

```bash
python tools/validate.py --only fw-h723 renode-h723     # build the images, the CLI and the seed, then run
python tools/validate.py --only renode-h723 --force     # run again on the images that are there
```

On Windows the images build in Windows and the scenarios run in WSL, as for [QEMU](qemu.md). `affected`, `full` and `ci.yml` never
select the check. `.github/workflows/renode.yml` runs it each night at 05:29 UTC, by hand, and on a pull request that
changes the runner, the models, the seed or the workflow itself. While its latest run on `main` fails, one issue labelled
`nightly-renode` is open, as for the [nightly fault catalog](development.md#planted-faults-toolsfaultspy). A pull request posts nothing.

The runner alone takes a CLI and a seed program that are already built:

```bash
build=host/superbuild/build/linux-no-gui
python3 tools/renode_h723.py --cli $build/cli/drivelink-cli --seed $build/h723-kv-seed/h723_kv_seed --only install
python3 tools/renode_h723.py --models      # each rule of the models, without our firmware
```

- **Needs** Linux on x86-64 and the packages of `tools/setup_linux.sh agent`. Renode's portable build brings its own .NET.
- **Renode** comes from the pin in `tools/renode_h723.json`. The first run downloads 73 MB to
  `~/.cache/drivelink/renode`. The runner never starts another one.
- **The images** are the ones of `fw-h723`: the loader, and the app as `off` (A), `variant` (B), `fault` and `hang`
  ([startup tests](bench.md#startup-test-images)). `tools/bench_fw.py` checks them, as before a flash of the board.
- **The seed** (`firmware/test/native/h723_kv_seed`) writes the settings region of the NOR with our own store. It makes
  the UART the confirmed link, because the USB core isn't modelled. The firmware is unchanged.
- **The ports are open to the network:** Renode's terminal listens on every interface, not only on `127.0.0.1`. It takes one
  connection, and ends with the scenario.
- **Each scenario** gets its own Renode, with its own flash and NOR. Up to four run at a time (`--jobs`), half as many as
  the machine has CPUs.

## Read a failure

The runner prints one line for each scenario, and for a failed one the ends of the trace and of Renode's log. No
scenario is repeated. `build/renode-h723/<scenario>/` keeps the files, which the workflow uploads as `renode-h723-failures`:

| File | Holds |
|---|---|
| `trace.txt` | What the models saw, one line for each event: the emulated time in µs, its kind and its text |
| `log.txt` | Renode's own log |
| `renode.txt` | Renode's console with the runner's commands |
| `cli.jsonl` | The CLI's calls, with their exit codes and answers |

| Kind in `trace.txt` | Means |
|---|---|
| `led`, `reset`, `uart`, `cut` | The LED's level; a reset with its cause; the baud rate when the USART is switched on; the operation that a cut hit |
| `breach` | The firmware broke a rule of the manual or the datasheet, with the section and the program counter. The scenario fails |
| `gap` | The firmware uses something that the models don't have: a register, a bit of one, or a command of the NOR. **No verdict**, unless a rule was broken before |
| `neglected` | A command that the NOR ignored because it was busy. The datasheet allows it, so it's only a note |

- **`broken rule at …`:** read the section it names, then the code at the program counter
  (`arm-none-eabi-addr2line -e <image>.elf <address>`).
- **`no verdict: …`:** Renode, a model or the runner is at fault, or the firmware uses something that isn't modelled yet.
  Add the behavior from the manual, with a rule in `tools/renode_h723_rules.py` that breaks it and one that keeps it.
- **Everything else** is a check that the firmware failed: another image, slot or state, a missing LED pattern, or a
  time of a hold.
- **Never loosen a check or a model** to make a scenario pass. If the emulator is the cause, ask the user.

## The models

`tools/renode_h723/` holds what Renode lacks, or models too loosely for these tests. All files together have at most 1,200 lines
without blank ones and comments (simulation/D-106); the runner prints the count and refuses more.

| File | Models | From |
|---|---|---|
| `Bench.cs` | The trace, the report of a broken rule, the resets with their cause, and the cut at the n-th operation | |
| `Rcc.cs` | Clocks and their gates, the PLLs, reset flags, the supply and the voltage scale | RM0468 6.8, 8.5, 8.7 |
| `Flash.cs` | Keys, sector erase, programming by flash words, errors, and an operation that a reset cuts | RM0468 4.3 to 4.9 |
| `Octospi.cs` | OCTOSPI1 in indirect mode, and the port in OCTOSPIM | RM0468 25.4, 25.7, 26.4 |
| `Nor.cs` | The Puya PY25Q64HA. It keeps working over a reset of the MCU | Datasheet V1.6, chapter 10 |
| `Usart.cs` | USART3 with its FIFOs and the receive timeout. What it receives comes at the baud rate, in halves of the FIFO; what it sends is instant | RM0468 53.5, 53.8 |
| `h723.repl`, `h723.resc` | The board: which model is where, the clock gates and the start after a reset | RM0468 2.3, 2.6, 8.7 |

- **From Renode itself:** the Cortex-M7 with NVIC, SysTick and DWT, the CRC unit, IWDG1, TIM5 and the GPIO ports.
- **Why the flash is our own:** Renode's controller for the H7 can't be cut and has no busy time. It also looks at a
  write only while `PG` is set, so a write without it reaches the memory as if it were allowed.
- **Every rule has a test:** `--models` brings about each breach that a model can report, and checks the values of the
  behavior that is kept. It runs on a small program of its own, without our firmware, and fails when a breach in the
  models' source has no rule.
- **One write of the firmware is changed:** an MPU region of 4 GB loses its last eighth, from `0xE0000000`. On the core
  the default map always holds there; in Renode the region would shut off the core's own registers.

### What Renode's own parts lack

| Part | Gap |
|---|---|
| Watchdog | `PVU`, `RVU` and `WVU` always read 0, so a missing wait for them passes. The reset cause comes from `Rcc.cs` |
| CRC unit | There is no variant for the H7. The one of the F0 has the same registers (RM0468 21.4), and a rule compares it with zlib |
| DWT, NVIC | Some registers have no model, such as the DWT's lock access register. Renode only warns about them in `log.txt`, and the runner takes no notice |
| GPIO | Alternate functions and speeds have no effect |
| TIM5 | Only the counter, its prescaler and update event have been compared |

## Move the pin

1. Pick a [release of Renode](https://github.com/renode/renode/releases) and take its `linux-portable.tar.gz`.
2. Put its version, address and SHA-256 in `tools/renode_h723.json`. Compare the hash with the one GitHub shows.
3. Run `python3 tools/unit_tests.py test_renode_h723`, then the check. The new version gets its own cache folder.
   The models are compiled against it, so a changed interface of Renode shows at once.

## What a pass doesn't show

- **Clock settings that are too fast.** Oscillators, PLLs and the voltage scale are ready at once, so a missing wait for a
  ready flag passes. Nobody compares the flash wait states, the voltage scale or the NOR's clock with their limits.
- **Timing.** The CPU's speed follows its clock only roughly, and flash and NOR operations take a fixed, shorter time. Only the
  times that the watchdog and SysTick make are compared.
- **Caches, barriers and write buffers.** Renode has none, so a missing clean, invalidate or `DSB` goes unnoticed.
- **A power loss.** A cut is a reset by the pin. The erased half of a sector is an assumption, and the ECC errors of a
  half-written flash word aren't modelled.
- **RAM over a reset.** It always keeps its content.
- **Pins.** A wrong alternate function or a wrong pin passes; only the LED's pin and the OCTOSPIM port are looked at.
- **USB,** its DFU loader in ROM, and the double press of NRST with real bounce.
- **The other serial buses,** and so the IMU, the aux link and CAN.
- **Option bytes, brown-out and the voltage** at the pins. The option bytes read as the factory's.
- **The images `selftest`, `starve`, `late-start`, `tim5-stall` and `crash`.**
