---
name: Distribution
prefix: DU
branch_prefix: distribution
base: main
roadmap: roadmap.md
state: active
---

# Distribution — Workflow

Phases run with `/phase distribution [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only what this initiative adds.

## Read

- [design.md](design.md): §1 to §4, §15 and what the phase's roadmap section names.
- [audit.md](audit.md): the findings that the design cites. It describes `3639b055`: check a fact before relying on it.
- `trials.md`, once DU1 has merged.
- DU5 to DU8: [ota.md](../../docs/protocol/ota.md), [aux-update.md](../../docs/protocol/aux-update.md).
- DU9a to DU10b: the [GUI rules](../../host/gui/CLAUDE.md) and [design rules](../../host/gui/design.md).

## Extra rules

- **Ask the user first** about the agent messages and the setting of DU8, the layout of the Firmware page, a change to the
  device's wire (none is planned), and everything public: a manifest PR, a pid.codes request, a first publish.
- **Keys.** No session creates, sees or asks for a private key. Tests make their own. A workflow that signs runs only
  for `main` or `v*` tags, in an environment that holds the key.
- **Never on a board:** option bytes, eFuses, readout protection. Code that could send them doesn't get written.
- **No logic for versions, compatibility or flashing** in the GUI, the CLI, the agent or a tool. It belongs in `host/update/`.
- **Update messages** (D-1): a PR that changes the core version extends the table of older versions, once DU5 has merged.
- **Downloads in tests** of our download code come from a local server, never from GitHub. A program or image that a test
  needs may come from GitHub with a pinned SHA-256 (D-54).
- **Licences.** A new dependency is open source (D-10 allows no proprietary part), pinned, and in the notices.

## What only the user does

| What | When |
|---|---|
| Send the pid.codes request. A session drafts it, for two IDs | Now |
| Apply to SignPath Foundation | Now |
| The administrator prompts of the driver trial on the development PC (D-41) | DU1, Part 2 |
| A Windows 11 PC that never had ST software, or a yes to a fresh Windows on a spare disk | DU12 |
| Create the keys: index for Release and Main with their spares, apt for Main. A session writes the script | DU3, before the merge |
| Start the first Main publish | DU3, after the merge |
| Yes to the first `winget-pkgs` PR | DU11 |

## Facts to check

- ROM loader behaviour: ST's AN2606 and AN3156, Espressif's serial protocol documents, at a named version.
- USB drivers, winget, Inno Setup and polkit: the vendor's documentation or a trial. The audit's open points aren't facts.
- Licences: the licence file of the pinned version.

## Gate

- `ci:full` for DU2, DU3, DU4a, DU7a, DU8, DU10a and DU10b, which change packages on every architecture. Otherwise the affected
  jobs.
- Each phase that adds tests names in its PR what they add to the CI time, against design §15.

## Bench

- **Deferred to DU12** (D-25): bare-board checks of new host code for flashing. Each becomes a file in
  [hardware-checks](../hardware-checks/README.md) with its pass criteria.
- **Not deferred:** a change to boot, update or safety code in any firmware runs on the bench in its own PR. The one exception is
  the descriptor in the S3 aux images (D-31).
- DU1 has a part on bare boards. DU12 to DU14 are bench phases. Flashing follows the
  [approvals](../../docs/bench.md#approvals).

## Related initiatives

- [Hardware tests](../hw_tests/workflow.md): T3, T13a and T13b work on `bench_fw.py`, the F411 flash, ST-Link and the H723's
  loader checks. DU1 to DU12 don't edit `bench_fw.py`; DU13 is agreed with them first.
- [Simulation](../simulation/workflow.md): DU6 extends the QEMU runner, and DU5 and DU8 extend vdev. Its rules for both hold,
  with no second version of device code in vdev.
- [Static analysis](../static_analysis/workflow.md) and [code duplication](../code_duplication/workflow.md): new host code is under their
  gates from its first PR.
- The guide: installation and firmware pages change after DU10b and DU12, through `/guide` on demand.
