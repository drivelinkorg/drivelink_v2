# SIM14 — Renode, go or no-go

[Roadmap](roadmap.md#sim14--renode-go-or-no-go) · Design [§9](design.md#emulators) · Decisions D-4, D-7, D-10, D-28, D-45,
D-103 to D-106 · [Trial T-2](audit-external-tools.md#t-2-h723-in-renode).

The unmodified loader and app of the H723 run in Renode, driven by the real CLI over the UART link. The phase answers one question: is this worth
keeping? Part 1 is written in a cloud session and ends with a table for the user. Part 2 needs the user's PC, but no board, and only
happens after a yes. No firmware source, wire format or safety rule changes. About 3,300 changed lines (*estimate*), one PR.

## Facts checked (2026-12-31)

**The gap.** No software test compiles the loader's `main.cpp` and `loader_update.cpp`, `internal_flash.cpp`, `octospi/src/indirect.cpp` or
`sram_retention.cpp`. The update engine, the boot policy, the handoff record and `w25q64.cpp` have native tests.

**Renode 1.17.1,** released 2026-11-23. `renode-1.17.1.linux-portable.tar.gz`, 72,753,449 bytes. GitHub's SHA-256 is that of the trial:
`ac94177678f0ad8f76f0a95bb1b8ad666b448d9a71545b1a06c80b3a847f8d9c`. Read in its source (`renode-infrastructure` at `137582ff`):

| Block | Stock model | Gap for us |
|---|---|---|
| Flash (`STM32H7_FlashController`) | Lock and keys, PG, sector erase, an error for writes without PG or out of order | Two banks, the H723 has one. No busy time seen |
| CRC (`STM32_CRC`) | Polynomial, bit reversal | None known; the loader checks it against its own code and else takes the software path |
| Watchdog (`STM32_IndependentWatchdog`) | Prescaler, reload, window, resets the machine | Doesn't record the reset cause (a TODO in its source) |
| RCC (`STM32H7_RCC`, 1,882 lines) | Clocks and resets | `IWDG1RSTF` is only a tag. The gaps of T-2 in PLL and kernel clocks |
| USART (`STM32F7_USART`) | One byte, `RXNE`, `TXE` | No FIFO, `RXFT`, `TXFT` or threshold interrupts, which our driver uses |
| OCTOSPI, OCTOSPIM, NOR | Missing | All |

**The board** has the Puya PY25Q64HA (JEDEC `85 20 17`), so the NOR model is that part.

**Reference values.** The runs `20261228-150308-ddb6d2b` and `20261228-153503-ddb6d2b` (`run h723 recovery`, both passed). Their files are only on
the user's PC, so this table is what Part 1 compares with:

| Case | On the board, both runs |
|---|---|
| Install of B, reset at 15, 50 and 85 % | The install pattern comes back, B runs pending in the other slot, one `OtaLoaderResumed` |
| Install pattern, whole | 14.5 s and 21.9 s. Not a reference: real flash times |
| B without CONFIRM, one NRST | Rollback pattern (5.95 s), A confirmed in its slot, no `OtaLoaderResumed` |
| Rollback, second NRST at 20 and 65 % | The rollback pattern comes back, A confirmed in its slot, one `OtaLoaderResumed` |
| `fault` written as the app | Holds at 7 blinks. After one NRST: the DFU pattern for about 0.5 s, then 7 blinks again, 4.1 s after the window |
| `hang` written as the app | LED off for 12.9 s, then 8 blinks. After one NRST: the DFU pattern, then 8 blinks again, 12.7 s after the window |
| Blink codes | An 8-blink group and its pause take 3.5 s, a 7-blink one 3.2 s |

App images there: normal, `variant` and `fault` 335.7 KB (three 128 KB sectors), `hang` 23.5 KB (one).

## Part 1, cloud session

1. **Access.** Before any code: the session downloads the pinned Renode and starts it, builds the H723 images in CI's image, and can read RM0468 (st.com) and a
   datasheet of the PY25Q64HA. If one of these fails, stop and tell the user which host is blocked. A rule from memory doesn't count as checked.
2. **Models** in `tools/renode_h723/`: the platform file, the start script and the C# files.
   - Own: OCTOSPI1 with OCTOSPIM and the NOR behind it, RCC and PWR, USART3. Written from the manual, not copied from Renode's or ArduPilot's files (GPL-3.0).
   - Stock: flash, CRC, watchdog, GPIO, TIM5, as far as they match the manual. A gap that a scenario needs gets a small own file, the others go on the list in the docs.
   - Behavior the scenarios depend on: each reset sets its cause in `RCC_RSR` until `RMVF`; SRAM4, flash and NOR keep their content over a reset; a NOR erase or program goes on
     while the MCU resets, and the NOR answers "busy" meanwhile; a program only clears bits and wraps in its page; the number of lines, address size, dummy cycles and
     length of a command count; an access to a unit whose clock is off is a breach.
   - Each rule names its section. A breach fails the scenario that caused it.
   - **Limit (D-106):** 1,200 lines of own C#, platform and script files, without comments and blank lines. The runner prints the count.
   - Tests: `tools/renode_h723.py --models` breaks and keeps each rule on the bare registers, without firmware.
3. **NOR seed (D-103).** A small native program under `firmware/test/native/` writes a `kv` region whose confirmed link is the UART, with the real `lfs_kv` and
   `core::linkstore::writeConfirmed`. The runner puts it at the region's offset from `memory_map.json`.
   - Tests: a native case reads the region back with `linkstore::load`; the first boot in Renode answers over the UART without a trial.
4. **Runner** `tools/renode_h723.py` with its pin in `tools/renode_h723.json`, after the pattern of `tools/qemu_s3.py`.
   - What both need (own process group, time limits, the report, the kept files) moves into one shared module, in a commit of its own, so that it can leave the branch with the
     rest. `qemu_s3.py` keeps its behavior and its tests.
   - Each scenario gets its own Renode with its own flash and NOR. It never repeats a failed one, and always ends its Renode. A failed one leaves its output, the CLI
     transcript, Renode's log and the LED trace under `build/renode-h723/`.
   - The LED comes from PE3 in emulated time and is decoded with `host/test/bench/h723_led.py`.
   - Tests: `tools/tests/test_renode_h723.py`, without Renode: the images and their refusals, the pin, the choice of scenarios, a failure, a time limit, no process left.
5. **Scenarios (D-105),** on the real loader and the images `off`, `variant` (B), `fault` and `hang` of `DRIVELINK_H723_BENCH_STARTUP`:

   | Scenario | Passes when |
   |---|---|
   | `install` | B is uploaded, installed and runs pending in the other slot; CONFIRM keeps it over a reset |
   | `rollback` | B isn't confirmed; one pin reset brings A back, confirmed in its slot, without `OtaLoaderResumed` |
   | `install-cut` | A pin reset during a NOR erase of the backup, between two flash words of the program phase, and after the last sector before the trial record. Each time the next boot resumes: B pending, one `OtaLoaderResumed` |
   | `rollback-cut` | The same in the first sector's erase and in the last sector's program phase: A confirmed, one `OtaLoaderResumed` |
   | `crash-update`, `hang-update` | The update to `fault` and to `hang` ends with A back, confirmed in its slot. For `hang` the watchdog did the reset |
   | `crash-hold`, `hang-hold` | `fault` or `hang` in the app slot: the loader holds at 7 or 8 blinks after three starts, and again after one pin reset |

   - After each scenario the runner compares the whole app slot in flash with the expected image, and the loader's sector with the loader.
   - A cut is set by the operation, not by time: the models count operations and reset the MCU at the chosen one.
   - The results match the table of reference values. Of the times only those of the holds are compared, within 10 %, since only the watchdog and SysTick make them.
6. **CI.**
   - Check `renode-h723` in `tools/validation/`, in CI's `host` image, `after` a build of the four images. On Windows it runs through WSL, as `qemu-s3` does. Its inputs are the H723
     firmware's, the runner, the models and the seed.
   - Workflow `.github/workflows/renode.yml`: nightly, by hand, and on pull requests that change the runner, the models or the workflow itself, as `faults.yml` does.
     It isn't in `ci.yml`, `CI passed` or the release conditions. `validate.py affected` doesn't select it.
   - Tests in `tools/tests/validate_tests/`.
7. **Docs.** `docs/renode.md`: run it, read a failure, move the pin, the models with their sections, and what a pass doesn't show. Its lines in `docs/README.md`,
   `docs/development.md` and `docs/cloud.md`.
8. **Review.** When all scenarios pass and CI is green, a subagent with a fresh context runs `/review-pr`. Every finding gets fixed in one commit, or the PR
   says why it doesn't apply. This comes before the proof, so that the proof runs on the final code.
9. **Proof.** A temporary workflow, `.github/workflows/sim14-proof.yml`, in a commit of its own:
   - **14 clean runs** (D-45) on that commit, each on a machine of its own. A failure is a false alarm. If its cause gets fixed, all 14 run again, and the table names both.
   - **The 8 faults** below (D-104), each planted by a step on the CI machine and never in a commit, on all scenarios.
   - Then the workflow is removed in a commit of its own.
10. **Result.** `plans/simulation/renode-result.md` with the table of the roadmap's acceptance: lines of own models, for each file; sessions and hours spent; false alarms; the faults, with the scenario
    and the check that found each; for each of H7-R2, H7-R3, H7-R4, H7-R6 and BX-09 whether its class could change and what would stay on the bench; the time of the job. BX-09 is judged from what ran, since its own images don't run.
    A recommendation, but no decision: **the session stops here and asks the user.** The PR stays a draft with `ci:affected`.

### The planted faults

Fixed before any model exists. None is replaced, dropped or reworded, and no model or scenario is changed to catch one after the proof has shown it unnoticed.
Each old text matched once at `9c430166`. If `main` has changed one since, stop and ask.

| Id | File | Old text | New text | Expected to fail |
|---|---|---|---|---|
| RF-1 | `firmware/platforms/stm32/flash/src/internal_flash.cpp` | `sr = eraseInRam(bankSector(m_region, index), m_kick ? 1u : 0u);` | `sr = eraseInRam(index, m_kick ? 1u : 0u);` | `install`: the loader erases itself |
| RF-2 | the same | `FLASH->CR1 = FLASH->CR1 \| FLASH_CR_PG;` | `FLASH->CR1 = FLASH->CR1;` | `install` |
| RF-3 | `firmware/platforms/stm32/octospi/src/indirect.cpp` | `OCTOSPI1->DLR = bytes ? static_cast<uint32_t>(bytes - 1u) : 0u;` | `OCTOSPI1->DLR = static_cast<uint32_t>(bytes);` | All that use the NOR |
| RF-4 | the same | `OCTOSPI1->TCR = cmd.dummy_cycles;` | `OCTOSPI1->TCR = 0u;` | All that use the NOR |
| RF-5 | `firmware/targets/stm32h723/bootloader/main.cpp` | `LL_IWDG_Enable(IWDG1);` | nothing | `hang-update`, `hang-hold` |
| RF-6 | the same | `RCC->RSR \|= RCC_RSR_RMVF;` | nothing | `crash-hold`, `hang-hold` |
| RF-7 | `firmware/targets/stm32h723/bootloader/loader_update.cpp` | `.previous = mm::nor::kPrevious.offset,` | `.previous = mm::nor::kStaging.offset,` | `install`, `rollback` |
| RF-8 | `firmware/platforms/stm32/nor/src/w25q64.cpp` | `auto result = waitReady(kEraseTimeoutUs, sr1);` | `auto result = readStatus(kReadSr1, sr1);` | `install-cut` during the NOR erase |

- **Found** means: the planted image builds, and a scenario fails by a check of the runner, by a breach in a model, or because the device doesn't get to the expected state within the
  limit. A build error, an exception inside Renode or an error of the runner doesn't count.
- The backslash before `|` belongs to the table, not to the text.

### When to stop

Write the table as it stands, push, and ask the user (D-106), when:

- a scenario still fails for a reason of the emulator and the own models are at 1,200 lines;
- a scenario passes only with a changed firmware file, option or image;
- the UART link can't be used. The USB models aren't a fallback without the user's yes.

## The user's decision

**Go** needs all of: at least 6 of the 8 faults found, no false alarm in the 14 runs, and the user's yes to keep the models.

- **No:** the code, the check, the workflow and the docs leave the branch, the shared module of step 4 too. The result, the decision and the plan merge. There is no Part 2.
- **Yes:** the workflow stays nightly and not required, and gets the tracking issue that `faults.yml` has. Design §9 names the owner and the upkeep of the models. Then Part 2.

## Part 2, the user's PC, no board, only after a yes

No inventory, lock, hardware log or approval is involved.

- **B0.** In Windows: `python tools/validate.py --only renode-h723`. All scenarios pass in WSL.
- **B1.** `python tools/validate.py --only renode-h723 --force`: it passes again, without a download, and leaves no Renode process in WSL. The times go into the PR.

## Gate

The affected CI jobs. No `ci:full` and no bench run: no firmware source changes.

## Exit criteria

- Every scenario passes and matches the reference values, or the session stopped by the rule above.
- Each rule of an own model names its section and has a check that breaks it.
- The review's findings are fixed, and the 14 runs and the 8 faults ran on the reviewed code.
- The result table is in the PR, and the user has decided.
- No firmware source differs from `main`, and the temporary workflow is gone.
- After a yes: B0 and B1 pass.
