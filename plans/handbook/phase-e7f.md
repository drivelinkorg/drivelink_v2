# Engineering Handbook — Phase E7f plan

Write the handbook's Safety and diagnostics section: when a device may move
something, what stops it, how it recovers and how it reports what went
wrong. Design §5 (Safety and diagnostics row) and §6; the shared rules are in
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together)
(D-59, D-60).

A guide phase, run in a cloud session. No bench. Base `handbook-e7`; one PR.
The orchestrating session holds the phase's decisions, so the choices below
were taken without a round of questions.

## Pages

All in `guide/src/content/docs/handbook/safety/`.

| Page | Kind | Covers |
|---|---|---|
| `safety-model` | subsystem | The three arm states, every condition ARM checks, everything that disarms, what the device doesn't protect against, per platform |
| `state-machines` | subsystem | The transitions in the code: arm state, monitor stop gate, module state, link trial, firmware update |
| `faults-and-recovery` | explanation | One stop from detection to the next ARM, for a silent host, a stalled loop, a driver fault and a lost link |
| `safe-mode` | subsystem | The crash counter, safe mode, crash records and the hardware watchdogs on the S3 and the H723 |
| `diagnostics` | subsystem | Kinds of code, the arm interlock, slots, the reporter and the counters; the generated code table |
| `troubleshooting` | reference | By symptom: what the device reports, the condition in the code, what clears it |

## Decisions

- **Two sources for every safety statement.** Each is checked in the code and
  in the agent docs, and listed in the PR with its file and line. What only
  one of them says, or what they disagree on, is left out and listed in the
  PR. The code decides about anything that is not a safety rule or limit.
- **"Safe" and "guaranteed" are not used as claims.** A page says what the
  firmware does, under which condition and in which order, and names what it
  does not cover (power electronics, coasting loads, a program that keeps
  sending commands).
- **State machines are drawn from the transitions in the code**, each with the
  function or type that makes them in `sources:`. One page holds them all, so
  the other pages link to one place.
- **Numbers.** Setting ranges and defaults come from `<SettingsTable>` and
  codes from `<ProtocolCodes>`. A fixed limit that no definition file holds,
  such as the 10 ms monitor period, is typed, with its source file listed.
- **`troubleshooting` is a reference page with typed tables**, grouped by
  symptom. The Guide's troubleshooting page has the steps for a user; this one
  says which check in the firmware is behind each symptom.
- **Known mismatch:** the header version of the fast DISARM message differs
  between `docs/protocol/core.md` and the code. No page states it.
- **Motion.** The pages explain; none gives steps that move a motor. The two
  that describe re-arming carry the Guide's safety callout.
- **The aux controller's own safe state** is E7c's and E7d's. This section says
  only what the main controller does about its faults.
- **One new option on a component.** `<ProtocolCodes section="diag" safetyOnly />`
  lists only the codes in use that disarm or block arming, so `diagnostics`
  shows them from the definitions instead of a typed list.
- **Links to pages of other phases** are left as plain words and listed in
  the PR.

## Steps

1. Plan, roadmap link, draft PR.
2. `safety-model`, `state-machines`.
3. `faults-and-recovery`, `safe-mode`.
4. `diagnostics`, `troubleshooting`.
5. Glossary terms (Safety and diagnostics heading), sidebar group, page count
   in `guide/tests/test_build.py`; every diagram viewed in light and dark.
6. Every safety statement checked again against code and agent docs;
   `validate.py affected --base origin/handbook-e7`; PR description.

## Gate

The `guide` check. No `ci:full`, no bench. This container can't download the
browser the guide pins, so the local check uses the preinstalled one; CI
checks with the pinned revision.

## Exit criteria

- The six pages follow their templates, with valid `kind:` and `sources:`.
- The guide check passes.
- The PR lists every safety statement with its supporting file and line, the
  cross-links to add, and any agent doc that disagrees with the code.

## Size

About 900–1500 lines, no split. D 7, I 9.
