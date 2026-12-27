# Unattended testing audit

What runs without a person, what doesn't, and why. Case IDs are from the
[inventory](test-inventory.md). ST-Link details are in the
[ST-Link assessment](stlink-assessment.md).

**Causes:** `T` technical limit, `S` safety requirement, `P` approval policy,
`Q` equipment, `A` missing automation, `H` historical decision, `W` wiring.

## Status by group

| Group | Status | Intervention and when | How often | Cause |
|---|---|---|---|---|
| S3 bare, bench image, UART app | Unattended | None after the bench is declared bare | – | – |
| S3 fixture suite | Unattended once qualified | Wiring, once | Per rewiring | W |
| S3 OTA (S3-22) | Partial | Supply two images by hand | Per run | A |
| H723 `bare`, `recovery` | Unattended | Fixture reset and LED wired once | Per rewiring | W |
| H723 `fixture`, `nightly` | Partial | `--confirm-pins` before each run | Per run | P |
| Wired aux, every case | Partial | Continuity confirmation at start | Per run | P, A |
| Wired aux, F411 firmware | Partial | BOOT0 + NRST to flash | 1–4 per session | H, A |
| Wired aux, electrical cases | Partial | Hold or cut lines; capture | Per case | Q, A |
| Aux recovery (AX-19) | Mostly manual | DFU erase, cable swap, BOOT0 timing, 3 meter readings | Per run | W, Q |
| Pin drive bench | Partial | 2 prompts; approval | Per run | A, P |
| H723 UART link bench | Partial | K1 gesture ×2 in step b6 | Per run | W |
| H723 startup images | Manual | Flash, read LED codes by eye | Per image | A |
| F411 hang image | Manual | DFU by buttons, twice | Per run | H |
| H723 USB-loss disarm | Partial | Admin rights for `pnputil`, approval | Per run | P |
| Power cuts | Manual | Pull USB at a set moment | Per cut | Q |
| Powered motor, servo, robot | Manual | Presence at the cutoff, polarity, stands | Per run | S |
| Sensors | Manual | Attach, tilt, calibrate | Per run | Q, T |
| GUI and agent bench tests | Partial | Set variables, lend the port to WSL, second machine | Per run | A |
| Recovery of an interrupted run | Mostly unattended | `hil.py recover`; K1 or BOOT0 if the H723 doesn't answer and has no fixture binding | Rare | A, W |

## By intervention

| Intervention | Where | Why it needs a person | What could remove it | Extra needs |
|---|---|---|---|---|
| S3 reset | – | Not needed: UART lines, fixture EN | – | – |
| H723 reset | Direct procedures | Not needed under the runner: fixture NRST | ST-Link as a second route | Probe |
| F411 reset | AX-04, 15, 16, 18; BX-03 | The script asks for a hand, although the main already drives the same NRST net (PD10) | The main's reset line, ST-Link, or a fixture line | See note 1 |
| S3 aux reset | AX-04, 15 | Same | The aux's UART control lines, the main's line | – |
| BOOT0 on the F411 | Flash; AX-19 | No software DFU request (F411); active-high, not wired | ST-Link removes it for flashing; the wired `boot0` line for AX-19 | Pull-down and one wire |
| K1, BOOT0 on the H723 | BX-06, BX-09, last-resort recovery | Active-high; the fixture never drives 3.3 V | Double NRST already covers holds; ST-Link covers a dead app; a transistor or analog switch covers the K1 test itself | Small board |
| Flashing | F411; H723 startup images | F411: aux_controller/D-1 chose ROM DFU. H723: images outside the runner | ST-Link; runner support for the images | Probe |
| Fault injection, bus | AX-10, 11, 13 | A finger on the wire | Fixture as bus tap (`hil_automation` phase E), or open-drain fixture lines on SDA and SCL | Fixture firmware, wires |
| Fault injection, firmware | BX-09, stall, crash | Images exist; no case reads the result on the H723 | Runner cases that read the crash record; ST-Link to read RAM | – |
| Power cycling | AX-16, `h723-install-power-cut` | No switched supply | A per-port-switching USB hub or a load switch driven by the fixture | New equipment; F411 also powered by its bus wires, see note 2 |
| Waveforms | 19 pending aux runs | No scope or logic analyzer in the loop | Fixture capture for digital timing; a scope only for analog edges | Phase E |
| Meter readings | AX-06, AX-19 | Prompt asks for a level | A main's GPIO input or a fixture `ReadOnly` line can read it | One wire each |
| Register and memory reads | Pin drive, stacks, `selftest` | Automated in one script, ad hoc elsewhere | A shared SWD reader | Probe |
| Test configuration | Inventory edits when wiring changes | A file edited by hand | Named bench profiles | – |
| Wiring | Every harness change | Physical | Keep both harnesses wired where pins allow; a declared and *electrically checked* wiring state | Pin budget |
| Pin approval | See below | Policy | Policy decision | User |
| Restore | All runner suites | Automatic | – | – |
| Diagnosis and rerun | After failure | One automatic rerun; then reading logs | Capture registers, crash record and LED at failure time | Probe |

