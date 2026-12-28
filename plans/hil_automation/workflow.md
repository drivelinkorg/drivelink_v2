---
name: HIL automation
prefix: ""
branch_prefix: hil_automation
base: main
roadmap: roadmap.md
state: active
---

# HIL automation — Workflow

Phases run with `/phase hil_automation [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what HIL automation adds. Since C1, phases branch from `main` and PR into
it; the `hil_automation` feature branch is retired.

## Read

- [docs/bench.md](../../docs/bench.md) for ports and safety rules, in every
  phase.
- `fixture/docs/protocol.md` and the fixture README for any phase that
  touches the RP2350 fixture.

## Extra rules

- Ask before changing the fixture protocol (`fixture/docs/protocol.md`), as
  for the DriveLink wire.
- Get approval before wiring any harness. Runs and resets follow the
  [approvals](../../docs/bench.md#approvals).
  Reset lines are open-drain only. Restore the configuration afterwards.
- Neither main MCU keeps a text console (multi-controller D-38): stack gates
  read `GetTaskStats` over the link, and only `aux_console` remains.
  `hil.py --board` selects one main-board inventory entry per run; the
  private nightly runs both boards at one SHA and resolves `main` for
  scheduled runs.
- Keep `-p no:pytest_embedded` in `host/test/hil/pytest.ini` (or set
  `PYTEST_DISABLE_PLUGIN_AUTOLOAD=1`). On Windows, Debug host binaries need
  `C:\Qt\Tools\mingw1310_64\bin` on `PATH`.
- `wsl_serial.py run` takes a COM port away from Windows while it is lent:
  the lock must cover it.

## Gate

- Pure logic gets native or unit tests (`hil-unit` for `tools/` and the
  harness).
- `ci:full` when the PR adds a check or changes `tools/setup_linux.sh` or
  the CI images.

## Bench

Each phase's gate names its bench runs. A run with the fixture needs
Harness v1 (qualified in C2b) or a newer qualified harness.

## Related initiatives

- [Hardware tests](../hw_tests/workflow.md) took over Phase E and changes the runner,
  the inventory and the fixture protocol that Phase D builds on. It retires the scheduled
  bench of B1.
- [Simulation](../simulation/workflow.md) judges whether Phase D is still worth building
  (simulation/D-2). Until the user decides, nothing here changes.
- Aux phases also PR into `main`: expect conflicts in `host/test/aux_*`,
  `tools/validate.py` and `docs/bench.md`.
