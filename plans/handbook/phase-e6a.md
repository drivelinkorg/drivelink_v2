# Engineering Handbook — Phase E6a plan

Clean up the agent docs of the firmware: the components, the ESP-IDF
platform, the ESP32-S3 target, the firmware `CLAUDE.md` files,
`docs/adding-a-module.md` and `docs/adding-a-target.md`. 34 files, about
24,700 words. Decisions D-46 to D-49; design §9 and §10. The STM32 docs are
E6b.

One session, no Part 2, no bench. **Base:** at the user's request the phase
branches from `aux_controller-phase-10a` (#338, waiting for its bench
steps) and its PR targets that branch, because 10a edits four of these
READMEs. #338 merges first; if its bench run changes a README in scope,
that branch is merged in again.

## Rules of the cleanup

- **Meaning (D-17, D-47).** Every contract, limit, error code, ordering
  rule and constraint keeps its meaning. Safety rules may be reworded
  (the user approved this for the phase), but their conditions, limits and
  ordering stay; the PR lists each reworded safety rule, old and new.
- **Structure (D-49).** One file per component, in the light template order
  (purpose, contracts, source map, constraints, tests, links). Dense
  paragraphs and table cells become short bullets under stable headings.
  A heading another file links keeps its anchor.
- **History out (D-18).** No phase IDs, "since", "before" or plans of later
  phases. Decision IDs stay, qualified.
- **Design citations.** "design §6.1" points into `plans/aux_controller/`,
  which is deleted when that initiative ends: the README states the rule
  and links `docs/protocol/aux-link.md` or a decision.
- **Facts.** A statement that disagrees with the code is fixed here. If the
  code looks wrong instead, the session stops and asks.
- **Wrapping.** Only rewritten text is wrapped.

## Steps

1. **`compare`.** `python tools/agent_docs.py compare <rev> [path ...]`:
   words per file at `<rev>` and now, and, per file, the numbers, code
   identifiers, decision IDs and link targets that disappeared, marked
   when another file of the area still has them. It informs and never
   fails a check. Row in `docs/development.md`. (Tests:
   `tools/tests/test_agent_docs.py`: counts, a lost number, identifier,
   decision and link, a token moved to another file, new and removed
   files, an unknown revision.)
2. **New READMEs (D-46).** `firmware/platforms/esp_idf/README.md` (the
   layer's map and a section per backend folder: hooks, Kconfig mapping,
   constraints) and `firmware/targets/esp32s3/README.md` (images,
   fragments, partitions, startup, descriptor stamping). `core/`,
   `core_os/`, `diag/` and `rtos_util/` become `exempt`; no E6a entry stays
   `pending`. Index lines in `docs/README.md`.
3. **Rules and guides.** The five `CLAUDE.md` files, `firmware/README.md`
   (complete component table), `docs/adding-a-module.md` (deferred checks
   go to the hardware checklist; both platforms' backends) and
   `docs/adding-a-target.md`.
4. **Core group.** `core`, `core_os` with littlefs, `diag`, `rtos_util`,
   `link`.
5. **Motion group.** `mod_motor` (registered on both main targets),
   `mod_servo`, `pid`, `cascade`, `velocity_estimator`, `motor_hal`,
   `servo_hal`, `rotary_encoder_hal`, `module_adapters_idf`,
   `module_seams`.
6. **Bus and remaining components.** `mod_bus`, `mod_aux_link` (type table
   with `controller.aux_cascade_pid`), `bus_master`, `bus_master_idf`,
   `mod_imu_i2c`, `i2c_sim`, `mod_mock`, `module_catalog`, `fw_update`,
   `uart_comm`.
7. **Record.** Every loss `compare` reports is explained in the PR, with
   the removed sections, the reworded safety rules and the words before and
   after. Roadmap notes for E6b–E6e on `compare`.

## Gate

`docs` and the tool's tests, `python tools/validate.py affected` before
pushing, and one local Windows run of the changed tests. No `ci:full`: the
only code is a documentation tool.

## Exit criteria

- No E6a entry in `pending`; the `docs` check passes.
- No phase ID or history narrative in the area's docs.
- Every token `compare` reports as lost has an explanation in the PR.

**Size:** about 2600–3400 changed lines. Ratings unchanged (D 5, I 7).
E5 (#344) edits the same plan files from the same base, so the later merge
resolves small conflicts there; D-42 to D-45 are E5's.
