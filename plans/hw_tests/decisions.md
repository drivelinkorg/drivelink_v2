# Hardware tests — Decisions

Decisions taken with the user, in the order taken. Append only: a change adds a
row and marks the old one "superseded by D-n". Findings (`HWT-nn`) are in
[findings.md](findings.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-27 | Approval | Flashing a wired board needs no question. *Narrowed by D-57.* |
| D-2 | 2026-12-27 | Approval | Running a wired test asks the user first, because only the user can tell whether the wiring is right. |
| D-3 | 2026-12-27 | ST-Link | ST-Link may be used for anything without approval while no motor or driver supply is connected. Option bytes are not included until the user says so; until then nobody writes them. |
| D-4 | 2026-12-27 | Release | A release needs no hardware evidence for now. No release gate is planned. |
| D-5 | 2026-12-27 | Schedule | No scheduled hardware runs. The user starts tests by hand from VS Code tasks: single tests, groups, one board, both boards, an aux pair, changed paths, or everything. *"From VS Code tasks" superseded by D-36.* |
| D-6 | 2026-12-27 | Evidence | The bench was never properly set up for the nightly, so its pass rate is not evidence about the runner. |
| D-7 | 2026-12-27 | Extensibility | Other main or aux controllers may come. Adding one must not need a copy of the tests. |
| D-8 | 2026-12-27 | Scope | Software-only CI, the vdev tests and the offline harness tests stay. |
| D-9 | 2026-12-27 | Safety | Powered motor tests stay attended. |
| D-10 | 2026-12-27 | Coverage | Tests that must use the real path keep it: OTA, ROM DFU, physical reset and power loss. ST-Link doesn't replace them. |
| D-11 | 2026-12-27 | Approval | **One wiring confirmation covers a session.** The runner stores it for one named harness. It ends when the declared wiring in the inventory changes, after 12 hours, or when the user withdraws it. Reruns inside it ask nothing. Each report records it. Sets the scope of D-2. |
| D-12 | 2026-12-27 | Approval | The fixture harness follows the same session confirmation on both mains. It replaces the unasked S3 fixture run and the H723's `--confirm-pins` for each run. |
| D-13 | 2026-12-27 | ST-Link | **Option bytes are never written**, by any tool, person's task or agent, not even after a question. Reading them is allowed. The shared SWD code refuses the write. Completes D-3. |
| D-14 | 2026-12-27 | Approval | An agent may start any run on boards with nothing wired, on the unloaded bench. For a wired run it asks the user in chat, unless the session confirmation of that harness is still valid. |
| D-15 | 2026-12-27 | Boundaries | **`hil_automation` phase E and `aux_controller` phase 12 move here in full:** the aux cases in the runner, the fixture on the aux bus (held lines, cuts, injected replies, decoding), the open aux device checks, captured timing and the powered aux acceptance. Both rows are removed there with a link to the phases here (not the recommended split). |
| D-16 | 2026-12-27 | Boundaries | `static_analysis` Q8 runs after the phases here that bring ST-Link flashing and the aux cases into the runner, as their first real use. The old script runs once beside the runner for each pair, so that a failure can be placed. |
| D-17 | 2026-12-27 | Front end | **`tools/hil.py` is the one front end.** The aux cases become pytest cases that call the present bodies of `aux_hil_bench.py`. The runner supplies locks, recovery, rerun, restore and the report. The script's own command line, report and recovery file go away once every case has moved. |
| D-18 | 2026-12-27 | Front end | The other bench programs enter the runner too: pin drive, UART link, H723 startup images. Steps that need a person become **attended** cases: listed and started the same way, but only with a person at the terminal. GUI, Pi and robot checks stay documented and appear in `hil.py list`. |
| D-19 | 2026-12-27 | Front end | **Names by purpose:** a target (`s3`, `h723`, `all`, or a pair such as `h723+f411:spi`) and a group (`core`, `safety`, `outputs`, `clock`, `update`, `recovery`, `measured`, `aux`, `uart-link`, `everything`). The old suite names go in the same PR, without aliases. The exact group list is set in the design. |
| D-20 | 2026-12-27 | Boundaries | `hil_automation` phase D (motor, BNO055 and UART emulators) stays there. |
| D-21 | 2026-12-27 | Main parity | **A board adapter for each main** supplies endpoint, reboot, pins by role, images by purpose, flash and recovery. A shared case names the capabilities it needs and runs on every main that has them. An offline test with a made-up third board holds this. |
| D-22 | 2026-12-27 | Main parity | **Everything shared runs on both mains.** Capture, test generator and mock-motor cases run only in full runs or when their code changed. Cases for hardware that one board lacks stay with their board. |
| D-23 | 2026-12-27 | Main parity | The two fixture modules are merged onto the adapter, with a channel map and stated limits for each board. Both boards are requalified once before the old file goes. This comes after the safety gaps. |
| D-24 | 2026-12-27 | ST-Link | ST-Link is the default way to flash the F411 aux, the last-resort rescue of the H723, and takes a register and crash dump into the report when a board stops answering. The H723 is still flashed by OTA before tests. Verdicts of watchdog, stall and timing cases never come from the probe. |
| D-25 | 2026-12-27 | ST-Link | Debugging the H723 and F411 from VS Code comes as a small late phase. |
| D-26 | 2026-12-27 | ST-Link | No genuine probe is bought. The two clones must do. |
| D-27 | 2026-12-27 | ST-Link | **A probe is chosen by the chip behind it.** The tool reads the unique ID through each probe and uses the one that matches the board's `device_id` in the inventory; no match, no write. It holds for equal serials, a moved cable and a single probe that is moved between boards. If the two clones can't be connected together, they are used one at a time: the runner names the board that needs the probe. |
| D-28 | 2026-12-27 | Aux | **One aux harness stays wired:** the H723 with the F411 on SPI and I2C, the S3 aux on the same I2C bus, and the fixture. Work on S3-main pairs and on the S3 aux over SPI is grouped into few wiring sessions. |
| D-29 | 2026-12-27 | Aux | **Each aux case states what it exercises.** Traffic cases (`steady`, `hello`, disarmed closed loop) run for every pair and bus, aux cases once for each aux and bus, bus-driver cases once for each main and bus. |
| D-30 | 2026-12-27 | Aux | S3 main with the F411 aux is supported, with the traffic cases only. |
| D-31 | 2026-12-27 | Aux | The fixture pulls the reset lines of both aux boards, then in a later phase SDA and SCL, open-drain through 330 ohm. The fixture protocol gains what this needs. |
| D-32 | 2026-12-27 | Run time | The clock cases run 75 s idle and 75 s under traffic on both mains. `--long` keeps 180 s. Basis: 105 recorded runs replayed with shorter windows ([planning.md](planning.md), facts); no recorded run failed, so the long run stays available. |
| D-33 | 2026-12-27 | Run time | The generic S3 image runs only the cases that memory and flash modes can change: startup, storage, stacks, clock and OTA. They run in `everything` and when code that differs between the images changed. |
| D-34 | 2026-12-27 | Run time | The UART HIL app runs only when transport code changed and in `everything`. The duplicate loop-placement case stays on vdev only. The per-case guard, the CLI processes, the source-timing and the stack windows stay as they are. |
| D-35 | 2026-12-27 | Selection | **Changed paths select in two steps:** the board from the CI path map in `tools/validation/checks.py`, the group from one table of code areas. A path that no hardware test covers is reported. The new selection is compared with the old over the last 50 merged PRs before it replaces it. |
| D-36 | 2026-12-27 | VS Code | **No tasks for hardware tests.** They appear in VS Code's built-in Testing panel. The user is considering the same for every other test of the repository. Supersedes the tasks of D-5. |
| D-37 | 2026-12-27 | Run time | A run for both mains takes one board after the other. A later phase runs them in parallel once, compares the timing results and switches if they match. Fixture cases always run one after the other. |
| D-38 | 2026-12-27 | VS Code | **Our own VS Code extension** shows and runs the hardware tests in the Testing panel through the runner (not the recommended pytest bridge). |
| D-39 | 2026-12-27 | VS Code | Unwired tests start at once when the selection is expected to take less than about 5 minutes. Above that, the extension first shows boards, number of tests and expected time, with "start" or "skip hardware". Wired tests always need the confirmation of D-11. |
| D-40 | 2026-12-27 | Approval | The wiring question comes where the run was started: a dialog in VS Code, a prompt in a terminal. An agent asks in chat and records the user's yes with a command; the report says that an agent entered it. |
| D-41 | 2026-12-27 | VS Code | **The extension is TypeScript without a build step,** in `.vscode/extensions/`. VS Code's own Node (24.22 in 1.151) runs `.ts` files by stripping the types, so only syntax that can be stripped is used, and CI checks the types. If a real extension host refuses it, the setup script compiles it instead. |
| D-42 | 2026-12-27 | VS Code | Every other test of the repository joins the panel in the last phases here: Python and vdev tests in one, C++ tests in another, each shown case by case. Nothing waits for them. |
| D-43 | 2026-12-27 | Schedule | **The private bench repository is retired:** schedule off, runner service removed, App key revoked, its open PR closed, repository archived. The user does these steps from a list. The runner loses `--build-host`, `--ci-result` and `release-check`. `status` and the panel show when each board and group last passed. |
| D-44 | 2026-12-27 | Evidence | Raw run folders stay on the bench PC. A command lists those older than 90 days and deletes them only after the user's yes; failed runs and runs that an open check names stay. The hardware log row is permanent. All reports share one format with times. |
| D-45 | 2026-12-27 | Equipment | Nothing is bought. Real power cuts stay attended cases that tell the person when to pull the plug. The bench-action interface has a power action, so a switch can be added without new tests. |
| D-46 | 2026-12-27 | Unstable cases | Issues #419, #420, #437 and #493 are solved early here, before the cases move to the new structure. No limit is loosened without a cause. The runner counts reruns for each case. |
| D-47 | 2026-12-27 | GUI | The GUI's board tests for OTA and for the link trial join the runner. The other GUI, agent and ROS checks stay documented and listed. |
| D-48 | 2026-12-27 | Approval | **A board or the fixture is confirmed for one harness at a time.** Confirming a harness withdraws every other confirmation that shares a board or the fixture with it, and the question says so. Narrows D-11: moving wires from one harness to another changes no inventory digest, so the old confirmation would have stayed valid. From the review of the plans PR, like D-49 to D-53. |
| D-49 | 2026-12-27 | Approval | **Attended and powered cases never start by accident.** Only `--attended` starts attended cases: `--ids`, `--failed`, `--changed`, `everything` and the panel's "Run All" leave them out. Their questions take an answer only from a terminal or a dialog of the extension, never from an agent or another client of the event stream. Powered cases also need a separate yes for each run. Completes D-9 and D-18. |
| D-50 | 2026-12-27 | Boundaries | Q8 compares the old aux script with the runner for the pairs of harness A. The other pairs enter the runner in T12, which compares them itself. Narrows D-16. |
| D-51 | 2026-12-27 | ST-Link | While a motor or a driver supply is declared, nothing connects to a board by SWD without the user's yes for that action: reading core registers halts the core, and motor outputs then hold their last value. Completes D-3. |
| D-52 | 2026-12-27 | Approval | Recovery after an interrupted run is never blocked by an ended confirmation: it uses the USB routes first. If it needs the fixture's reset line and the confirmation has ended, it asks. |
| D-53 | 2026-12-27 | Aux | A case that drives pins as unconnected is refused on pins of a wired harness. The H723's cases for an aux bus without a peer and an absent IMU use the pins of harness A today: they get other free pins, or are reported as not run while A is wired. |
| D-54 | 2026-12-27 | Locks | `aux_hil_bench.py` holds the F411's lock for a run with that aux, except while one of its own prompts asks the user to flash the F411. Then it takes the lock again; if another process holds it, the run fails and restores the layout. The main's lock stays held throughout. |
| D-55 | 2026-12-27 | Locks | `aux_bus_bench.py`, which every recovery hint names, takes the main's lock too. A run refuses a pending recovery record; `--restore` works with one, because recovery by hand uses it (`docs/bench.md`). |
| D-56 | 2026-12-27 | Approval | Until T9a stores confirmations, an agent asks the user in chat before each run with wired cases, on both mains. The runner itself doesn't ask for the S3 fixture. Applies D-2 and D-14 to that time. *Second sentence superseded by D-70.* |
| D-57 | 2026-12-27 | Approval | A flash needs no question only while no motor or driver supply is connected. With one declared, an agent asks first, by any route: a flash reboots the board, so its outputs restart. Narrows D-1, as D-51 does D-3. From the review of the T1 PR. |
| D-58 | 2026-12-27 | Unstable cases | **The rate search asks twice at the first baud rate** before it tries the others, in the library, so the CLI, the GUI and the agent gain too. One lost frame then costs 0.2 s, not about 1.8 s. The command loops of the tests use a 300 ms request timeout. The CLI processes stay (D-34). |
| D-59 | 2026-12-27 | Unstable cases | A test whose board disarmed because the PC paused fails at once and names the disarm reason and the longest time between two commands. It doesn't repeat the step; the runner's one rerun does, and the rerun counts show how often. |
| D-60 | 2026-12-27 | Unstable cases | The runner's H723 OTA install reboots once after the confirmation, so every case starts in an ordinary boot. For the same reason the runner reboots an H723 that already runs the image, and before it reruns another case after the recovery cases. The stack case, its baseline and its allowance stay. |
| D-64 | 2026-12-28 | Main parity | **The coverage ledger also selects.** A shared case that a board does not run yet has a gap for that board in the ledger, with the phase that closes it. A case runs on every main that has its capabilities and no gap, so the list of gaps is the parity table. The ledger counts the cases of each ID on each target, so losing one of several shows. Completes D-21. |
| D-65 | 2026-12-28 | Names | The image with fault injection keeps the name `bench` on every board; the H723's `crash` build takes it in T5. `fault` already names the H723's startup-fault image of the recovery cases. Corrects design §3. |
| D-66 | 2026-12-28 | Main parity | The raw smokes take baud rate and expected identity from the adapter in T4. Opening the USB port again after a reboot comes with T5, the first phase that runs them on the H723. |
| D-67 | 2026-12-28 | OTA | **The S3's OTA case runs in every S3 suite** with the r8-xip normal image. The runner builds the second image itself, so its options `--ota-baseline` and `--ota-candidate` go. A run that is cut off during the case brings the board back over OTA. |
| D-68 | 2026-12-28 | Selection | Until T10 replaces the path rules, changes to core, safety, the watchdog and the safety smokes pick `bare-bench` on the H723, and its `recovery` suites include the `bench` cases. Otherwise the new safety cases would run only by name. |
| D-69 | 2026-12-28 | Gate | T5 shows that each new case fails without its fault injection twice: offline on a fake board, and once on the bench with a scratch edit that is never committed. |
| D-70 | 2026-12-28 | Approval | **Every wired case needs `--confirm-pins` on both mains** until T9a stores confirmations, also the S3's fixture cases and the H723's recovery cases, which started without it. Without the flag they are reported as not run and the rest runs, so `everything` never drives a harness by itself. Supersedes the second sentence of D-56. |
| D-71 | 2026-12-28 | Order | **T5 and T6 are built at the same time on T4's open branch,** by the user's choice: both need T4's code, not its bench results. T5 merges first. T6 takes T5's branch in when T5's code is done and moves its cases to groups, before the bench part of T6. The bench parts run in the order T4, T5, T6. |
| D-72 | 2026-12-28 | Selection | `--changed` picks the same cases as `--affected` did, with the rules rewritten to groups. T10 changes the selection. `list --changed` replaces the command `affected`. |
| D-73 | 2026-12-28 | Evidence | **When a group last passed comes from its cases:** the oldest last pass among them, with the number that never passed or failed last. Partial runs and the reports from before T6 count. Completes D-43. |
| D-74 | 2026-12-28 | Approval | T6 builds the whole path of an attended question, from the case to the terminal or the extension, and tests it with a made-up case. The extension names itself with `--client vscode`; every other event client is refused. Completes D-49. |
| D-75 | 2026-12-28 | Selection | **T10 is split** (simulation/D-29). T10a brings the selection by case for the unwired cases of both mains and comes right after T6. T10b adds the wired pairs and the pruning, after T8 and T9b. Changes the place of D-35 in the order, not its content. |
| D-76 | 2026-12-28 | Aux | **T16 is dropped and T17 shrinks** to the cutoff and park times at the aux's pins, measured with the fixture's present edge capture (simulation/D-30). Malformed and cut replies go to the simulation. The parts of the open checks that this leaves without a phase stay open. Narrows D-15. |
| D-77 | 2026-12-28 | Aux | **T12 doesn't move `agent` and `ros` to the runner** (simulation/D-32). Agent and ROS see the same device on vdev; their tests get an aux layout there. The old script keeps the two cases until that has merged. Narrows D-17. |
| D-80 | 2026-12-29 | Main parity | **The H723's bare bus cases get their own pins,** clear of harness A: I2C2 on `PB10` and `PB11`, SPI4 on `PE12` to `PE14`. The SPI pins are the WeAct's TFT header, which must be empty; no other free pin reaches an SPI MISO. Settles the open part of D-53: these cases also run beside harness A. |
| D-81 | 2026-12-29 | Run time | **Full-only cases carry a marker.** Capture, test generator, mock motor and the UART app are left out of a run of named groups, which lists them as not run. `everything`, `--ids`, `--failed` and `--changed` run them. The mock motor's stall case is a safety case and always runs. Applies D-22 and D-34. |
| D-82 | 2026-12-29 | Run time | **The generic S3 image runs** the hardware smoke, core layout, identity, stacks, clock, OTA and capture cases. Capture joins the list of D-33, because its ring is in PSRAM. OTA gets an image pair of its own there. No fixture case runs on it. |
| D-83 | 2026-12-29 | OTA | **The H723 runs the OTA campaign too,** with its normal image and image B, in the group `update`. A run that is cut off during it is brought back as on the S3 (D-67). |
| D-84 | 2026-12-29 | Main parity | **On a main with one core the motor stall case proves less:** a stall of 500 ms, then Fault with LoopStalled, zero duty, ACK_FAULT and re-ARM. That the monitor disarmed and not the loop can't be shown there, because the stalled loop blocks the task that sends STATUS, and a stall over 1 s ends in a watchdog reset. Two-core boards keep the full proof. |
| D-85 | 2026-12-29 | Selection | Until T10a, `--changed` picks full-only cases and OTA on the H723 only when a short list of their own code changed. The other cases that T8 brings to the H723 join its present rules. The S3's selection changes only by D-82. Narrows D-72. |

## What these replace

The texts below are unchanged until the phase that applies the decision. Rows of a
frozen log stay as they are; the new decision is cited beside the rule.

| Decision | Replaces or changes |
|---|---|
| D-1 | `docs/bench.md` "H723 main with an aux" ("ask before every flash") and the same rule in the `/bench-run` skill; part of multi_controller/D-74 |
| D-2, D-14, D-56 | `hil_automation` design §9 (the standing approval of a qualified harness), for agents |
| D-2, D-11 | The question at every case in `aux_hil_bench.py` and "ask before every run that drives pins" in `docs/bench.md` (multi_controller/D-74) |
| D-3 | multi_controller/D-30, multi_controller/D-37 (last sentence) and multi_controller/D-39 (no probe on hand); aux_controller/D-1 ("no SWD probe"). `docs/bench.md` has no SWD rules yet. Option bytes: see D-13 |
| D-4 | `docs/development.md` "before a `v*` tag" and `docs/bench.md`: `hil.py release-check` as a release step |
| D-5 | `hil_automation` decision "Where runs execute" (nightly and dispatched runs), its design §13 and phase B1; multi_controller/D-53 ("the nightly runs both"); `docs/bench.md` "Scheduled Windows bench"; the checks `s3-scheduled-nightly` and `two-board-dispatch` |
| D-9 | Nothing: confirms the present rule |
| D-10 | Nothing: confirms the present practice |
| D-12 | `docs/bench.md` "HIL pin approval": the per-run approval of the measured H723 harness; settles the wording reported in issue #433 |
| D-48, D-52 | Nothing outside this folder: narrow D-11 |
| D-13 | multi_controller/D-77 (never without asking) becomes never. The hardware-IWDG part of the check `h723-blank-nor-and-iwdg` is dropped |
| D-14 | The approval lines of the `/bench-run` skill and the root `CLAUDE.md` "Hardware checks" ("direct tests still ask per run") for unwired boards |
| D-15 | `hil_automation` roadmap phase E, design §8.3 (last row) and its status row; `aux_controller` implementation plan phase 12 and its status row; the `phase:` of the checks that name either |
| D-16 | `static_analysis` roadmap Q8 ("depends on every other phase") gains a dependency here |
| D-17 | multi_controller/D-166 and aux_controller/D-10 where they name `aux_hil_bench.py` as the tool; its sections in `docs/bench.md` |
| D-19 | The suite names of `hil_automation` design §7 (`bare`, `bare-bench`, `nightly`, `aux-pair`, `fixture`, `recovery`, `nightly-recovery`); multi_controller/D-153 keeps its content under the name `recovery` |
| D-23 | The separate H723 fixture module of `multi_controller` phase M10b; multi_controller/D-160 (own fixture channels) stays |
| D-24 | aux_controller/D-1: ROM DFU as the F411's flash route becomes a case of its own |
| D-27 | The `--main-stlink-sn` and `--aux-stlink-sn` options of `pin_drive_bench.py` |
| D-29 | aux_controller/D-16 and aux_controller/D-21 where they name the pairs for deferred cases |
| D-31 | The hand steps of `reset`, `pair`, `sda-held`, `sda-release` and `scl-held` in `docs/bench.md` |
| D-33 | The full repeat on `generic` in `nightly` and `--generic` (`docs/bench.md`, "S3 images and suites") |
| D-35 | `AFFECTED_RULES`, `H723_AFFECTED` and the related lists in `tools/hil.py`; fixes issue #512 |
| D-43 | `hil_automation` design §13, `docs/bench.md` "Scheduled Windows bench", `docs/development.md` on the two-board workflow, `tools/tests/test_hil_workflows.py` where it guards that workflow (the rule that no public workflow uses the bench stays) |
