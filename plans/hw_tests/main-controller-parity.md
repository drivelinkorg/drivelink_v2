# Main controller parity: ESP32-S3 and STM32H723

Parity here means equivalent coverage of shared behavior, not identical tests.
Case IDs are from the [inventory](test-inventory.md).

**Short answer.** The two boards run the same core, modules and host contracts,
but one pytest case (`test_conformance_pinless`) is shared between them. The S3
is deep on core and safety behavior; the H723 is deep on update, rollback and
boot recovery. The split comes from how the cases reach the board, not from what
the MCUs can do.

## Coverage matrix

Depth: **full** automated case, **part** weaker or indirect, **hand** script or
procedure outside the runner, **none**.

| Behavior | S3 | H723 | Shared code? | Assessment |
|---|---|---|---|---|
| Descriptor conformance, pinless types | full S3-16 | full H7-04 | yes | Parity |
| Conformance, GPIO types | full S3-17 | part: only the types in H7-05/06 | yes, pins differ | Gap. `_conformance.py:860` refuses every mode but `pinless` |
| Core config, SAVE, REVERT, layout | full S3-01, 03, 06 | part, through conformance | yes | Gap, moderate: storage differs (NVS against littlefs on NOR) |
| Name and identity | full S3-06 | none | yes | Gap, small |
| Diag and time protocol answers | full S3-02 | part H7-01, H7-02 | yes | Covered indirectly |
| Arm, disarm, command timeout on a mock | full S3-04, S3-09 | part H7-05 (real modules) | yes | Gap, moderate: a safety rule on another scheduler |
| Loop stall cutoff | full S3-24, 26 | none | logic yes, timer ISR no | **Gap, high** |
| Task or IWDG watchdog reset, crash record | full S3-25 | part: H7-R6 sees the loader's hold; `crash` and `starve` by hand | record format yes | **Gap, high** |
| Crash loop enters safe mode | full S3-23 | part: loader hold H7-R6 | differs by design | Policy differs; the core's safe mode on the H723 is untested |
| USB or link loss disarms | not applicable to UART; timeout S3-04 | hand BX-11 | no | H723-specific; needs admin rights on the PC |
| Clock model | full S3-21 | full H7-02, also under traffic | yes | H723 deeper: S3 has no traffic run |
| Command sources and link timing | full S3-05 | none | yes | Gap, moderate |
| Capture, test generator | full S3-07, 08 | none | yes | Gap, moderate: timing and memory differ |
| Loop placement | full S3-18 | not applicable (one core) | – | Legitimate difference |
| Stack floor and baseline | full S3-19, 27, observed after load | full H7-03, one sample | yes | Method differs. H7-03 depends on the boot it runs in ([#419](https://github.com/drivelinkorg/drivelink_v2/issues/419)) |
| Motor PWM and encoder paths, no load | full S3-10 | full H7-05 | module yes, driver no | Parity |
| Timer and channel allocation | full S3-11, 13 | full H7-06 | no | Parity by platform-specific tests |
| Servo path, slew, park | full S3-12 | part: H7-F3, H7-06 | module yes | Gap, small |
| Absent IMU on I2C | full S3-14 | none | module yes, bus driver no | Gap, moderate: the STM32 I2C error path has no HIL case |
| Aux bus, no peer | full S3-15 | hand BX-01 | module yes, driver no | Gap; the script already supports `--main h723` |
| Link rate trial | full S3-20 | hand BX-06 (UART link) | yes | The rate applies to the UART link only |
| Raw UART transport | full S3-28 | hand BX-06 | no | Platform-specific |
| OTA to a new image | deferred S3-22 | full: every runner flash, H7-R1 to R7 | engine yes, backend no | **Gap on the S3** (HWT-24) |
| Install or rollback interrupted by reset | none; check `s3-interrupted-runs` | full H7-R2, R4 | no | Different mechanisms; the S3 relies on ESP-IDF's rollback |
| Install interrupted by power loss | none | none; check `h723-install-power-cut` | no | Gap on both |
| PWM, servo, encoder, reversal, disarm, watchdog, clock (measured) | full S3-F1–F8 | full H7-F1–F9 | intent yes | Parity in intent, two copies (HWT-03) |
| Recovery from a stall by an external reset | full S3-F9 | none | no | Small; the reset line exists |
| Pin drive registers | hand BX-02 | hand BX-02 | module yes | Parity, by hand |
| Generic image | full, whole suite repeated | not applicable | – | See HWT-11 |
| GUI and agent with a device | hand | none recorded for most | yes | Gap, small |

## Differences in method for the same intent

| Topic | S3 | H723 | Justified? |
|---|---|---|---|
| Marker | Default `boards=('esp32s3',)` (`conftest.py:286`) | Must be opted in | No. A new case is S3-only unless its author acts |
| Endpoint | `endpoint_for` → `as_endpoint(protocol_port)` → `Device` | `CdcDevice` finds the port again after each reboot | The need is real; the branch sits in each case instead of in the fixture |
| Raw-protocol smokes | Open `--port` at 921600, S3 identity asserted (`smoke_core_firmware.py:50`) | Not usable | Only the port open and the identity check are UART or S3 facts |
| Marker limits | Any image, pool allowed | `normal` image, `bare` or `bare`+`fixture`, no pool (`conftest.py:292`) | Partly. No H723 `bench` image is wired into the runner, though a `crash` image exists |
| Fault evidence | Crash record over the link | Same record, plus LED codes read by eye or by the fixture | LED is needed only when the app cannot run |
| Flash | esptool slot write, 14 s | OTA 26–37 s, or 2 s when unchanged | Yes. OTA also tests the update path |
| Pin approval | Standing for the qualified S3 fixture in practice | `--confirm-pins` per run | Policy, not technology ([automation](automation-audit.md)) |
| Selection filter | Per-area `-k` terms (`AFFECTED_RULES`) | None: always the whole suite | No (HWT-08) |
| Time under load | Not run | 0 overruns required | Worth having on both |

## Why the split exists

1. **History** (inferred from the logs and phase plans). The HIL suite was
   written for the S3 before the H723 port. The H723 phases M7 to M10 added
   their own files so the S3 suite stayed untouched, as each phase needed to
   prove its own hardware.
2. **Board choice is spread out.** `conftest.py` compares the kind in at least
   eight places; `inventory.py` holds 71 lines naming the H723, `bench_fw.py`
   163, `hil.py` 95.
3. **The transport leaks into cases.** 12 case files build the endpoint
   themselves.
4. **Injected-fault images were built twice**, as the S3 `bench` overlay and as
   the H723 `--startup-test` modes, with different names and entry points. The
   H723 `crash` mode already adds `BenchCrash` and `BenchStall`.

## Significance

Not every gap is a defect. The ones that matter most, in order:

1. **Stall, watchdog and crash paths on the H723.** They are safety behavior
   whose platform half (TIM5, IWDG, FreeRTOS port) exists only on this MCU. The
   native tests cover the logic with fakes. The hardware log shows they passed
   by hand in the bring-up phases, so the risk is regression, not absence.
2. **S3 OTA on real flash.** A shipped update path with a hardware case that
   ordinary runs always defer.
3. **STM32 I2C error paths.** The aux harness found a real I2C recovery overrun;
   no bare case would find the next one.
4. **Core storage and safety smokes on the H723.** Shared logic, different
   storage and scheduler.

Capability differences that justify separate tests: loop placement (two cores),
MCPWM/LEDC allocation against shared STM32 timers, UART against USB CDC, slot
OTA with ESP-IDF against the external-NOR loader, the PSRAM image variants.

## Adding a third main controller

What a new main MCU would touch today (verified by the places that name a kind):

| Area | Work | Reusable as is |
|---|---|---|
| `inventory.py` | Kind, USB IDs, pin rules, allowed tags, one-board-per-kind rule (line 342) | Lock and port-resolution model |
| `bench_fw.py` | New flash and recovery route | OTA client path |
| `hil.py` | Kind checks, affected rules, suites, restore and recovery | Selection, reports, reruns |
| `conftest.py` | Allowed boards, marker limits, device creation, guard | Deferral, evidence |
| Cases | Every shared behavior rewritten or opted in one by one | Conformance; the smoke bodies |
| `fixture/` | New lines or a channel map, protocol change | Capture engine, host client |
| Locks | One new lock name | Yes |

A rough estimate (**inferred**): the H723 needed about 2,000 lines of
board-specific cases and helpers on top of the runner changes. Most of the
measured and core cases would be written a third time under the present
structure. The main cost is the missing seam between *behavior under test* and
*board adapter* (HWT-02).

## Solution directions (none selected)

| Direction | Benefit | Cost and risk |
|---|---|---|
| A. Opt existing S3 cases into the H723 one at a time | Smallest change; each step adds coverage | Keeps the kind branches; the third board repeats the work |
| B. A board adapter (endpoint, reboot, pins by role, images by purpose, capabilities) used by all cases, with markers naming *required capabilities* | New boards supply one adapter; coverage gaps become visible as capability misses | Touches the harness that guards the bench; needs the offline tests to hold behavior fixed |
| C. One shared case list with per-board expected values | Makes criteria differences explicit | Values files can hide a weakened check |
| D. Leave platform suites separate and add only the high-value gaps | Least refactoring | Duplication and drift continue |

B and C combine. Whatever is chosen, cases for timers, storage backends and
loaders should stay platform-specific.
