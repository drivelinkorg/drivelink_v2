# M12a — Planning metadata and SDK model

Next: done. M12b can start after the M12a PR merges.

M12 lets a user ask DriveLink to choose pins and peripheral units, review
the resolved configuration, then use the existing validation, diff and
apply commands. M12a supplies the configuration and hardware requirements
that both the solver and the future GUI need.

Agreed on 2026-12-13 against `origin/main` at `2467e6f2`. See the
[design](design.md), [decisions D-124 through D-132](decisions.md#m12-planning-2026-12-13),
[roadmap](roadmap.md#m12--host-allocation-solver-and-config-plan) and
[status](status.md). M4 promotion has merged. M12 can run alongside M6–M11.

## Delivery

Each row has its own branch and PR into `main`. Start the next row after
the preceding PR merges. M13 follows M12c. Estimates include tests and
docs and exclude generated files.

| Phase | Deliverable | Difficulty | Importance | Changed lines |
|---|---|---:|---:|---:|
| M12a | Generated catalogue, SDK model, verification and packaging | 7 | 9 | 1,300–1,800 |
| M12b | Hybrid solver, explanations and exhaustive small-case tests | 9 | 9 | 2,400–3,200 |
| M12c | CLI, configuration reconciliation and user guide | 7 | 8 | 1,800–2,500 |

The estimated 5,500–7,500 lines exceed the roadmap's 4,000-line guideline
for one PR. This session covers M12a on `multi_controller-phase-M12a`.
All three phases keep firmware behavior, the wire and safety rules unchanged.

## M12a checklist

File names and installation paths below are proposed implementation details.
Keep the typed SDK independent of Qt, firmware and JSON libraries.

- [x] **1. Record the plan.** Link this checklist from the roadmap, add
  the three status rows and their ratings, and update the design and decision
  log. Check the links, decision IDs and staged diff. Stop for coding approval.
- [x] **2. Generate a versioned catalogue.** Add `tools/gen/emit_planning.py`
  to [gen.py](../../tools/gen/gen.py). Use the same normalized definitions,
  pin grouping and hash helpers as the C++ generator. Run
  `python tools/gen/gen.py` and commit `host/data/planning.json`. Cover
  deterministic output, stale or missing files, retired items, main and
  remote needs, and agreement with the generated type data in
  `tools/gen/tests/`. Verify that wire definitions and hashes stay unchanged.
- [x] **3. Load typed planning data.** Add `planning.hpp` under
  `host/libdrivelink/include/drivelink/` and `src/planning.cpp` under
  `host/libdrivelink/`. Keep JSON decoding in `host/config_yaml/` using
  the existing host dependencies. Provide default catalogue lookup and an
  explicit file override for M12c. Report invalid data with a path. Test
  malformed data, unsupported versions, duplicate IDs, broken references,
  invalid groups, missing files and a valid custom catalogue. Register
  the C++ tests in `host/test/CMakeLists.txt`.
- [x] **4. Verify compatibility.** Implement the rules below against a
  discovered snapshot and per-node identities. Test the normal vdev
  registry, smaller valid registries, shuffled discovery order, a matching
  custom build, unknown types, stale hashes and vdev's `--test-setting`
  descriptor override. Cover separate aux boards, missing identities and
  mismatches. Verify discovery and explicit configuration still work when
  planning fails.
- [x] **5. Ship and document the data.** Make the catalogue available in
  the host build tree, CMake install, Windows staging in `tools/package_win.py`
  and the Linux CLI package in `tools/package_linux.py`. Test lookup from
  outside the source tree and with an override. Extend the installed
  consumer smoke test in `host/test/install_smoke.py` and package smoke
  tests. Document generation in [definitions.md](../../docs/protocol/definitions.md)
  and the model, lookup and verification in the affected host READMEs.
- [x] **6. Verify and hand off.** Run the checks below. Update this checklist
  and `Next:` with each implementation commit. Record the M12b handoff,
  checks and limits in `status.md`. Open the M12a PR into `main`, link it
  from the status row and stop.

### Catalogue and compatibility contract

`protocol/defs/` remains the source of truth. The catalogue carries the
common and per-type hashes, type and item IDs and names, parameter types,
flags, defaults, ranges, enums, wiring references and the signal and input
names and types needed to resolve sources. Include pin functions, groups,
unit and sub-unit bindings, frequency parameters and local or remote
ownership. Omit actions and unrelated telemetry descriptions. Board and
MCU tables stay in `hwcaps`. The host compiles no module table.

| Context | Required behavior |
|---|---|
| Offline | Use the selected board tables and catalogue. A solution proves hardware feasibility. Installed firmware support remains unverified. |
| Connected main | Use discovery for the actual types. Check the board ID and capability hash separately from the descriptor hash. Reject a conflicting declaration. |
| Connected aux | Match the reported board ID and hash for each node. If identity is unavailable, allow a declared board and warn in both text and JSON. A known mismatch fails. Without either identity, refuse automatic allocation for that node. |
| Custom catalogue | Apply the same checks to the selected file. An override changes the data source and grants no exemption from verification. |

Reconstruct the expected descriptor hash for exactly the registered types,
including system and loop, in type-ID order. Follow
[CommandService::prepareDescriptors](../../firmware/components/core/src/command_service.cpp)
using the common hash, each canonical type hash and the override marker.
Accept a matching subset of catalogue types. Reject unknown types, an
unverifiable descriptor override or a mismatched aggregate hash. Do not
compare a partial registry to the full definitions hash. These checks
govern planning only.

### M12a gate and exit

Use [the repository checks](../../docs/development.md#checks-before-a-pr)
with `python tools/validate.py --only ...` while iterating. Run `gen`,
`native`, `host-win` and `fw-s3` for the generator and host changes.
Run `host-linux`, `installer` and `deb` as available for the affected
packages. Exercise changed checks locally on Windows. Run `quick` before
pushing, review `build/validate/summary.json` and report local results and
remaining CI coverage in the PR. Require zero warnings and passing selected
CI jobs. No local `full` or physical bench runs are planned.

M12a is complete when the installed host can load the shipped or custom
catalogue, interpret main and aux requirements offline, and distinguish
compatible and incompatible connected registries. The installed SDK
consumer must still build without a JSON dependency.

### Validation results

On Windows, the final `quick` run passed using the successful results for
`gen`, `hil-unit`, `native`, `aux-native` and `host-win`. The first run
hit local Git fixture initialization errors and a native thread scheduling
failure. `gen` passed after selecting Git for Windows explicitly and
clearing inherited Git config overrides for the process. `native` passed
on a serial retry. `fw-s3`, the Windows installer, `host-linux` in WSL and
the Ubuntu 26.04 Debian package check passed separately. Both host checks
exercised the installed SDK and catalogue lookup. The remaining selected
checks run in CI.

## M12b — Solver handoff

Use `libdrivelink` and the shared [hwcaps checker](../../hwcaps/README.md).
Solve the main board and each aux node independently. The main board owns
its bus and reset pins. Each node owns its remote channels.

1. Lock explicit choices. Only eligible fields marked `auto` are variables.
   Preserve explicit `null` and the existing rules for omitted fields.
   Report missing required resources with the field that needs a value.
2. Propagate constraints and search the most constrained coupled choices
   first. Use branch and bound for peripherals and alternate functions.
   Use minimum-cost matching for independent GPIO roles where constraints
   and costs separate. Avoid enumerating whole SPI pin permutations.
3. Minimize changed physical pins first, then changed units and timers.
   Prefer equal-frequency sharing, preserve scarce pins and break ties
   deterministically. Measure representative layouts to set a repeatable
   work budget. Validate every solution with `hwcaps`.

| Result | Output |
|---|---|
| `optimal` | Return the validated layout with proven minimum cost. |
| `feasible` | Return the best validated layout found and warn that the budget expired before proving optimality. |
| `infeasible` | Explain the proven conflict, naming the resource and competing claims when known. |
| `exhausted` | Report the limit without a layout. Feasibility is still unknown. |

Test small cases against independent exhaustive enumeration in C++ with no
external solver. Cover S3 pools and LEDC timers, WeAct timer groups, reserved
resources, both aux boards, fixed collisions, optimal costs, repeatability
and all four results. Gate on `native`, `host-win` and `host-linux` as
available. Exit with a tested SDK solver and actionable diagnostics.

## M12c — CLI handoff

Only `config plan` resolves `auto`. It reads YAML or JSON and writes a
resolved configuration without changing device state. Remove planning
metadata from the output. Preserve the existing `validate`, `diff` and
`apply` semantics. The GUI follows in M13.

| Mode | Baseline and result |
|---|---|
| Connected | Use the pending layout. Discovered identities govern compatibility. |
| Offline full | Use board defaults and the input. Optional `--baseline FILE` supplies prior assignments to preserve. |
| Connected patch | Reserve the pending layout's unlisted instances and solve the patch. |
| Offline patch | Require a resolved `--baseline FILE` and reserve its unlisted instances. |

Use `planning.board` for the main board and key `planning.aux_boards` by
node label.
Offline `--board` and `--aux-board LABEL=BOARD` override the corresponding
YAML selections. `--planning-data FILE` selects a custom catalogue.
`--patch` emits a resolved patch by default for `config apply --patch`.
`--expand` materializes the full merged configuration for normal apply.

### Proposed command forms

```sh
drivelink-cli config plan drive.yaml --output solved.yaml
drivelink-cli --endpoint serial://COM3 config plan drive.yaml --output solved.yaml
drivelink-cli config plan changes.yaml --patch --baseline previous.yaml --expand --output solved.yaml
```

Test offline operation without an endpoint, both output modes, precedence,
missing baselines, warnings, JSON reports and read-only vdev operation.
Round-trip solved files through validation, diff and apply on compatible
vdev layouts. Update CLI help, READMEs and the guide. Gate on `native`,
`host-win`, `host-linux` as available and `guide`, plus package smoke tests.
Exit when the installed CLI can produce reviewable files in each mode and
the existing commands accept them without any unresolved allocation fields.
