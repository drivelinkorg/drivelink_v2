# T9b1 — Two boards in one run

[Roadmap](roadmap.md#t9b1--two-boards-in-one-run) · Design [§4](design.md#4-names), [§7](design.md#7-pairs),
[§14](design.md#14-adding-a-controller) · Decisions D-19, D-24, D-28, D-54 and D-95 to D-101.

The runner takes a main and an aux into one run: it locks, checks, flashes, restores and recovers both. The bench file
gives each aux an entry. The traffic cases, the S3 aux in the runner and harness A are T9b2.

## Steps

1. **The bench file** (D-96), in `host/test/bench/inventory.py`.
   - `[boards.s3-aux]`: `kind = "s3-aux"`, `console`, `device_id` (the MAC, optional until T9b2 flashes it) and `node`, its I2C
     address (0x28 or 0x29). `[boards.f411]` is unchanged.
   - `[harness.<name>.<main>]` keeps the main's fixture lines. The lines to an aux move to one table for each aux,
     `[harness.<name>.<main>.aux.<board>]`, with `roles` and the optional `motor_roles`. Two auxes may share SDA and SCL, and
     nothing else. A harness holds each aux that it names.
   - `[boards.aux]` and the peer keys are refused with the new place. So are an aux that the file doesn't have, motor
     lines at both auxes, and roles that the aux's wiring table doesn't know.
   - `Inventory` gives a main its auxes by name. The tag `aux-pair`, the run digest, the confirmation's digest and the lines
     in its question follow.
   - The example file holds harness A with both auxes and the fixture lines of both mains (D-101), not wired.
   - Readers that follow: `aux_hil_bench.py` with `--aux f411|s3-aux`, `aux_bus_bench.py`, `hil.py status`, `conftest.py`,
     `doctor.py` and `bench_port.py`.
   - Tests: `test_inventory.py`, `test_confirm.py`, `test_aux_hil_bench.py`.
2. **Pair targets** (D-19), in `tools/hilrun/`.
   - A target is a main, or a main with an aux and a bus: `h723+f411:spi`, `h723+f411:i2c`, `h723+s3-aux:i2c`. One table holds
     the supported ones.
   - A case of the group `aux` names the auxes it runs on. It is picked for a pair and never for a main alone; every other case is
     picked for a main and never for a pair.
   - `list`, `run`, `--ids`, `--failed`, `all`, the history, the events and the ledger take the target's name. `all` adds each pair
     whose boards are connected. `--changed` stays with the mains until T10b.
   - Until T9b2 a pair with the S3 aux has no case, and the runner says so.
   - Tests: `test_selection.py`, `test_list.py`, `test_history.py`, `test_ledger.py`, the events contract.
3. **Two boards in one run,** in `tools/hil.py`, with an adapter for the F411 in `host/test/bench/`.
   - Order of locks: main, aux, fixture. A busy aux or a pending recovery of either board ends the run before anything is
     changed, and leaves no record.
   - Preflight: the aux's entry, its console and the probe for its chip ID are found before a build. A declared motor or
     supply on either board refuses the run.
   - The runner builds the aux image, copies its files into the run folder with their digests, writes the aux's recovery record,
     and only then flashes. After the flash the aux's boot line has to name the image and its version.
   - The report has the aux under `boards`, with its image, route and boot line.
   - Tests: `test_runner.py`, with a fake aux: the order, each refusal, and a failure at each point around the flash.
4. **Restore and `recover`** (D-99).
   - The main is restored first, then the aux is checked. The aux's record goes when its boot line names the recorded image.
   - `recover` does the main first. If that fails, the aux isn't written and keeps its record. Then it writes the recorded
     files again in full, after checking their digests, and checks the boot line.
   - `recover h723+f411` is not a target: `recover` finds the pending boards itself, and `recover f411` names one.
   - Tests: a run killed before the aux record, between record and write, in the write, after it, and in a case; either board
     alone pending; changed files; another board on the probe.
5. **The case** `test_pairs.py::test_aux_boots_its_image`, group `aux`, without equipment: it resets the F411 over ST-Link, reads its
   boot line, and checks image, version, bus and that the bootloader passed the app on. Its ID joins the area "Aux firmware", the
   ledger and the group's README text.
6. **Documents:** `docs/bench.md`, the READMEs of `bench`, `hil` and `hilrun`, `docs/development.md`.

## Gate and bench

CI as it runs for the change; no `ci:full`. In this session, on the bench PC, without a line of harness A (D-95):

| Step | Passes when |
|---|---|
| B1. `hil.py run h723+f411:spi aux` and `h723+f411:i2c aux` | The case passes, and both boards are as the report says |
| B2. The same run, killed after the aux flash, then `hil.py recover` | Both records are gone; the H723 has its layout and normal firmware, the F411 the recorded image |
| B3. The cases that `hil.py list --changed` selects | They pass |

The user's bench file stays as it is for older branches. The runs use a converted copy beside it, and the user changes to
that when this PR merges.

## Done when

- B1 to B3 pass, and no row of the ledger is lost.
- A run of a main alone does the same as before, and its reports and IDs keep their form.

## Merging

T14 ([#576](https://github.com/drivelinkorg/drivelink_v2/pull/576)) changes `tools/hil.py`, `boards.py`, the ledger and `areas.toml`.
The second to merge takes the other in.
