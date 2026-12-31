# SIM11 — Proofs for the other portable code

[Roadmap](roadmap.md#sim11--proofs-for-the-other-portable-code) · Design [§5](design.md#5-evidence), [§11](design.md#11-the-new-bench-rule) · Decisions D-5, D-42, D-89, D-93, D-96, D-98 to D-101

Pins with pin drive, buses, motor, saved layout and host link get their proofs, and each becomes free with the user's yes.
**No firmware source changes and no bench run.** A test that needs a firmware edit is a question to the user first.

**Size:** 2,200 to 2,800 changed lines (*estimate*), one PR. Over about 4,000 it splits by area. D 6, I 8.

## What is there (2026-12-31, `63a5249e`)

- No full bench run is due: 0 PRs since `92b72654`.
- With every candidate area free, the tool frees two more of the audit's PRs: 326 (pins) and 404 (buses).
- 16 hardware cases of these areas aren't broken down in `cases.yaml`.
- The nightly run of the whole catalog, 149 entries, takes 12 of its 60 minutes.

## Steps

### 1. The table and the tool

- "Storage" splits into "Saved layout" and "Key-value stores" (D-99).
- `node` in `cases.yaml` may be a list, for the 22 tests of the UART campaign under one ID.
- **Tests:** `test_faults.py`, `test_hil_areas.py`.

### 2. The cases

Each gets its behaviors and what stays on hardware. The fixture's measurements, USB, UART and clock drift stay.

| Area | Cases |
|---|---|
| Motor | `HIL-MOTOR-MOCK`, `HIL-MOTOR-FUNCTION`, `HIL-MOTOR-POOL`, `PWM`, `REVERSAL` and `ENCODER` of `C2B-` and `M10B-` |
| Pins, pin drive | `HIL-CONFORMANCE-GPIO`, `HIL-H723-SHARED`, `S5-1-POOL` |
| Buses | `HIL-AUX-BARE` |
| Host link | `HIL-H723-CDC`, `HIL-CLOCK`, `HIL-UART-APP` |

### 3. Entries and missing tests

75 to 90 entries (*estimate*), each with a native test. A vdev case joins as an anchor or where the behavior shows only over the wire (D-89).

| Catalog file | Code |
|---|---|
| `pins.yaml` | `hwcaps/src/`, `core/src/pin_drive.cpp` |
| `bus.yaml` | `mod_bus/src/`, `bus_master/include/` |
| `motor.yaml` | `mod_motor` without the cutoff, `cascade`, `pid`, `velocity_estimator` |
| `core.yaml` | `persistence.cpp`, `config_blob.cpp`, `crc32.cpp` |
| `link.yaml` | `link/src/link.cpp` |

A behavior that safety code gives has its fault there, and that code stays on the bench. A fault that no test notices gets its test first.

### 4. Each fault against its hardware case

Once by hand on vdev, where the case runs there. A fault that the case doesn't see gets another fault, a stricter case, or an empty `covers` with the reason. The PR has the table.

### 5. Past defects

An entry's `history` or a reason for each defect of these areas, at least HD-03, HD-11, HD-12, HD-24, HD-26 and HD-27.

### 6. Documents

The READMEs of `tools/faults` and `tools/hilrun`, design §11, the audit's row of HD-27, and notes for SIM12b, SIM15 and hw_tests T14.

### 7. The count

Over the audit's 53 PRs, compared with [design §14](design.md#14-effect-of-each-phase). The script isn't merged.

### 8. The user's yes

What each area gives up (`faults.py cover`) goes to the user, with the check by hand of the pin drive (`pin_drive_bench.py`), which the tool no longer lists for a free path. Then the areas with a yes get their `free` key.

## Gate

Affected CI jobs. `faults` runs the whole catalog, because `faults.py` changes, and must stay below its 20 minutes. No bench run: no file of an image changes.
A HIL case that becomes stricter first runs on a board in the next full bench run.

## Exit criteria

- Every behavior of the cases of these areas has an entry that holds in CI, or is named as staying on hardware.
- Every past defect of these areas has an entry or a reason.
- The user has seen what stays unproven, and only areas with their yes are free.
