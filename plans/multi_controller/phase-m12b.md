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

The SDK defaults to two million work units across the requested domains,
allocated by fair-share rollover after solving fixed domains at zero work and
simpler/aux domains ahead of harder fixed-AF domains.
The Windows UCRT64 GCC optimized build (`-O2`) measured the following layouts
with all eligible assignments automatic. The limit depends on the operation
count. Wall times give context for the measurements.

| Fixture | Result | Work units | Wall time |
| --- | --- | ---: | ---: |
| S3 main, four servos, two motors, encoder, SPI and I2C | Optimal | 6,761 | 0.34 ms |
| S3 aux SPI, two servos, motor and encoder | Optimal | 987 | 0.09 ms |
| S3 aux I2C, two servos, motor and encoder | Optimal | 987 | 0.06 ms |
| WeAct, two servos, motor and encoder | Optimal | 14,819 | 0.88 ms |
| WeAct, four servos, two motors, encoder, SPI and I2C | Optimal | 1,235,127 | 81.22 ms |

The native and host suites both build and execute `test_allocation_solver.cpp`
(`native` runs `host_allocation_tests`; `host-win` and `host-linux` run
`host-unit` covering `test_allocation_solver.cpp` and `test_planning.cpp`),
checking exhaustive oracles on a matrix LEDC slice, a WeAct fixed-AF timer/encoder
slice and S3 SPI CS limits alongside all five representative board layouts above
(validating full `hwcaps::checkLayout` results, strap/TIM5 avoidance and
clock sharing). Fixed-AF tightening, forward checking, tighter clock bounds,
pool/frequency counting bounds and symmetry breaking now prove the dense WeAct
layout `Optimal` well inside the default budget; larger multi-timer layouts can
still return `Feasible` when a lower `work_limit` is supplied.

## Validation results

On Windows at `fa38a24a`, `python tools/validate.py quick` passed (`gen`
264 s, `hil-unit` 15 s, `native` 296 s, `aux-native` reused from `065cee1b`,
`host-win` 857 s, zero warnings). `python tools/validate.py --only host-linux`
passed in WSL (`279 s`, `host-unit` `9.67 s`, zero warnings). Both `host-win`
and `host-linux` run `test_allocation_solver.cpp` inside `host-unit`. The
remaining checks run in selected CI on `amd64` (all CI jobs are selected
because `tools/validation/checks.py` updated `native` inputs; no `ci:full`
label). No physical bench run is required.
