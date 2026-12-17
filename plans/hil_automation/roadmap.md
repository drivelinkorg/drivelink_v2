# HIL automation — Roadmap

How the [design](design.md) gets built: phases A to E, each built as one or
more PRs into the `hil_automation` feature branch, then one promote PR.
A1–B1 reached `main` with the early `aux_controller` promote on 2026-12-10;
from C1 on, read "`hil_automation`" below as `main` (branch from it, PR into
it, no sync PR).
The phase table is in [status.md](status.md), the decisions in
[decisions.md](decisions.md), and each phase's progress, results and handoff
in its PR description. Notes for a later phase go in that phase's section
below. Handoffs written before 2026-12-14 are frozen in
[handoffs.md](handoffs.md).

This file gives each phase its **scope**, **gate** and **dependencies**.
When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md` in this folder, linked from its section here, in
that phase's own PR.

---

## Workflow

1. **Start.** Branch `hil_automation-phase-<id>` from the latest `origin/main`
   (no sync PR). Then read only:
   1. the phase's row in [status.md](status.md) and the rows it depends on;
   2. this phase's section below, with its notes, and the Continuity
      section;
   3. the sections of the [design](design.md) it implements, and the
      [decisions](decisions.md) that bear on it;
   4. the PR descriptions of the phases it builds on (for phases merged
      before 2026-12-14, their section in [handoffs.md](handoffs.md));
   5. every `CLAUDE.md` on the paths the phase touches.

   A phase that needs an earlier phase's code starts only after that phase
   is merged.
2. **Plan with the user.** Before any code, agree the phase's detailed plan,
   a few questions at a time, with options and a recommendation. Record it
   once in `phase-<id>.md` in this folder (for example
   [phase-c2b.md](phase-c2b.md)), linked from the phase's section below:
   files, ordered steps with the tests for each, the gate, bench runs and
   exit criteria. Then push the branch and open a **draft PR**: its
   description is the phase's record from then on.

   A phase over about 4000 changed lines splits into sub-phases (`C2a`,
   `C2b`, …). Each sub-phase has its own branch, draft PR and status row.
3. **Build.** Implement step by step. Tests land with the code they test,
   and pure logic gets native or unit tests. New components get a README,
   and affected READMEs and docs are updated in the same PR. Progress is
   ticked in the PR description's step list, not in the repo.
4. **Check.** CI is the gate (the `ci:full` label for a full run when
   needed); iterate locally with `--only` and `quick`, at zero warnings, and
   run the phase's bench runs. Missing hardware makes a check deferred:
   record it in the [hardware checklist](../hardware-checklist.md). Each
   actual run gets one short row in the [hardware log](../hardware-log.md);
   the numbers go in the PR description.
5. **Close.** Write the validation results and the handoff into the PR
   description, set the status row to `in review` in the last commit, and
   mark the PR ready for review, naming what ran locally and what is left
   to CI. Stop for the user before the next phase.

Design changes found along the way are made in [design.md](design.md) in the
same PR and named in the PR description. Ask first before changing a safety rule, the
DriveLink wire or the fixture protocol, as the root `CLAUDE.md` requires.

## Continuity

- **Inside a phase.** The draft PR's description holds the step list,
  ticked as steps finish, and says what is half done when a session stops.
  A session that stops mid-step commits its work in progress (never a
  stash) and pushes it. `phase-<id>.md` changes only if the user agrees a
  change to the plan.
- **Across phases.** The PR description's handoff tells later phases:
  - what they can use, with links to the READMEs,
  - known limits,
  - deviations from the design.

  A note for a specific later phase goes in that phase's section below, in
  the PR that learned it.
- **Bench state.** Each phase that touches the bench leaves the
  [board state](../hardware-checklist.md#board-state) current.
- **All phases.**
  - Nothing in the repo may be named `aux`, with or without an extension:
    Windows reserves the name.
  - Aux Phases 9–12 and multi-controller phases also PR into `main`; expect
    conflicts in `host/test/aux_*`, `tools/validate.py` and `docs/bench.md`.
  - Neither main MCU keeps a text console (multi-controller D-38): stack
    gates read `GetTaskStats` over the link, and only `aux_console`
    remains. `hil.py --board` selects one main-board inventory entry per
    run; the private nightly runs both boards at one SHA and resolves
    `main` for scheduled runs.
  - Keep `-p no:pytest_embedded` in `host/test/hil/pytest.ini` (or set
    `PYTEST_DISABLE_PLUGIN_AUTOLOAD=1`). On Windows, Debug host binaries
    need `C:\Qt\Tools\mingw1310_64\bin` on `PATH`.
  - `wsl_serial.py run` takes a COM port away from Windows while it is
    lent: the lock must cover it.

---

## Phase A — Harness, runner and bare-board automation (no new hardware)

Expected to split into four sub-phases.

**A1 — Bench library.** Detailed plan: [phase-a1.md](phase-a1.md).
- `host/test/bench/` with `cli`, `endpoints`, `vdev`, `layout`, `console`,
  `stacks`, `wait` and `evidence` (design §4).
- Unit tests with a fake CLI.
- Move the shared plumbing of `hardware_smoke`, `capture_smoke`,
  `testgen_smoke`, `imu_smoke`, `loop_affinity_smoke`, `time_smoke`,
  `identity_smoke`, `aux_bus_bench` and `aux_hil_bench` onto it. Their
  command lines stay the same. The scripts import shared helpers directly.
- Use `unittest` in A1. Confirm or provision pytest for the A2 CI gate.
- Gate: `host-win` and `host-linux` (the vdev CTests still pass), `gen`,
  `native`, and the bare-board run of each moved script once, by hand,
  logged.

**A2 — pytest harness and inventory.** Detailed plan: [phase-a2.md](phase-a2.md).
- `host/test/hil/`: the `conftest`, the `hil` marker, the fixtures and
  `--target vdev|bench` (design §5).
- `bench.local.toml` parsing and `docs/bench.example.toml` (§6).
- The bench lock.
- The scripts of design §8.1 as harness tests, with the uart_comm suite
  under `hil-app`.
- A `host-hil-vdev` CTest. Retire separate vdev CTests as they become
  covered.
- Gate: `host-win`, `host-linux`, `gen`, `native`, and the harness's bare
  suite run by hand at the bench with `pytest --target bench`, logged.

**A3 — Runner, evidence and the rule change.** Detailed plan: [phase-a3.md](phase-a3.md).
- `tools/hil.py` with `run`, `status`, `lock`, `review` and `log` (§7):
  - suites,
  - preflight,
  - image handling through `bench_fw.py`, which gains a `hil-app` mode,
  - rerun once,
  - restore and the bench-refusal check,
  - `report.json`,
  - the stack gate with `stack_baseline.json`,
  - log drafting.
- Checklist IDs and `Automated by:` lines for what the bare suite covers.
- **Safety rule text** in the root `CLAUDE.md` and `docs/bench.md`
  (design §9), agreed with the user in this PR.
- `validate.py --only hil-unit` for the harness's and runner's own unit
  tests, in `quick` and a CI job.
- `docs/development.md` gets "Automated bench runs" and updates its
  "Hardware" bullet.
- Gate:
  - `gen`, `native`, `host-win`, `hil-unit`.
  - `hil.py run --suite bare-bench` passes twice in a row unattended.
  - A deliberately low stack baseline trips the gate.
  - The drafted log row matches the run.

**A4 — Conformance and affected selection.** Detailed plan: [phase-a4.md](phase-a4.md).
- The descriptor-driven conformance test (§8.2) on vdev and the bench.
- The exclusions list with reasons.
- `--affected` selection.
- The `docs/adding-a-module.md` step.
- Gate: as A3, plus the conformance run on both targets.

**Depends on:** nothing. **Exit:** one command runs the bare-board suite
unattended and drafts the log row.

## Phase B1 — Nightly and dispatched runs

Detailed plan: [phase-b1.md](phase-b1.md).

- `.github/workflows/hil.yml` in the private control repository, on its self-hosted Windows runner (design §13):
  - `schedule` at 04:17 IST after qualification and `workflow_dispatch` with `ref` and `sha` inputs,
  - the `bench` concurrency group,
  - "bench busy" skips,
  - the artifact upload,
  - the PR comment.
- Runner setup documented in `docs/bench.md`: service account, labels,
  repository Actions settings.
- A `tools/tests` check that public workflows cannot name `drivelink-bench`.
  The private workflow tests enforce its trigger and runner label rules.
- Gate:
  - A dispatched run on a branch produces the artifact and the comment.
  - A run while the lock is held skips.
  - Three consecutive scheduled runs with complete coverage, reviewed evidence,
    and verified normal restoration. A genuine firmware failure counts toward
    runner reliability. Log them.

**Depends on:** A3. A4 is not required.

## Phase C — Fixture v1 (F1–F4) and harness v1

Expected to split into C1 (firmware skeleton) and C2 (capabilities).

**C1.** Detailed plan: [phase-c1.md](phase-c1.md).
- `fixture/`, a Pico SDK project, with its `CLAUDE.md` and README.
- The host protocol and `fixture/docs/protocol.md` (§12.2).
- HELLO.
- Open-drain reset and boot lines.
- The self-qualification loop.
- `host/test/bench/fixture.py`.
- The `fixture` validate check and CI job, and native tests for the codec.
- Harness v1 wiring (§12.5), approved before anything is wired, and
  documented in `docs/bench.md`.

**C2a.** Detailed plan: [phase-c2a.md](phase-c2a.md).
- Fixture Protocol v2 (`fixture/docs/protocol.md`, `kProtocolVersion = 2`) and `FixtureClient` v2.
- Edge-timestamp capture (`pio0` `30.0 MHz` = `33.33 ns/tick`, cycle-locked SMs, DMA ring, overflow tracking, on-fixture `ChannelSummary` + `0x81` bulk stream).
- Firmware-enforced GPIO read/drive guards (`PinPolicy`).
- Quadrature + glitch generator (`pio1` `150 MHz` = `6.67 ns/tick`, `TXSTALL` detection, safe Hi-Z teardown on disconnect/reset).
- `LoopPinOps` `GP0` handoff guard + native test; expanded `SELF_QUAL` (4 PWM + 2 quad + `10 ms` `clk_sys` check) + per-run `GET_CLOCK` host sanity check.

**C2b.** Detailed plan: [phase-c2b.md](phase-c2b.md).
- Harness v1 signal wiring (`GP6–10` → S3 `39, 40, 16, 17, 18` via `330 Ω`), qualified wired `harness.roles`, and lock ordering (`bench.lock` → `fixture.lock`).
- Fixture tests:
  - PWM frequency and duty sweep,
  - servo pulse and period (S5-2),
  - time from DISARM to safe outputs (`≤ 10 ms` explicit DISARM; `[98 ms, 115 ms]` active window for `watchdog_ms = 100 ms`),
  - the reversal rule,
  - encoder count, direction, rate, overflow and glitches.
- Fixture-driven reset replaces manual reset prompts.
- The `fixture` suite joins `nightly`.

**Gate:**
- Self-qualification passes (intra-Pico PWM-to-PIO + `10 ms` `clk_sys` checks prove the capture path and `PLL_SYS` ratio have no systematic error, not the crystal frequency itself) plus per-run `GET_CLOCK` host sanity check (`±0.5%` over `≥ 60 s`).
- One-time cross-board comparison of S3's independent 40 MHz crystal PWM/servo outputs against the Pico 2's 12 MHz crystal capture agrees within `< 0.2%` frequency and `< 1 µs` pulse width, logged — replaces the external oscilloscope comparison until a scope or logic analyzer is on the bench.
- Encoder counts match the generated quadrature.
- An EN reset recovers a board stalled with `bench-stall`.
- Checklist items closed by automation are marked.

**Depends on:** A3. B is not required.

## Phase D — Emulators (F5–F7)

- **D1, plant emulator.** A DC motor model (gain, time constant, friction,
  counts per revolution) reads PWM and DIR and drives quadrature. Tests:
  - closed-loop velocity and position tracking,
  - testgen step and chirp,
  - Tune and plant identification against known parameters,
  - `--stall` with the encoder stopping.
- **D2, BNO055 I2C target.** A register model with faults (NACK, clock
  stretch, held lines, bad data). Tests:
  - IMU signals and #136 scaling,
  - missing and late sensor,
  - calibration save and restore.
- **D3, UART endpoint.** The Runtime settings 5b real pin-change trial. It
  drives a new TX pin, so its pins must be in `harness.roles`.
- Gate: each emulator's native model tests, its fixture tests in the
  nightly, and one bench run of each logged.

**Depends on:** C2.

**Notes from earlier phases:**
- From C2b: Harness v1 is wired and qualified in `C:\hil\bench.local.toml`
  (`revision = "v1"`, `tags = ["bare", "fixture"]`, bare `pwm=6`, `dir=7`,
  `imu_sda=8`, `imu_scl=9`, `fixture_roles = {pwm=39, dir=40, servo=16,
  enc_a=17, enc_b=18}`, 14 eligible `motor_smoke.POOL_PINS`).
- From A2, Windows serial traps the harness must handle: the first open
  after a flash resets the board and loses the first command; status frames
  queue up on the CH343, so never time anything with host clocks; opening
  native USB with DTR/RTS active can trigger `ESP_RST_USB`, so open any aux
  console capture (`COM5`) with DTR/RTS inactive.

## Phase E — Aux bus tap and fault injection (F8)

- The fixture taps the Phase 7 S3↔S3 SPI and I2C harness, or sits between
  the boards on it. It decodes cyclic and packed frames and injects faults:
  - SDA or SCL held,
  - the request cut,
  - a malformed peer reply before a healthy one.
- The four Phase 12 digital-fixture checklist rows become automated tests.
  `aux_hil_bench` checkpoints become fixture actions where the harness
  allows.
- From M11, run the deferred H723 teardown and restart checks and the
  `sda-held`, `sda-release`, `scl-held` and `request-cut` cases on the
  M11 aux harness with per-run approval. Use the
  [hardware checklist](../hardware-checklist.md#m11-h723-buses-with-the-s3-aux)
  for pass criteria.
- The RP2350 replaces the STM32H723 in the aux Phase 12 plan (decided
  2026-12-10, recorded in both plans and design §12.5).
- Gate: fixture qualification at 10 MHz SPI and 100/400 kHz I2C, the four
  rows passing in the nightly, and a log entry.

**Depends on:** C2, and the aux Phase 7 harness.

## Promote

Merge `hil_automation` into `aux_controller`, or into `main` if
`aux_controller` has been promoted by then. Before the merge:

- Update the private workflow to resolve and test the protected promoted branch.
- Remove anything temporary named in status.
- Update `docs/development.md` and `docs/bench.md`.
- Run the full gate.

Done early on 2026-12-10: `hil_automation` merged into `aux_controller`
(#220), which was promoted into `main` (#221). The private workflow
resolves `main` since drivelink-hil-ops#1.
