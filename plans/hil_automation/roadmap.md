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

Phases run with `/phase hil_automation` under the shared
[agent workflow](../../docs/agent-workflow.md); what HIL automation adds
(fixture-protocol and harness rules, bench and test traps, related
initiatives) is in [workflow.md](workflow.md).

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

## Phase D — UART endpoint (F7)

- The fixture becomes the other end of the S3's UART for the real pin-change trial (Runtime
  settings 5b). It drives a new TX pin, so its pins must be in `harness.roles`.
- The plant emulator (D1) and the BNO055 target (D2) are dropped: motor and sensor models grow in
  the simulation (simulation/D-31).
- Gate: the native tests of the fixture code, `uart-pin-change` as a case of the runner, and one bench
  run of it logged. There is no nightly any more (hw_tests/D-5).

**Depends on:** C2.

**Notes from earlier phases:**
- From hw_tests: T15 and T17 want free fixture pins. This phase needs only `GP16`/`GP17`;
  `GP12`/`GP13` can go to them; the fixture's firmware and its docs still reserve these for
  the dropped I2C target. The [pin plan](../hw_tests/phase-t9a.md#the-pin-plan) (hw_tests/D-80) leaves this phase `GP16` and `GP17`, but
  T17 captures the SPI CS on `GP16`, and T15 may put a switch on `GP17`. So its wires are never fitted together with T17's.
- From C2b: Harness v1 is wired and qualified in `C:\hil\bench.local.toml`
  (`revision = "v1"`, `tags = ["bare", "fixture"]`, bare `pwm=6`, `dir=7`,
  `imu_sda=8`, `imu_scl=9`, `fixture_roles = {pwm=39, dir=40, servo=16,
  enc_a=17, enc_b=18}`, 14 eligible `motor_smoke.POOL_PINS`).
- From A2, Windows serial traps the harness must handle: the first open
  after a flash resets the board and loses the first command; status frames
  queue up on the CH343, so never time anything with host clocks; opening
  native USB with DTR/RTS active can trigger `ESP_RST_USB`, so open any aux
  console capture (`COM5`) with DTR/RTS inactive.
- From code_duplication X8: a fixture message is now a payload struct whose
  members are in wire order, its bytes in `test_codec.cpp`, and one
  `answer<Request>()` line in `main.cpp`
  ([Adding a message](../../fixture/README.md#adding-a-message)). A stream
  message is sent like `trySendBulkFrame()`.

## Phase E — moved

The aux bus tap and fault injection moved to the hardware tests initiative on 2026-12-27
(hw_tests/D-15): held lines in [T15](../hw_tests/roadmap.md#t15--the-fixture-holds-aux-lines),
cutoff timing in [T17](../hw_tests/roadmap.md#t17--captured-cutoff-timing). Decoding was dropped
(hw_tests/D-76), and injected replies went to the simulation (simulation/D-30).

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
