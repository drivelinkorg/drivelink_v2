# Phase C2b — Harness v1 and fixture coverage in nightly

Next: Phase C2b complete on qualified Harness v1 (`20261214-121031-b948987`
`fixture` `9/9`, `20261214-121343-b948987` `nightly` `58/58` + `1` deferred
`test_ota_bench`); next is [Phase D](phase-d.md) (plant, BNO055 and UART emulators).

## Decisions

- Ship the nightly reporting changes with the fixture cases deferred while
  the bench has only the boards. Keep the scheduled bare and UART cases and
  report each fixture check separately.
- Use the Pico's programmed width, emitted count and underrun report for
  the 20 ns generator check. C2b accepts this as generator evidence.
  Record the physical 20 ns waveform as unverified and use the S3
  encoder counts for end-to-end quadrature checks.
- Keep both bare GPIO smoke tests when the fixture suite starts running.
  Use verified unconnected GPIOs in `harness.roles` and the fixed Harness v1
  signal mapping in `harness.fixture_roles`. Verify GPIO 2, 6 and 7 before
  declaring them available. The motor pool must still have fourteen
  eligible pins.
- After qualification, allow one unattended open-drain EN pulse following
  an intentional bench stall on the matching, unloaded, disarmed S3.
  Verify both identities before the stall and hold the target lock before
  the fixture lock. Keep direct reset checks and GPIO0 under per-run
  approval. An unexpected loss of communication does not authorize a pulse.

## Steps

- [x] Collect the fixture coverage in runner reports. Run the existing bare
  cases through their normal path. A fixture-only report exits 2 without
  connecting to the boards. Keep direct pytest fixture tests ineligible
  even when the inventory has a fixture tag.
- [x] Keep the exact Harness v1 map distinct from the bare pins. Reject
  overlaps and widen the motor pool's candidate list. Cross-check the bulk
  stream against final edge counts and pin levels, including drained edges
  and reset summary intervals. Cover these changes in `hil-unit`.
- [x] Reflash the updated Pico and verify USB teardown, overflow and loss
  reporting, acquisition expiry and final-edge capture. For the 20 ns
  burst, require a programmed width of 20 ns, 10,000 reported pulses and
  zero TX underruns. Check Pico-reported counts and underruns for 500 kHz
  finite and continuous runs across DMA handoffs. Exercise release and
  restart from a high output and record the board's reported state.
- [x] Obtain wiring and direct bench approval. Keep the bench unloaded and
  wire GP6–10 to S3 GPIO39, 40, 16, 17 and 18 with the specified resistors.
  Verify the matching boards and roles, self-qualification and at least
  60 seconds of host clock comparison within 0.5%. Measure the independent
  S3-to-Pico PWM and servo comparison within 0.2% frequency and 1 µs pulse
  width. Record the evidence before qualifying the map.
- [x] Implement and qualify the live PWM, servo, reversal, DISARM, watchdog
  and encoder cases. Hold capture runs below 70 seconds. Use ordered S3
  time pings and Pico clock samples to bound DISARM replies and final
  watchdog commands in capture ticks. Check 10 ms explicit DISARM, the
  98–115 ms watchdog window at 100 ms, and at least 200 ms with zero
  subsequent edges. Treat uncertainty across a limit as inconclusive.
  Verify exact signed encoder counts, including ±70,000, without counting
  fixture startup and release as generated transitions. Check S3 counts
  across the 500 kHz handoffs and exercise glitch rejection with widths the
  boards can observe.
- [x] Qualify runner recovery with an intentional `bench-stall`. Prove the
  one EN pulse caused a reboot, verify the board and slot, and restore the
  normal image, saved layout and disarmed state. Keep the recovery record
  if restoration cannot be verified.
- [x] Replace the deferred report entries with the verified cases. Require
  the qualified nightly inventory to produce actual fixture results
  alongside the bare smoke tests. Missing or mismatched hardware or failed
  self-qualification on that inventory is a coverage failure. Log the
  bench evidence and update the hardware checklist before activation.

## Validation

Ran `python tools/validate.py --only fixture`, `python tools/validate.py --only hil-unit`,
and `python tools/validate.py quick` on Windows, plus live bench suites `--suite fixture`
(`20261214-121031-b948987`: `9/9` pass) and `--suite nightly` (`20261214-121343-b948987`:
`58/58` pass, `1` deferred `test_ota_bench`) with `hil.py review` exit `0`. Physical
`20 ns` waveform verification and elevated host-only `pnputil` USB bus-reset/suspend
without VBUS removal remain recorded as open items in the
[fixture verification checklist](../hardware-checklist.md#fixture-review-follow-up-verification).
