# Hardware tests — Decisions

Decisions taken with the user, in the order taken. Append only: a change adds a
row and marks the old one "superseded by D-n". Findings (`HWT-nn`) are in
[findings.md](findings.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-27 | Approval | Flashing a wired board needs no question. |
| D-2 | 2026-12-27 | Approval | Running a wired test asks the user first, because only the user can tell whether the wiring is right. |
| D-3 | 2026-12-27 | ST-Link | ST-Link may be used for anything without approval while no motor or driver supply is connected. Option bytes are not included until the user says so; until then nobody writes them. |
| D-4 | 2026-12-27 | Release | A release needs no hardware evidence for now. No release gate is planned. |
| D-5 | 2026-12-27 | Schedule | No scheduled hardware runs. The user starts tests by hand from VS Code tasks: single tests, groups, one board, both boards, an aux pair, changed paths, or everything. |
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

## What these replace

The texts below are unchanged until the phase that applies the decision. Rows of a
frozen log stay as they are; the new decision is cited beside the rule.

| Decision | Replaces or changes |
|---|---|
| D-1 | `docs/bench.md` "H723 main with an aux" ("ask before every flash") and the same rule in the `/bench-run` skill; part of multi_controller/D-74 |
| D-2, D-11 | The question at every case in `aux_hil_bench.py` and "ask before every run that drives pins" in `docs/bench.md` (multi_controller/D-74) |
| D-3 | multi_controller/D-30, multi_controller/D-37 (last sentence) and multi_controller/D-39 (no probe on hand); aux_controller/D-1 ("no SWD probe"). `docs/bench.md` has no SWD rules yet. Option bytes: see D-13 |
| D-4 | `docs/development.md` "before a `v*` tag" and `docs/bench.md`: `hil.py release-check` as a release step |
| D-5 | `hil_automation` decision "Where runs execute" (nightly and dispatched runs), its design §13 and phase B1; multi_controller/D-53 ("the nightly runs both"); `docs/bench.md` "Scheduled Windows bench"; the checks `s3-scheduled-nightly` and `two-board-dispatch` |
| D-9 | Nothing: confirms the present rule |
| D-10 | Nothing: confirms the present practice |
| D-12 | `docs/bench.md` "HIL pin approval": the per-run approval of the measured H723 harness; settles the wording reported in issue #433 |
| D-13 | multi_controller/D-77 (never without asking) becomes never. The hardware-IWDG part of the check `h723-blank-nor-and-iwdg` is dropped |
| D-14 | The approval lines of the `/bench-run` skill and the root `CLAUDE.md` "Hardware checks" ("direct tests still ask per run") for unwired boards |
| D-15 | `hil_automation` roadmap phase E, design §8.3 (last row) and its status row; `aux_controller` implementation plan phase 12 and its status row; the `phase:` of the checks that name either |
| D-16 | `static_analysis` roadmap Q8 ("depends on every other phase") gains a dependency here |