1. For AX-04 and AX-18 the test wants an *unexpected* reset, unknown to the main.
   Pulsing NRST from the main changes that. ST-Link or a fixture line keeps it
   external. A retained bench session replaced the press by an ST-Link reset and
   `update` passed (hardware log, 2026-12-26, X5 B4).
2. Power-up needs PORRSTF. An NRST or debugger reset does not set it.

## Approvals

| Rule | Purpose | Observation |
|---|---|---|
| Standing approval for unconnected pins | Nothing can be damaged | Works; the reason most S3 runs are unattended |
| S3 measured fixture runs without asking; H723 asks each run | Protect newly wired pins | Same instrument, same supply state, both now qualified. The difference is history, not risk (**inferred**). The S3 wording is reported in [#433](https://github.com/drivelinkorg/drivelink_v2/issues/433) |
| Wiring confirmation at every aux run | Miswired outputs can fight | Asks for the same fact again when nothing was touched. No record of "wiring verified at, unchanged since" |
| Agents ask before each flash, pin drive or reset | Shared physical bench | For unloaded boards the runner already checks more than the question does |
| Powered motor, cutoff in reach | Injury, damage | Must stay |
| Option bytes | A wrong write can lock the chip | Must stay |

**Direction given** ([user, 2026-12-27](open-questions.md#answered-by-the-user-2026-12-27)),
for this bench without motors:

- Flashing a wired board needs no question.
- ST-Link use needs no question, whatever it does. Option bytes are not settled.
- A wired test run asks first, because only the user can tell whether the wiring
  is right.

The third point sets the limit: wired suites can run hands-free *after* one
confirmation, not start by themselves. The rules in `docs/bench.md` and the
bench-run skill still say more must be asked, until they are changed.

## Who has to be present, by stage

| Stage | S3 | H723 | F411 aux | S3 aux |
|---|---|---|---|---|
| Wire | once | once | per pair change | per pair change |
| Approve | no | fixture runs | yes | yes |
| Flash | no | no | **yes** | no (esptool), not in the script |
| Run | no | no | **yes** | **yes** |
| Judge | no | no | when a waveform is asked | same |
| Restore | no | no | **yes** (flash) | no |

## What could be unattended with present equipment

*Assessment, not a plan.* Assumes the harness stays wired and unloaded. Rows marked
† are wired: hands-free after the user confirms the wiring.

| Can become unattended | Needs |
|---|---|
| H723 fixture suite † | One confirmation in place of a flag for each run |
| AX-02, 06 (without the meter step), 17, 18 on H723 × F411 † | ST-Link for flash and reset |
| AX-02, 06 on H723 × S3 † | Prompts moved to the start |
| H723 `crash`, `starve`, `tim5-stall`, `late-start`, `selftest` | Runner support; LED by the fixture, or RAM by ST-Link |
| F411 hang image | ST-Link |
| S3 OTA | Runner builds two images, as it does for the H723 |
| `h723-loader-pairing`, most of `h723-runner-recovery` | ST-Link to write old loaders and recover |

## What stays attended

- Powered motor, servo and robot tests: safety.
- Real power loss, until supplies can be switched.
- Analog edges: a scope.
- Sensors that must be moved.
- The K1 gesture as a user feature, unless a switch is added.
- The human part of GUI checks.
- First wiring and its verification.
