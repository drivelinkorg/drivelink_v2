# Engineering Handbook — Phase E7a plan

Write the Overview section of the handbook and revise the two Start pages
that introduce it. Design §5 and §6; roadmap
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together).

A guide phase, run in a cloud session on `handbook-e7` (D-59). No bench. The
marker stays where it is (D-60). The orchestrating session answers for the
user, so the decisions below were taken here and are open to its review.

## Pages

| Page | Kind | Subject |
|---|---|---|
| `overview/at-a-glance` | overview | What DriveLink is: device, host programs, agent, aux controller, and the four ways to connect them |
| `overview/architecture` | overview | The layers inside the device and the host, the component map, and the boundaries between them |
| `overview/command-path` | explanation | One velocity setpoint from a program to the motor output and back as telemetry, and what stops it |
| `overview/repository-map` | overview | What each top-level folder holds, what builds on what, and where to start for a change |
| `how-to-read` (revised) | overview | Adds where to start by reader and task; its facts are checked again |
| `glossary` (revised) | reference | Introduction, and an Overview heading with this section's terms |

## Decisions

1. **The command path follows a setpoint**, not a request such as SET. It is
   the path that moves a motor and the one with the most stations. A short
   section contrasts it with requests and links to
   [E7b's and E7d's subjects](roadmap.md#running-e7a-to-e8-together).
2. **One worked example**: `controller.cascade_pid` in velocity mode driving
   `actuator.pwm_dir`, over a direct link. The agent and an aux controller
   are shown as what changes, not as separate diagrams.
3. **Two hand-drawn components**, `SystemContextDiagram.astro` and
   `ComponentMapDiagram.astro`, on the shared `DiagramCanvas`. The Guide's
   diagrams are not reused: they show deployments with ports and rates, and
   one names a type that no longer exists.
4. **No typed numbers that a definition owns.** Rates, limits and defaults
   link to the settings reference. The pages type only fixed constants of the
   design, such as the monitor's 10 ms period.
5. **The repository map lists folders, not files**, so that it goes stale
   only when a folder is added, moved or renamed. Its diagram is a Mermaid
   flowchart of what builds on what.
6. **Glossary terms** go under a new `Overview` heading placed first, in the
   order of design §5. Terms that another section explains in depth stay one
   sentence here.
7. **Safety** stays one paragraph with no procedure: E7f owns arming, the
   watchdog and faults.

## Steps

1. The two diagrams, `at-a-glance` and `architecture`.
2. `command-path`.
3. `repository-map`.
4. `how-to-read`, the glossary, the sidebar's Overview group, the page count
   in `guide/tests/test_build.py`.
5. Check: every statement against its source, every diagram in the built
   pages in light and dark, the guide check and the affected checks.

## Gate

The `guide` check. No `ci:full`, no bench.

## Exit criteria

- Four new pages and two revised ones follow their templates, with valid
  `kind:` and `sources:`.
- Both hand-drawn diagrams and every Mermaid diagram read correctly in light
  and dark.
- No edit to the files that the orchestrating session owns.
- `python tools/validate.py --only guide` passes.

## Size

About 700 to 1000 changed lines, no split: below the roadmap's estimate,
because the pages stay within about 1500 words each. D 4, I 7.
