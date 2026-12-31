# Simulation audit — Report

Result of SIM1 ([plan](phase-sim1d.md)): what the hardware tests cost and find, what the simulation can do
today, which tools help, and what follows. The firmware state is `main` at `b1fb0781` (2026-12-28).
The evidence is in three documents:

- **HW** [audit-hardware-tests.md](audit-hardware-tests.md): cases `S3-`, `H7-`, `AX-`, `BX-`, defects `HD-`, baselines
- **SIM** [audit-simulation.md](audit-simulation.md) with its [parity matrix](audit-simulation-parity.md): findings `SF-`, probes `PR-`
- **EXT** [audit-external-tools.md](audit-external-tools.md): findings `XT-`, trials `T-`

Labels as in [design §6](design.md#labels). SIM2 turns the options into phases.

## 1. In short

1. **Between 13 and 25 of the 53 firmware PRs of the baseline (25 to 47 %) could go without a bench run;
   10 (19 %) did.** The range follows from the bench rule more than from the simulation.
2. **The rule for boot, update and safety code sets the ceiling.** 33 of the 53 PRs touch that code. The other
   PRs can leave the bench. These can only with unchanged machine code (D-25) or if they merely wire modules
   (D-24). The rest can get a shorter run.
3. **Software tests alone free no PR.** `tools/hil.py` selects whole suites, and its case filter narrowed none
   of the 53. A selection by case (hw_tests T10a) has to come with the tests.
4. **The portable code is ready first.** All 69 sources of the shared components are already compiled into software tests. What is missing are
   fault proofs, and the device's own command link in vdev.
5. **Below the portable code, software sees little.** No ESP-IDF platform source and 23 of 61 STM32 sources run
   without a board. QEMU closes part of this gap for the S3 at low cost. Renode could for the STM32, but
   we would have to keep its models.
6. **Hardware stays necessary** for signals, timing at the pins, flash and power loss, ROM bootloaders, motors
   and sensors: 46 of the 98 cases and 34 of the 51 open checks.

## 2. Verified findings

| | Finding | Evidence |
|---|---|---|
| F-1 | 10 of 53 firmware PRs were merged with the statement that they need no bench run; in 31 the bench ran, in 12 it was deferred or skipped | HW §7 |
| F-2 | The wait from green CI to the bench result has a median of 9.8 h and a 90th percentile of 32.6 h | HW §7 |
| F-3 | 161 runner runs took 27.4 h; 5.8 h of it (21 %) gave no pass. Wired aux work took about 10.7 h (*estimate*) | HW §7 |
| F-4 | 18 of the 31 bench runs for PRs found nothing in the product. No PR that only moved, renamed or reduced code caused a defect that its run found | HW §6 |
| F-5 | Hardware showed 29 defects or unexplained failures. 14 came from wired aux runs and aux bring-up, 2 from the S3 runner's bare-board suites | HW §6 |
| F-6 | All 69 portable sources of the shared components are compiled into software tests. None of the 27 ESP-IDF sources is, nor are 38 of the 61 STM32 sources, the diagnostics reporter, the aux link task or any target's own source | SIM, compile map |
| F-7 | vdev has its own command link, time responder and diagnostics reporter. Two faults planted in the device's command link passed every software test | SF-01, PR-4, PR-5 |
| F-8 | The sensor models hold the datasheet's times as rules and caught both planted faults. The STM32 register models know fewer rules: three of three planted faults passed | SF-07, PR-1 to PR-3, PR-6, PR-7 |
| F-9 | vdev lacks `actuator.pwm_dir`, `feedback.quadrature` and `bus.spi`, and its servo, I2C errors and aux follow the S3 on both boards | SF-03, SF-04 |
| F-10 | Tests on vdev and four native cases depend on the PC's load. vdev has no simulated clock, and its armed tests run at 10 to 50 Hz | SF-06, SF-09, SF-10 |
| F-11 | The unmodified S3 image passes three existing smoke tests in Espressif's QEMU, and the bench image a fourth | XT-01 |
| F-12 | The unmodified H723 and F411 images run in Renode, alone and as a wired pair, after about 660 lines of own or changed models | XT-02, XT-06 |
| F-13 | Five of eight driver faults planted under the emulators went unnoticed | XT-04 |

## 3. Where the three parts disagree

| Topic | Statements | Resolved as |
|---|---|---|
| Ceiling of the main measure | HW: at most 20 of 53 (38 %). HW also: 3 of the 10 PRs without a bench run touch the safety list | **23 of 53 (43 %).** 341, 475 and 500 showed unchanged code and count too |
| S3-02, S3-03 and other cases whose body runs on vdev | HW: "protocol answers come from code that vdev runs". SIM: vdev answers with its own link (SF-01) | SIM is right. The classes stay, but their *Lacks* gains the device's own link, in vdev or in QEMU, where `hardware_smoke.py` ran over it |
| S3-22 OTA and S3-23 safe mode | HW: Keep. EXT: both existing tests pass in QEMU | **Now Reduce,** confidence medium. They stay in PRs that change boot, update or safety code and in the full bench run. Real flash timing and the crash counter through a real reset aren't shown |
| Stack marks from an emulator (HD-06, HD-22; S3-19, H7-03) | HW: perhaps. EXT: the marks can be read, but one task shows 400 B too much | No floor from an emulator. S3-19 and H7-03 stay Keep |
| Bootloader handoff AX-16 | HW: reconsider. EXT: runs in Renode over SPI | Stays Keep until the go/no-go on Renode (D-28) |
| HD-23, a task pinned to a stalled core | HW: an emulator could show it. EXT: not tried, and QEMU's task watchdog never fires | Open. S3-25 and S3-26 stay Keep |
| Watchdog and crash resets | SIM: a limit of any simulation here. EXT: Renode's independent watchdog resets the H723 and the loader puts the old app back, and QEMU runs a crash loop. Only the S3's task watchdog doesn't fire | SIM's limit holds for vdev and the native tests. H7-R6, BX-09 and `h723-loop-starvation` stay Keep until the go/no-go on Renode, S3-25 without condition |
| `s3-r2-and-no-psram` | EXT: boots without PSRAM, quad PSRAM not tried | Stays Keep |
| Median CI time | HW: 10.4 min over 177 runs. [`hw_tests`](../hw_tests/performance-audit.md#local-against-ci): about 10 min over 66 | Different windows and rules. HW's is the baseline |

With the two changed classes: 46 Keep, 46 Reduce and 6 Replace among the 98 cases. The open checks don't change:
34, 16 and 1.

## 4. How far the main measure can go

Counted on the 53 PRs by the [script](#appendix-count-of-the-scenarios) below. A PR counts when all its changed
firmware files are free, or when its record already says that it needed no bench run.

| | What leaves the PR bench | PRs | Share | Needs |
|---|---|---|---|---|
| | Baseline | 10 | 19 % | – |
| A | The areas without a Keep case: core services, IMU, wire library, catalog | 13 | 25 % | Fault proofs, T10a |
| B | All portable code outside the safety list (D-26) | 16 | 30 % | More proofs, the missing types in vdev |
| C | And the component lists of the targets | 19 | 36 % | The user's agreement that a list only builds what other files hold; open for SIM2 |
| D | And lines on the safety list that only wire modules (D-24) | 20 | 38 % | Judgment in each PR |
| E | Everything outside the safety list, drivers too | 23 | 43 % | Proof for drivers, which no tool gives today (F-8, F-13) |
| F | And the wiring lines | 25 | 47 % | As D and E |

- **Realistic range: 30 to 38 %** (B to D). E and F are ceilings. For D and F the changes of `main.cpp` and build
  files were read: 304 and 330 only wire modules, 334 also changes the F411's transport and doesn't count.
- **What the freed PRs would have missed.** The bench runs of four of them met a defect or an unexplained failure:
  390 (from C on) HD-23, 405 and 477 (from E on) HD-27 and HD-29, and 334 HD-19, which F leaves out. HD-23
  delays commands during a stall and wasn't caused by 390, so without that run it would have waited for the full
  bench run on `main`. None of the PRs that A and B newly free met anything.
- The script counts SIM1a's list and whole areas. The additions of D-24 (`diag_table.cpp`, the flags) and the
  platform files inside the four areas change none of these counts.
- **Second main number (D-27).** Today's rule selects a median of 20 bench minutes for each PR, from 9 to 29
  (*estimate*: the mean time of each suite, builds and failed runs included; wired aux sessions come on top and aren't selected
  by path).

**Assumptions**

- Later PRs resemble those of the window. That is doubtful: the window holds the bring-up of the H723 and the
  F411. In its first half 19 of 27 PRs touch the safety list, in its second 14 of 26. With less bring-up
  the share could rise further (*hypothesis*).
- Every reduced case passes both proofs of [design §5](design.md#5-evidence-bar). None has done so yet.
- The record of a PR is right, and an area is as narrow as its files.
- Equal machine code (D-25) adds PRs only where it wasn't already used. How many isn't known.

## 5. Options

Effort: **S** less than a phase, **M** about one phase, **L** several (*estimates*). Ranked by effect on the main
measure against effort, with portable code first (D-33).

| | Option | Main measure | Bench length | Effort | Upkeep | Main risk |
|---|---|---|---|---|---|---|
| 1 | **New rule and selection by case:** D-24 to D-26 in `CLAUDE.md` and the runner, with T10a | Condition for every step | High | M | Low: one table | An area leaves with a gap nobody saw. Answer: both proofs, and the full bench run |
| 2 | **The device's own link, time responder and reporter** in vdev and the native tests, in place of the copies (SF-01) | High: under A to D | Medium | M to L | Falls: copies go | `core_link.cpp` is on the safety list and can't be edited here (D-4) |
| 3 | **Fault proofs** for the cases of A and B, with a way to repeat them | High: A and B depend on it | Medium | M | Medium: proofs age | A proof that fits the test, not the fault |
| 4 | **Motor, encoder and SPI types in vdev,** over models of both boards (SF-03, SF-04) | Medium: B | Medium | M | Medium: models | A model that agrees with our mistake |
| 5 | **Dependable tests:** a clock that the simulation moves, the retry of #544, faster stall sweep, refused scenarios (SF-06, SF-09 to SF-12) | Indirect: moved cases must not fail by chance | Low | M | Falls | Changes how every vdev test runs |
| 6 | **The S3 image in QEMU** as a CI job with the existing smoke tests (XT-01) | Low | Medium: S3-22, S3-23 | S to M | Low | Trusted beyond what it models: no SPI, I2C, PWM, task watchdog or timing |
| 7 | **Late, malformed and cut frames in `bus.sim`,** the aux's link task on the PC, an aux in the agent and ROS tests (SF-05, SF-14, D-30, D-32) | Low | High for wired sessions | M | Low | Real wires fail in other ways: HD-17, HD-18 |
| 8 | **More hardware rules in the STM32 register models,** and tests of the code that joins drivers and modules (SF-07, SF-08) | None under D-26 | Low | M | Medium | Rules come from the manual, so an unknown one stays unknown |
| 9 | **Renode for the H723 loader and update,** then go/no-go (D-28) | Low | Medium: H7-R2 to H7-R4 | M to L | High: own models, checked against boards | A wrong model costs time, as in T-3 |
| 10 | **Better use:** scenarios and board in `dev.py vdev`, debug entries, replay (SF-13) | None | None | S | Low | – |

- **CI time:** the Windows host job is the longest today, and the native job has about 400 s of room (SIM).
  QEMU would take 4 to 7 min for its four tests in sequence plus the firmware build (*estimate*, EXT), so it fits D-10 only
  beside the other jobs.
- **Later, if at all:** the FreeRTOS POSIX port for the FreeRTOS backends, a small motor model with current,
  LabWired for the S3's outputs. EXT judges them "consider".
- **Not worth pursuing:** the tools that EXT rejects, among them upstream QEMU, ESP-IDF's Linux target and Zephyr's
  `native_sim`.
- **New controllers (D-12):** a new MCU gets its portable part for free and starts with no software test of its
  platform (SF-16). No emulator runs all three example families today: LabWired
  lists them, but none was tried. Options 2, 3 and 5 help every family, 4 needs models for each, and 6 and 9 serve one
  each.

## 6. What stays on hardware

| Reason | Examples |
|---|---|
| Signals and wiring | AX-02, BX-03, `s3-main-aux-i2c-400khz` |
| Timing at the pin and clocks | S3-F4 to S3-F6, S3-21, H7-02, `aux-fixture-timing` |
| Peripherals, watchdogs, ROM | S3-25, H7-R5, AX-13, AX-19, BX-10; H7-R6 and BX-09 until the go/no-go on Renode |
| Flash and power loss | H7-R7, AX-18, `h723-install-power-cut` |
| Stacks of the real image | S3-19, H7-03 |
| Motors, servos, sensors, robot | AX-07, AX-08, RO-01, `bno055-calibration`, `mpu6050-breakout` |

Four failures have no proven cause (HD-10, HD-12, HD-19, HD-26). No software test can claim to cover them. HD-27 has its cause since D-100.

## 7. Planned phases of the neighbors

Agreed with the user on 2026-12-28 (D-29 to D-32). T3, T5 and T6 were open PRs then and go on.

| Phase | Verdict | Why |
|---|---|---|
| T3, T5, T6 | Keep | Under way. T6 is the base of T10a |
| T7, T19, T20, T21 | Keep | Tools for the user, not cases. T20 shows the vdev tests, which gain weight |
| T8 | Keep | Its shared cases on the H723 belong to the full bench run. Once T10a selects by case, few of them reach a PR (*inferred*) |
| T9a, T9b, T11, T13a, T13b | Keep | Wiring, pairs and attended checks that hold Keep cases |
| **T10** | **Split** | T10a, unwired, right after T6: no area leaves the bench without it. T10b keeps pairs and pruning |
| **T12** | **Shrink** | Without `agent` and `ros`: AX-20 is Replace |
| T14 | Keep | All fixture cases are Keep |
| T15 | Keep | Held lines of real I2C units: AX-13, HD-24 |
| **T16** | **Drop** | Difficulty 9 and six inputs, for timing inside the frames. Of the open defects only HD-19 (an F411 gone from the I2C bus) might have gained from it |
| **T17** | **Shrink** | Cutoff and park times at the aux's pins, with the present capture. Injected replies go to option 7 |
| T18 | Keep | Motor and servo |
| **`hil_automation` D** | **Shrink** | Only the UART endpoint. The fixture measures PWM and makes encoder signals already. A sensor model on wires wouldn't have shown HD-04, which came from the real sensor |

## 8. Limits of this audit

- One PC's evidence and two weeks of PRs. Classes and answers on software come from reading, not from a proof.
- The probes and trials stand for their kind of fault; they don't measure how many faults a test finds.
- Coverage by line wasn't measured. The time a person spends at the bench isn't recorded anywhere.
- Emulators ran one version each. No trial covered an aux over I2C or an update of the F411.

## Appendix: count of the scenarios

Append it to `counts.py` of [HW](audit-hardware-tests.md#countspy) after the loop that prints `AREA`, and run that script as
described there. Not merged as a tool.

```python
FOUR = {'CORE', 'SENS', 'PROTO', 'CAT'}
PORTABLE = re.compile(r'^(firmware/components/(?!.*/backend/)|protocol/|hwcaps/|aux_controller/common/|vendor/xio_fusion/)')
LISTS = re.compile(r'^firmware/targets/.*CMakeLists\.txt$')            # component lists of the targets
WIRING = re.compile(r'(^|/)(main\.cpp|CMakeLists\.txt)$')
NOT_WIRING = {334}                                                    # read by hand: its main.cpp does more than wire modules
def share(name, free, wiring=False):
    """PRs whose changed files are all free; then together with those that needed no bench run by their record."""
    ok = {n for n, (_, _, d) in got.items() if all(wiring and n not in NOT_WIRING and WIRING.search(f) or area(f) != 'BUS' and free(f) for f in d if area(f))}
    print('SHARE', name, len(ok), 'with the record', len(ok | NOT_NEEDED), f'{len(ok | NOT_NEEDED) / len(got):.0%}', sorted(ok - NOT_NEEDED))
portable = lambda f: area(f) in FOUR or PORTABLE.match(f)
share('A four areas', lambda f: area(f) in FOUR)
share('B portable code', portable)
share('C and component lists', lambda f: portable(f) or LISTS.match(f))
share('D and wiring lines', lambda f: portable(f) or LISTS.match(f), True)
share('E all but the list', lambda f: True)
share('F all but the list, wiring lines', lambda f: True, True)
# Minutes of a run by suite: hours over runs of SIM1a section 7. The H723's nightly stands for bare and fixture.
S3 = {'bare': 3.3 / 23, 'bare-bench': 7.7 / 32, 'nightly': 7.3 / 32}
H7 = {'bare': 4.5 / 46, 'nightly': 4.5 / 46 + .4 / 5, 'recovery': 3.8 / 16, 'nightly-recovery': 3.8 / 16}
cost = [60 * (S3.get(a['suite'], 0) + H7.get(b['suite'], 0)) for a, b in sel.values()]
print('MINUTES selected for a PR: median', round(st.median(cost)), 'lowest', round(min(cost)), 'highest', round(max(cost)))
order = sorted(got, key=lambda n: got[n][0]['merged_at'])
print('LIST touched, first and second half', [(len(h), sum('BUS' in at[n] for n in h)) for h in (order[:27], order[27:])])
```

Output:

```text
SHARE A four areas 6 with the record 13 25% [316, 324, 389]
SHARE B portable code 10 with the record 16 30% [316, 324, 326, 380, 389, 404]
SHARE C and component lists 14 with the record 19 36% [316, 324, 326, 329, 335, 380, 389, 390, 404]
SHARE D and wiring lines 15 with the record 20 38% [304, 316, 324, 326, 329, 335, 380, 389, 390, 404]
SHARE E all but the list 20 with the record 23 43% [299, 316, 324, 326, 329, 335, 380, 389, 390, 391, 404, 405, 477]
SHARE F all but the list, wiring lines 22 with the record 25 47% [299, 304, 316, 324, 326, 329, 330, 335, 380, 389, 390, 391, 404, 405, 477]
MINUTES selected for a PR: median 20 lowest 9 highest 29
LIST touched, first and second half [(27, 19), (26, 14)]
```
