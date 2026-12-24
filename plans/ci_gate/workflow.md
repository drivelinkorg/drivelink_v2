---
name: CI gate
prefix: G
branch_prefix: ci_gate
base: main
roadmap: roadmap.md
state: active
---

# CI gate — Workflow

Phases run with `/phase ci_gate [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds.

## Read

- [design.md](design.md), all of it, in every phase.
- G1, G3 and G4: the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md)
  and the [validator README](../../tools/validation/README.md).
- G2: [host/CLAUDE.md](../../host/CLAUDE.md) and
  [host concurrency and time checks](../../docs/development.md#host-concurrency-and-time-checks).

## Extra rules

- **The phases already work by the new rules** (D-1 to D-4): no local gate
  before a push, one filtered test while coding, Auto-fix after the push.
- **The user picks cloud or PC for each session** (D-9). A phase names the
  steps that need the PC; nothing here makes either the default.
- **No check loses coverage without the user's agreement.** Moving a test to
  another check, job or PR stage is in scope; removing one, raising its time
  limit to hide a failure, or retrying it is not (D-7).
- **G2 may find a bug in the product.** Ask before changing the behaviour of the
  host library, vdev or GUI to fix one.

## Facts to check

- G2: the cause of each failure in design §6, from a run that reproduces it.
- G4: everything design §7 marks as read in the docs only, in a real cloud
  session, before any file changes.

## Gate

- G1 and G3 change `tools/validation/` and `.github/`, so their PRs already
  select every job in `amd64`. No `ci:full`.
- G2: 20 runs of the Windows test stage without a failure (D-8).
- G4: `ci:full` only if it changes `tools/setup_linux.sh` or a CI image.

## Bench

None. The bare-board checks and `/bench-run` stay as they are.

## Related initiatives

- Every initiative follows the rules G1 rewrites. G1 updates the lines that
  ask for a local Windows run in the workflow files of
  [aux controller](../aux_controller/workflow.md) and
  [code duplication](../code_duplication/workflow.md).
- [IMU I2C](../imu_i2c/workflow.md): its open PRs edit
  `tools/validation/checks.py` and the GUI tests. Expect conflicts in G1 and
  G2 with whichever lands second.
- [Pin drive](../pin_drive/workflow.md): its open PR edits the root `CLAUDE.md`
  and `docs/development.md`, as G1 does.
- [HIL automation](../hil_automation/workflow.md): G3 splits the CTest that runs
  the HIL suite against vdev; the suite and the runner stay as they are.
