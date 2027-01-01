# SIM9 — Proofs for the first four areas

[Roadmap](roadmap.md#sim9--proofs-for-the-first-four-areas) · Design [§5](design.md#5-evidence-bar), [§10](design.md#10-fault-catalog) · Decisions D-5, D-15, D-52, D-87 to D-89

**One part, no board.** No firmware source changes (D-4): if a test seems to need one, stop and ask the user.

**Size:** about 80 to 90 catalog entries and 2,300 to 3,000 changed lines plus step 1 (*estimate*), one PR. If it passes about 4,000 lines, propose to split off step 1. D 7, I 9.

## What is there (2026-12-30, `a8f7352d`)

- `cases.yaml` breaks down S3-06, S3-07 and S3-08, where 24 behaviors have no entry. The other cases of the roadmap section have no behaviors yet.
- The shared cases (S3-01, 06, 07, 08, 14, 16) run on vdev in CI. The raw scripts behind S3-02 to S3-05 and S3-24 run only on a board.
- A trial ran the five raw scripts unchanged against vdev over TCP on Windows, with a stand-in for pyserial. Protocol, core and safety passed. Sources passed from a saved layout
  with 5 s of timing. With `--bench` both loop stalls passed, and the crash then ended vdev, as it should.

## Steps

### 1. The raw smokes on vdev

- The scripts accept `tcp://host:port` as the port, without pyserial, and connect again after a reboot. With a serial port or `--uid` they do what they do today.
- The crash and its record in `smoke_safety_firmware.py --bench` get a switch that leaves them out: vdev exits with a code of its own there and keeps no record. On a board they always run.
- The five cases run on vdev and the bench. S3-24 starts a vdev with `--allow-crash`; S3-05 saves the layout first and measures for 5 s.
- **Tests:** the five cases on vdev, Linux and Windows. `test_raw_smokes_unit.py`: the arguments for a board are unchanged, and vdev's are right. `coverage.toml` gets the counts.
- The changed scripts first run on a board in SIM10's full bench run.

### 2. The cases broken down

- S3-01 to S3-05, S3-14, S3-16, S3-24 and H7-04, and by D-87 also S3-20, S3-23, S3-19, S3-27 and the parity case, which gets an ID.
- A part that only a board can show is a Keep part with its reason. S3-19 and S3-27 are Keep parts as a whole.
- **Tests:** `faults.py check` and `cover`.

### 3. The entries, area by area

- Core, IMU, wire library, catalog, then `safety` for S3-04, S3-24 and the trial of S3-20. `covers` of FC-CORE-05 to FC-CORE-19 is filled in where a case reads diagnostics.
- An entry names a native test. It names a vdev case where the behavior shows only over the wire, or once per hardware case as an anchor (D-89).
- A fault is a slip that could happen, and the test fails because of the named behavior. Where no test notices the fault, the missing test is written first.
- **Tests:** `faults.py run` holds for each entry.

### 4. The shared cases tried once

- Each fault behind S3-01, 06, 07, 08, 14 and 16 also runs against the case's body on vdev, by hand. One that the body doesn't notice covers another behavior than it claims: fix the entry.
- The PR gets the table.

### 5. The past defects

- Those of [HW §6](audit-hardware-tests.md#6-defects-that-hardware-found) and the issues found since, in these areas: an entry's `history`, or the reason for none.
  Candidates: HD-04, HD-13, #322, #373 and #434. HD-12 and HD-26 are in the real storage of the H723 and stay open.

### 6. Documents

`tools/faults/README.md`, `host/test/README.md`, the README of the scripts, notes for SIM10 and SIM11 in the roadmap.

## What stays on hardware

| Part | Cases |
|---|---|
| Real storage | S3-01, S3-16, H7-04 |
| Timing of links and ticks, PSRAM | S3-05, S3-07, S3-08 |
| ESP-IDF's I2C driver with open lines | S3-14 |
| The change of the UART's rate | S3-20 |
| Resets, the panic and its record | S3-23, S3-24 |
| Stacks | S3-19, S3-27 |

The user sees the final list before the PR is ready.

## Gate and exit criteria

- Affected CI jobs, no `ci:full`. The `faults` job stays under its 20 minutes; 8 to 12 are expected. The PR names what the raw smokes add to the CI time (D-10).
- `faults.py cover` finds no behavior of these cases without an entry, the Keep parts aside, which are named.
- Every entry holds in CI. Every past defect in these areas has an entry or its reason.
- The user has seen what stays unproven.
