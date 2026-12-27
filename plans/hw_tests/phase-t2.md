# T2 — Causes of the unstable cases

[Roadmap](roadmap.md#t2--causes-of-the-unstable-cases) · Decisions D-46, D-58 to D-60. Fixes
issues #419, #420 and #493.

## Causes

Found in the kept runs of the bench PC (`C:/hil/state`), before any change:

| Issue | Cause | Evidence |
|---|---|---|
| #493, #420 | One lost frame costs a CLI process 1.5 s (the request timeout) or about 1.8 s (the search through 8 baud rates). The command watchdog allows 1 s, so the board disarms | Of 4,210 command and sample pairs on the S3, all took at most 0.82 s except two, 2.0 s and 2.18 s: the two failures of `test_servo_real_no_servo`. In one failed motor setup of `issue-397-20261224`, one `cmd-send` took 1.95 s and its neighbours 0.13 to 0.16 s |
| #420 | The PC pauses: every CLI process is slow for some seconds | The other recorded motor failure: 2.35 s between two commands |
| #419 | The case runs in the boot that confirmed an OTA update. The confirmation leaves `core_cfg` 4,040 to 4,056 B; an ordinary boot leaves 4,412 to 4,488 B | Every failure followed an install with no reboot in between; the rerun fails too when the case runs alone |

Where the frame is lost is not known. B0 measures it.

## Steps

1. **Rate search in `libdrivelink`.** The first round asks twice at the first rate before the
   other rates (D-58). The GUI's limit for a search while it reconnects rises from 2,000 to
   2,500 ms, the agent's value, so that a full round still fits.
   Tests: `host/test/link_integration.py` with a pseudo-terminal that drops a frame; it fails
   on the old search.
2. **Request timeout of the command loops.** On a serial endpoint `bench.Device` runs `cmd-send`
   and `sub-stream`, which only read besides the command frame, with a 300 ms request timeout.
   The library then repeats a lost read in time.
   Tests: `host/test/bench/tests/test_cli.py`; the pseudo-terminal drops a later request too.
3. **A disarm in a command loop is named.** The mock motor and servo loops stop once the board
   has disarmed, and report the disarm reason and the longest time between two commands (D-59).
   No assertion or limit changes.
   Tests: `host/test/bench/tests/test_motor_smoke.py` and one for the servo loop, on a fake clock.
4. **Reboot after an H723 OTA install.** `tools/h723_ota.py` reboots once after the
   confirmation and checks slot, image and OTA state again (D-60). The stack case, its baseline
   and the 256 B allowance stay.
   Tests: offline tests of the install, one with a board that does not come back.
5. **Rerun counts.** For each case that failed or was rerun, `report.json` and the summary give
   its runs, failures and reruns over the kept runs of that board kind. `hil.py reruns` lists
   all cases.
   Tests: runner unit tests with made-up reports.
6. **Bench helpers and docs.** `host/test/link_loss.py` counts slow and failed read-only CLI
   calls and the link counters around them. `motor_smoke.py --boots N` repeats the mock setup and
   velocity check on N boots. READMEs and `docs/bench.md`.

## Gate

The affected CI jobs; no `ci:full`.

## Bench (Part 2, `/bench-run`)

- **B0, S3, nothing wired:** `link_loss.py` with the CLI of `main` and with the new one. Record the
  lost frames per call, the time each cost, and whether the board's link counters saw them.
- **B1, S3:** 65 boots of the mock motor. No failure after a lost frame. A PC pause is counted apart,
  with its measured time.
- **B2, S3:** `test_motor_mock`, `test_motor_mock_stall` and `test_servo_real_no_servo` through the
  runner.
- **B3, H723:** `test_h723_stack` alone, directly after an OTA install, twice; then the `bare` suite.
  The fixture harness is wired, so ask the user first.

## Exit criteria

- A dropped frame no longer costs more than the watchdog allows, shown by a test that fails on the
  old code.
- B1 to B3 pass. Issue #420 states the PC pause as the cause that stays, with its rate.
- No assertion or limit of the three cases is looser.
