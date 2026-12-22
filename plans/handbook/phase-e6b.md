# Engineering Handbook — Phase E6b plan

Clean up the agent docs of the STM32 platform, the STM32H723 target, the aux
controller and the fixture: 28 files, about 26,000 words, and two new READMEs.
Decisions D-46 to D-51; design §9 and §10. [E6a's plan](phase-e6a.md) is the
model.

One session, no Part 2, no bench. **Base:** `handbook-e6` (D-51), which
contains aux_controller phase 10a's README changes. If #338's bench run
changes a README in scope, the orchestrating session merges it into
`handbook-e6` and this branch takes it from there.

The orchestrating session delegated the open decisions, so this plan records
them instead of asking.

## Rules of the cleanup

- **Meaning (D-17, D-50).** Every contract, limit, error code, ordering rule
  and constraint keeps its meaning. Safety rules may be reworded with their
  conditions, limits and ordering unchanged; the PR lists each one, old and
  new.
- **Structure (D-49).** One README per component in the light template order:
  purpose, source map, contracts, constraints, tests, links. Dense paragraphs
  and table cells become short bullets under stable headings. A heading that
  another file or a code comment names keeps its name.
- **History out (D-18).** No phase IDs, "since", "before" or plans of later
  phases. Decision IDs stay, qualified.
- **Design citations.** "design §5.7" and similar point into
  `plans/aux_controller/`, which is deleted when that initiative ends. The
  README states the rule and links `docs/protocol/aux-link.md` or a decision.
- **Facts.** A statement that disagrees with the code is fixed and listed in
  the PR. If the code looks wrong instead, it is reported, not changed.
- **Measurements.** A measured number stays when it backs a limit or a choice
  in the code. A heap or stack figure that the hardware checklist or log
  already holds leaves the README.
- **Wrapping.** Only rewritten text is wrapped.

## Decisions for this phase

- `docs/boards/` holds one file, written whole by `tools/hwcaps/gen.py`, so
  nothing in it changes.
- `config/` and `cmake/` stay exempt: `firmware/platforms/stm32/README.md`
  describes them.
- The fixture README keeps its wiring table and says which rows are wired,
  without phase IDs.
- Bench examples name a placeholder port, never a bench host's.

## Steps

1. **New READMEs.** `firmware/platforms/stm32/boot/README.md` and
   `firmware/platforms/stm32/cortex_m7/README.md` from the code, index lines
   in `docs/README.md`, no E6b entry left in `pending`.
2. **Platform and system layer.** The STM32 platform README, `cortex_m`,
   `core_os`, `flash`, `nor`, `octospi`, `iwdg`.
3. **Drivers.** `gpio`, `tim`, `module_adapters`, `bus_master`, `i2c_v2`,
   `spi_h7`, `usart`, `usb`, `i2c_v1_slave`, `spi_v1_slave`, `slave_buffers`.
4. **H723 target.** `firmware/targets/stm32h723/README.md`.
5. **Aux controller.** `aux_controller/CLAUDE.md` and its six READMEs.
6. **Fixture.** `fixture/CLAUDE.md`, `README.md` and `docs/protocol.md`.
7. **Record.** Each file read old against new, every loss `compare` reports
   explained in the PR, with the removed sections, the corrected facts, the
   reworded safety rules and the words before and after.

## Gate

`python tools/agent_docs.py check` and
`python tools/validate.py affected --base origin/handbook-e6`. No code
changes, so no firmware build and no `ci:full`.

## Exit criteria

- No E6b entry in `pending`; the `docs` check passes.
- No phase ID, history narrative or citation of `plans/aux_controller/design.md`
  in the area's docs.
- Every token `compare` reports as lost has an explanation in the PR.

**Size:** about 3500–4500 changed lines in one PR, committed by group of
files. Ratings unchanged (D 5, I 6).
