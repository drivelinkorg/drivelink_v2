# M12b — Allocation solver and diagnostics

Next: finish SDK layout preparation and test the allocation solver.

Approved on 2026-12-13 against `origin/main` at `2e803d0b`. M12a
[#249](https://github.com/drivelinkorg/drivelink_v2/pull/249) has merged.
One PR into `main`, estimated at 3,000–3,900 changed lines excluding generated
outputs. See the [roadmap](roadmap.md#m12b--allocation-solver-and-diagnostics)
and [decisions D-129–D-134](decisions.md#m12-planning-2026-12-13).

- [x] Generate catalogue v2 with required, optional and conditional pin rules.
  Keep v1 readable for metadata. Validate rules against the definitions and
  verify that generated wire headers and descriptor hashes stay stable.
- [ ] Prepare baselines and patches in the SDK. Return assignments for explicit
  `auto` fields and the effective layout. Test inheritance, fixed and unset
  fields, board and aux domains, and running and pending UART reservations.
- [ ] Solve assignments with matching and deterministic branch and bound.
  Check complete layouts with `hwcaps`. Add structured conflicts and all four
  outcomes. Compare small cases against exhaustive enumeration and cover S3,
  WeAct, both aux devkits, and timer and SPI coupling.
- [ ] Measure representative layouts and set the default work budget. Document
  the SDK and catalogue contracts and update the M12c handoff.
- [ ] Run the local checks and record results. Gate on selected CI with
  `gen`, `native`, `host-win` and `host-linux` as available for local iteration.
  Run `quick` before pushing. The phase requires no bench run.
