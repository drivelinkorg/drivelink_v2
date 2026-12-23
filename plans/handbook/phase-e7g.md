# Engineering Handbook — Phase E7g plan

Write the Host software section of the handbook: the library, the programs
built on it and how to work with the virtual device. Design §5 and §6;
roadmap [Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together).

A guide phase, run in a cloud session on `handbook-e7` (D-59). No bench. The
marker stays where it is (D-60). The orchestrating session answers for the
user, so the decisions below were taken here and are open to its review.

## Pages

| Page | Kind | Subject |
|---|---|---|
| `host/libdrivelink` | subsystem | Sessions, services, the device model and its snapshots, streams and commands, and which thread does what |
| `host/lost-answers` (added) | explanation | What a program does when a request gets no answer, and why it must not simply send it again |
| `host/cli` | subsystem | One process per command, its output and exit codes, and how a configuration file is planned, applied and verified |
| `host/desktop-app` | subsystem | How the app follows the device: one model, pending and unsaved edits, manual command, module panels, disconnecting |
| `host/agent-and-leases` | subsystem | Why an agent, what the lease protects, handing it over, and how a program should behave behind an agent |
| `host/ros2` | subsystem | The hardware plugin: mapping, lifecycle, claims and holds, what makes it fail, recovery |
| `host/using-the-virtual-device` | explanation | Which checks to run without a board: start one, keep its state, put an agent in front, provoke faults, and what not to conclude |

## Decisions

1. **One page more than the roadmap lists**, `lost-answers`. The rule that a
   change with no answer has an unknown outcome holds for the library, the CLI,
   the app and the agent. One explanation that all four link to is shorter than
   four short ones, and it keeps `libdrivelink` within 1500 words.
2. **No C++ API reference** (D-10). `libdrivelink` names the few classes a
   reader meets (`Session`, `Client`, `DeviceModel`) and explains concepts. No
   code, no signatures.
3. **Boundaries.** Messages between client and agent are in E7d's
   `agent-protocol`, arming and faults in E7f's `safety-model`, the inside of
   the virtual device in E7c's `virtual-device`, host settings and their files
   in E7e's `host-settings`. These pages say what a program does with them.
4. **Configuration files are explained on the CLI page**, because the CLI is
   the only program that applies them.
5. **Command and option lists stay in the Guide's reference pages.** A
   handbook page types a number only when it explains a behaviour.
6. **Diagrams are Mermaid.** The section has flows and states, no pinouts or
   board figures, and E7a has the drawn overview.
7. **What the open PRs 358 and 360 would change** is described as this
   checkout has it. The PR's handoff lists each statement they make wrong.

## Steps

1. `libdrivelink` and `lost-answers`.
2. `agent-and-leases`.
3. `cli`.
4. `desktop-app`.
5. `ros2`.
6. `using-the-virtual-device`.
7. Glossary terms, links to the Safety and Communication pages once they are
   on `handbook-e7`.
8. Check: every statement against its source, every diagram in the built
   pages in light and dark, the guide check and the affected checks.

Each page is registered in the sidebar's Host software group, and raises the
page count in `guide/tests/test_build.py`, in the commit that adds it.

## Gate

The `guide` check. No `ci:full`, no bench.

## Exit criteria

- Seven pages follow their templates, with valid `kind:` and `sources:`.
- Every Mermaid diagram reads correctly in light and dark.
- No edit to the files that the orchestrating session owns.
- `python tools/validate.py --only guide` passes.

## Size

About 800 to 1100 changed lines, no split. D 4, I 6.
