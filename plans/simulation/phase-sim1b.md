# SIM1b — Simulation architecture and parity

[Roadmap](roadmap.md#sim1b--simulation-architecture-and-parity) · Decisions D-4 to D-7, D-10 to
D-14. Facts are pinned to `main` at `b1fb0781`; `hw_tests` T5 and T6 are open then and only named.

## Deliverables

- `audit-simulation.md`: architecture map, fidelity, quality, use, times, findings.
- `audit-simulation-parity.md`: the parity matrix. The user chose two files over one, since the
  matrix needs about 80 rows.

## Steps

1. **Architecture map.** vdev, the native backends, `i2c_sim`, `mod_mock`, the simulated aux and
   its plant, the native fakes and register shims, and which tests use each.
2. **Parity matrix.** A row for each module type, core service, bus, component directory below
   `firmware/platforms/esp_idf/` and `firmware/platforms/stm32/`, aux function, and part of
   `aux_controller/runtime/`. Each says whether simulation runs production code, a model, a fake or
   nothing, what that hides, and the code it rests on.
3. **Fault probes.** At most 10, only for rows that reading can't settle. A probe is one local edit
   to production code, reverted and never committed. The document records the edit, the tests that
   ran and the result. It isn't the fault proof of D-5, which belongs to the implementation.
4. **Times and reproducibility.** From CI logs: time and failures of each CTest on Linux and
   Windows, against D-10. On this PC: time of each native case, and repeated runs of the
   timing-sensitive tests, idle and under a bounded CPU load, with the test of issue 439.
5. **Quality and extension.** Redundancy between fakes, models and backends; seams. On paper: an
   STM32G474 as main, an ESP32-C6 as aux, an RP2350 as main and aux, and an SPI IMU as module.
6. **Use by agents and on the PC.** Starting, scenarios, state and results, debugging, VS Code,
   tried on a running vdev.
7. **Findings.** Numbered, each with an evidence label, its effect on the bench and a pointer to
   code or a measurement. Options and recommendations stay with SIM1d.

## Gate

`validate.py quick` and the affected CI jobs; no `ci:full`. A script checks that every module type
and every component directory has a row; its result goes into the PR.

## Bench

None. No board is touched.

## Exit criteria

- Every row that the roadmap asks for exists.
- Every finding points at code or a measurement.
- Every number names its source, window and command or rule.
