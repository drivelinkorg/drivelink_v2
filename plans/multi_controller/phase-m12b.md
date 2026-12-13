# M12b — Allocation solver and diagnostics

Next: done. M12c can start after the M12b PR merges.

Approved on 2026-12-13 against `origin/main` at `2e803d0b`. M12a
[#249](https://github.com/drivelinkorg/drivelink_v2/pull/249) has merged.
One PR into `main`, estimated at 3,000–3,900 changed lines excluding generated
outputs. See the [roadmap](roadmap.md#m12b--allocation-solver-and-diagnostics)
and [decisions D-129–D-134](decisions.md#m12-planning-2026-12-13).

- [x] Generate catalogue v2 with required, optional and conditional pin rules.
  Keep v1 readable for metadata. Validate rules against the definitions and
  verify that generated wire headers and descriptor hashes stay stable.
- [x] Prepare baselines and patches in the SDK. Return assignments for explicit
  `auto` fields and the effective layout. Test inheritance, fixed and unset
  fields, board and aux domains, and running and pending UART reservations.
- [x] Solve assignments with matching and deterministic branch and bound.
  Check complete layouts with `hwcaps`. Add structured conflicts and all four
  outcomes. Compare small cases against exhaustive enumeration and cover S3,
  WeAct, both aux devkits, and timer and SPI coupling.
- [x] Measure representative layouts and set the default work budget. Document
  the SDK and catalogue contracts and update the M12c handoff.
- [x] Run the local checks and record results. Gate on selected CI with
  `gen`, `native`, `host-win` and `host-linux` as available for local iteration.
  Run `quick` before pushing. The phase requires no bench run.

## Work budget

The SDK defaults to two million work units across the requested domains.
The Windows UCRT64 GCC optimized build measured the following layouts with
all eligible assignments automatic. The limit depends on the operation
count. Wall times give context for the measurements.

| Fixture | Result | Work units | Wall time |
| --- | --- | ---: | ---: |
| S3 main, four servos, two motors, encoder, SPI and I2C | Optimal | 5,815 | 0.8 ms |
| S3 aux SPI, two servos, motor and encoder | Optimal | 866 | 0.2 ms |
| S3 aux I2C, two servos, motor and encoder | Optimal | 866 | 0.2 ms |
| WeAct, two servos, motor and encoder | Optimal | 439,550 | 62 ms |
| WeAct, four servos, two motors, encoder, SPI and I2C | Feasible | 2,000,000 | 423 ms |

The native suite exercises these representative board layouts in
`test_allocation_solver.cpp`, with the smaller WeAct case as the regression
check. The dense WeAct case illustrates why the SDK can return a valid
layout before proving optimality.

## Validation results

On Windows at `065cee1b`, `python tools/validate.py quick` passed (`gen`
254 s, `hil-unit` 21 s, `native` 271 s, `aux-native` 255 s, `host-win` 929 s,
zero warnings). `python tools/validate.py --only host-linux` passed in WSL
(`359 s`, zero warnings). The remaining checks run in selected CI on `amd64`
(all CI jobs are selected because `tools/validation/checks.py` updated `native`
inputs; no `ci:full` label). No physical bench run is required.
