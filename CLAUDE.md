# Repository rules

DriveLink is an ESP32-S3 motion stack with a self-describing device and generic
host. Read the [hardware checklist](plans/hardware-checklist.md) when the task
depends on bench state or deferred hardware checks. The Pages website
(`guide/`) is updated only through the `/guide` skill in its own session,
under the [guide rules](guide/CLAUDE.md); implementation work doesn't edit
its pages.

Don't read the guide's human content (`guide/src/content/`,
`guide/src/components/diagrams/`, `guide/screenshots.json`) while
developing, implementing, debugging or reviewing: it restates the agent docs
for people and may lag them. Read it only for `/guide` work or when the user
asks for human-facing documentation. The root `.rgignore` hides the pages
from ripgrep searches. The agent docs are indexed in
[docs/README.md](docs/README.md).

## Agent tools

Use the [drivelink-tooling skill](.claude/skills/drivelink-tooling/SKILL.md)
when changing tool discovery, launch profiles, setup, or their CI callers.

Run `python tools/doctor.py --for all` in a new worktree. For a one-off
command use `python tools/devenv.py <profile> -- <command>` from the repo
root. The profiles and environment variable names are in
[Toolchain locations](docs/development.md#toolchain-locations). The shared
bench uses `DRIVELINK_BENCH_INVENTORY`, `DRIVELINK_BENCH_LOCK`, and
`DRIVELINK_STM32_PROGRAMMER_CLI` or their machine config settings.

## Read for the task

Before editing a file, read each `CLAUDE.md` along the directory path from
the repository root through the file's containing directory.

| Area | Rules / reference |
|---|---|
| Firmware | [firmware/CLAUDE.md](firmware/CLAUDE.md), [ESP32-S3 startup rules](firmware/targets/esp32s3/main/CLAUDE.md) |
| Host | [host/CLAUDE.md](host/CLAUDE.md), [build and usage](host/README.md) |
| Shared wire library | [protocol/CLAUDE.md](protocol/CLAUDE.md) |
| Aux controller firmware | [aux_controller/CLAUDE.md](aux_controller/CLAUDE.md), [common README](aux_controller/common/README.md) |
| Definitions / generator | [docs/protocol/definitions.md](docs/protocol/definitions.md) |
| New module type | [docs/adding-a-module.md](docs/adding-a-module.md) |
| Build, validation, bench commands | [docs/development.md](docs/development.md) |
| Agent workflow (skills, plans, PR record) | [docs/agent-workflow.md](docs/agent-workflow.md) |
| HIL automation (bench harness, runner, fixture) | [status](plans/hil_automation/status.md), [workflow](plans/hil_automation/workflow.md), [design](plans/hil_automation/design.md), [roadmap](plans/hil_automation/roadmap.md), [decisions](plans/hil_automation/decisions.md) |
| Code duplication (the `dup` check and reductions) | [status](plans/code_duplication/status.md), [workflow](plans/code_duplication/workflow.md), [design](plans/code_duplication/design.md), [roadmap](plans/code_duplication/roadmap.md), [decisions](plans/code_duplication/decisions.md) |
| IMU I2C (MPU6050 and the combined `imu.i2c` type) | [status](plans/imu_i2c/status.md), [workflow](plans/imu_i2c/workflow.md), [design](plans/imu_i2c/design.md), [roadmap](plans/imu_i2c/roadmap.md), [decisions](plans/imu_i2c/decisions.md) |
| Engineering Handbook and agent docs (planning the handbook, the agent-doc cleanup and checks; not a reading source for other tasks) | [status](plans/handbook/status.md), [workflow](plans/handbook/workflow.md), [design](plans/handbook/design.md), [roadmap](plans/handbook/roadmap.md), [decisions](plans/handbook/decisions.md) |
| Aux controller plans (paused until the F411) | [status](plans/aux_controller/status.md), [workflow](plans/aux_controller/workflow.md), [design](plans/aux_controller/design.md), [roadmap](plans/aux_controller/implementation.md) |

## Plans and phase records

- Follow the [agent workflow](docs/agent-workflow.md) and its skills:
  `/initiative` to plan a multi-PR effort, `/phase` to run its next phase,
  `/bench-run` for a PR's bench steps, `/review-pr`, `/promote` for an
  integration branch, `/change` for one-off work, and `/guide` to update
  the user guide in its own session. Never merge a PR.
- An initiative lives in `plans/<name>/` with a `workflow.md`;
  `python tools/phases.py list` shows them and `status <name>` the next
  phase. The PR is the record: a draft PR opens once the plan is agreed,
  and its description holds step progress, validation, review and the
  handoff. The agreed plan is written once in `phase-<id>.md`. Don't commit
  progress ticks, `Next:` lines or handoff notes; a note for a later phase
  goes in that phase's roadmap section. Old handoffs are frozen in each
  folder's `handoffs.md`.

## Cross-area constraints

- No wire backward compatibility. Wire changes bump the affected version and
  update firmware, host and `docs/protocol/` in the same change.
- Edit `protocol/defs/` or the generator, run `python tools/gen/gen.py`, and
  commit generated headers/docs. Never hand-edit generated outputs.
- One version for the repo: the root `VERSION` (firmware, host, `package.xml`,
  installer, `.deb`); `tools/version.py --check` enforces it.
- Poll long-running checks only when they are expected to emit progress logs.
  Wait at least seven minutes between polls. For checks that only report
  completion, wait for the result.
- **CI is the PR gate** ([checks before a PR](docs/development.md#checks-before-a-pr)):
  - On every pull request, CI runs only the jobs whose inputs its changes
    touch (`tools/validate.py --affected`), in their `amd64` cells, with
    zero-warning builds. A skipped job counts as passing. A guide change
    alone doesn't run `guide-preview` there; `docs.yml` checks the guide.
  - The `ci:full` label runs every job on both architectures. Add it only
    when a full run is needed.
  - Pushes to `main`, `v*` tags and `workflow_dispatch` run every job on both
    architectures (see
    [CI](docs/development.md#ci-githubworkflowsciyml-and-githubworkflowsdocsyml)).
  - Every selected job must pass before a PR is merged.
- **Local checks are for iterating**, not a second gate:
  - `--only` the check closest to the change (for example,
    `python tools/validate.py --only guide`) while iterating, and
    `python tools/validate.py affected` before pushing: the checks CI will
    select for the change, reusing passes. Don't also run `quick`.
  - Run a new or changed check once locally on Windows, because CI runs only
    its own runners.
  - Run the bare-board checks locally if firmware behavior on the device
    changes.
  - No local `full`.
  - Name in the PR what ran locally and what is left to CI.
  Update affected API/Kconfig READMEs in the same PR;
  new components need a README. Pure-logic changes need native tests.

- Do not restore retired legacy managers/handlers (`motor_manager`, `imu_bmo_055`,
  `time_sync`) or reuse their diagnostic IDs; history is at `legacy-final`.
- Ask before changing the wire protocol or a safety rule.

## Long-running jobs

- Prefer a completion notification or one background waiter that returns
  when the job exits. Resume from that result. If polling is the only option,
  poll in a single background loop at long intervals. Keep tokens and
  progress updates for meaningful changes, failures, completion, or a
  decision the user needs to make.

## Hardware checks

- Follow the [bench instructions](docs/bench.md) for bare-board checks. A PR runs
  the ones for the affected area when firmware behavior on the device changes
  (not for comments, docs or a new descriptor hash alone). Ask before driving
  output pins and restore the configuration. The A3 runner has standing
  approval only for GPIOs explicitly declared unconnected in its inventory,
  with the shared lock held, the matching board clean and disarmed, and an
  unloaded bench with motor and driver supply off; this covers the H723's
  declared unconnected STM32 pins too (M10a). Direct tests still ask
  per run. Wired harnesses need Phase C qualification. If the
  port is missing or the board is unresponsive, stop hardware-dependent work,
  report the blocker and pending checks, and continue independent work. A
  missing board, motor or sensor does not block a PR: the check becomes deferred.
- Keep deferred checks and pass criteria in the [hardware checklist](plans/hardware-checklist.md).
  Log each actual run as one short row in [the hardware log](plans/hardware-log.md)
  (date, step, what ran, verdict, evidence path); the numbers go in the PR
  description. Read the log only when the work needs bench history.
