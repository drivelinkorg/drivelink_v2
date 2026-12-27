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

## What these replace

The texts below are unchanged until the phase that applies the decision. Rows of a
frozen log stay as they are; the new decision is cited beside the rule.

| Decision | Replaces or changes |
|---|---|
| D-1 | `docs/bench.md` "H723 main with an aux" ("ask before every flash") and the same rule in the `/bench-run` skill; part of multi_controller/D-74 |
| D-2 | Keeps the wiring question of multi_controller/D-74. Its scope is open: see [planning.md](planning.md) |
| D-3 | multi_controller/D-30, multi_controller/D-37 (last sentence) and multi_controller/D-39 (no probe on hand); aux_controller/D-1 ("no SWD probe"). `docs/bench.md` has no SWD rules yet. multi_controller/D-77 (option bytes ask first) stays |
| D-4 | `docs/development.md` "before a `v*` tag" and `docs/bench.md`: `hil.py release-check` as a release step |
| D-5 | `hil_automation` decision "Where runs execute" (nightly and dispatched runs), its design §13 and phase B1; multi_controller/D-53 ("the nightly runs both"); `docs/bench.md` "Scheduled Windows bench"; the checks `s3-scheduled-nightly` and `two-board-dispatch` |
| D-9 | Nothing: confirms the present rule |
| D-10 | Nothing: confirms the present practice |
