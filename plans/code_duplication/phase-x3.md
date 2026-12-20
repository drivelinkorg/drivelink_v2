# X3 — Firmware components

Agreed on 2026-12-18. The [roadmap](roadmap.md#x3--firmware-components)
defines ownership. Progress, validation and handoff are in the draft PR.

X3 covers `firmware/components/` outside `core_os/`. Share setup and pure
logic while preserving live control and output paths, safety rules, wire bytes,
diagnostics, timing and board memory constraints. X4 owns the native, ESP32-S3
and STM32 reset-line group. Work touching `aux_controller/` waits for aux 9b.

The first deep report on `01d386d` ([run
50289610627](https://github.com/drivelinkorg/drivelink_v2/actions/runs/50289610627))
gives X3 128 `existing` groups and seven near-miss or semantic groups scoring
at least 5. Recheck ownership and overlap with open PRs on the implementation
base. Difficulty 6, importance 7. Plan one PR at an estimated 1,100–3,000 lines.
Re-estimate source, tests and docs after the inventory and split before
extraction if the estimate exceeds about 4,000 lines.

## Part 1

1. **Inventory and baseline sizes.** Record X3’s owned groups and any open-PR
   overlaps in the PR. Build the H723 loader and app and, if ESP-IDF is
   available, the ESP32-S3 image. Record text, data, BSS and image sizes for
   matching before and after builds.
2. **Local adapters.** Share common setup in the `openLocal` paths in
   `mod_motor/src/pwm_dir.cpp`, `mod_motor/src/quadrature.cpp` and
   `mod_servo/src/servo_pwm.cpp`. Preserve bind-before-claim ordering, unset
   pin and unit behavior, failure details and encoder filter diagnostics.
   Use the native motor hardware, motor module and servo module tests.
3. **Aux adapters and cascade PID setup.** Reduce repeated channel setup in
   `mod_aux_link/src/aux_types.cpp` and matching setup in
   `mod_aux_link/src/aux_controller.cpp` and `mod_motor/src/controller.cpp`.
   Keep aux channel ordering, rejection stages, binding identities and
   command freshness. Use native aux type, aux link and local controller
   tests, covering affected setup errors and behavior.
4. **Remaining X3 groups.** Reduce shared setup and pure helpers in `core`,
   `diag`, `link`, `fw_update`, `mod_bus` and the other owned modules where
   sharing preserves their contracts. Run the native tests for each changed
   path. Give copies that stay a permitted category and reason, with the
   fields that category requires. Explain each retained score-5-or-higher
   reported group in the PR.
5. **Baseline, docs and checks.** Run `python tools/dup.py update`, update
   affected READMEs, compare firmware sizes with the baseline and run
   `python tools/validate.py affected`. Take any image growth to the user
   before closing the size check.

## Part 2 on the bench PC

- **B1.** Measure ESP32-S3 before and after with identical settings if Part 1
  could not measure it.
- **B2.** Run the affected unloaded motor, encoder and servo function and
  pool cases on the matching boards. Use HIL-AUX-BARE for affected aux
  registration and the core or protocol smoke cases for affected core or
  link behavior. Follow the lock, pin approval and restoration procedure in
  [bench.md](../../docs/bench.md). Record any unavailable checks and their
  pass criteria in the [hardware checklist](../hardware-checklist.md).

## Gate and exit criteria

CI runs the affected jobs. The duplication gate has zero new, grown or
stale groups and zero `existing` groups owned by X3. The PR explains the
disposition of the reported groups scoring at least 5. Native tests cover
the changed paths. The PR records matching image sizes and the affected
bench results or documented deferrals. Part 2 uses the same draft PR.
