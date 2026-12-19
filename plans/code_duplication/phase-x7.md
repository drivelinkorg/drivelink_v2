# X7 — Host tools, generators and the guide's entries

Agreed on 2026-12-19. The [roadmap](roadmap.md#x7--host-tools-generators-and-the-guides-entries)
gives the area, and design §11 and the roadmap's "Every reduction phase" give
the ownership rule. Progress, validation and handoff are in the draft PR.

X7 covers `host/ros/`, `host/cli/`, `host/vdev/`, `host/config_yaml/`,
`hwcaps/`, `tools/` outside its tests, and `guide/`. At `main` `e55c552c`
the gate holds 1,209 groups, and X7 owns 67 `existing` groups: 17 in
`guide/`, 14 in `host/ros`, 6 in `host/cli`, 3 in `host/vdev`, 1 in
`host/config_yaml`, 10 in `hwcaps/` and 16 in `tools/`. No X7 group scores
5 or more in the latest deep report (run on `2111d680`, artifact `dup-deep`
17300207807). The highest score, 3, goes to the generator driver
(`tools/gen/gen.py` against `tools/hwcaps/gen.py`, near-miss at 0.97), the
SVG `<defs>` copied into five guide diagrams, and a semantic pair between
`host/config_yaml/src/planning_data.cpp` and `tools/gen/model.py`.

Decisions taken while planning: D-39 (X7 edits the guide's components, and
the rendered HTML must stay identical), D-40 (`tools/genlib/`), D-41 (hwcaps
reductions, with sizes and a bench run) and D-42 (the `bench_fw.py` groups
move to X4).

Difficulty 5, importance 5. One PR, an estimated 1,000–2,000 changed lines
(source, tests and docs; the baseline file is written by `dup.py`).

## Rules for this phase

- Behaviour stays the same (D-17). Keep CLI output text and exit codes, ROS
  parameters, topics and interfaces, vdev behaviour, the generated files
  byte for byte, the hwcaps checker's verdicts, conflict kinds and check
  order (the layout checker is a safety gate), and the guide's rendered
  HTML.
- No shims. Every caller moves to the shared code and the old copies are
  deleted in this PR.
- A copy that stays gets a real category (design §6) and a reason, edited
  in `tools/dup/baseline.yaml` under D-38. Don't use `temporary`.
- Two groups go to X4 and keep `existing`: `tools/bench_fw.py` 349-359 ~
  469-479 and 611-615 ~ 860-864. Aux 9a (#312) changes those lines, and X4
  starts only after it merges (D-42).
- The guide: only the components under `guide/src/components/` change
  (D-39). Pages, the sidebar, `screenshots.json`, images and
  `guide/synced.json` stay as they are. Diagrams follow `guide/CLAUDE.md`:
  every `<defs>` ID keeps a component-unique prefix, and colours stay bound
  to `var(--dg-*)`.
- Read `.claude/skills/drivelink-tooling/SKILL.md` before changing check
  inputs or workflow path filters (step 2).

## Part 1 (cloud)

1. **Inventory and sizes before.** On the branch's base, rerun
   `python tools/dup.py gate` and apply the ownership rule (design §11) to
   `build/dup/gate/dup-report.json`. Confirm the 67 groups, and list in the
   PR the reported near-miss and semantic groups X7 owns from the latest
   deep artifact. Check open PRs of other initiatives for overlap. Install
   the H723 and ESP-IDF toolchains (`tools/setup_linux.sh`; see
   `docs/development.md`) and record text, data, BSS and binary sizes of the
   ESP32-S3 generic image, the S3 aux images (`aux-s3-spi`, `aux-s3-i2c`,
   `aux-s3-i2c-100khz`), the H723 app and the H723 loader. Every one of
   them links `hwcaps/`. If the cloud can't build an image, stop and ask the
   user: Part 2 doesn't cover sizes.
2. **`tools/genlib/`: one generator driver** (D-40). Make a new Python
   package `tools/genlib/` with a README. It holds the code both generators
   repeat: `normalize` and `read_text`, the write-or-check loop with its
   owned-folder orphan sweep and its `stale`/`updated`/`orphan`/`removed`
   messages, and the YAML loader that rejects duplicate keys (`model.py` in
   both). Each generator passes its own name and owned folders. Name
   modules so they can't collide with each generator's own `model`,
   `emit_cpp` and `emit_docs`. Share only code that behaves the same: the
   two `pascal()` functions split names differently, so they stay apart.
   Then update:
   - `tools/gen/gen.py`, `tools/hwcaps/gen.py` and both `model.py` files;
   - every caller of the generators (grep CMake files, `.github/workflows/`,
     `tools/validation/`, `tools/setup_*`): they must still work run from
     any folder;
   - `tools/validation/checks.py`: `tools/genlib` added to the inputs of
     every check that lists `tools/gen` or `tools/hwcaps`, and a `genlib`
     tests step in `plans.plan_gen`;
   - `docs.yml`: `tools/genlib/**` next to `tools/gen/**`;
   - `docs/development.md`, `tools/gen` and `tools/hwcaps` docs where they
     describe the driver.

   Tests: `tools/genlib/tests/` cover check mode against write mode,
   CRLF normalisation, stale and orphan files, and duplicate YAML keys
   (including merge keys). `python tools/gen/gen.py --check` and
   `python tools/hwcaps/gen.py --check` pass with no generated file in the
   diff. The generator and hwcaps generator tests pass. Owned groups:
   `gen.py` 44-57, 96-127 and 127-136 and `model.py` 58-84, with their
   near-miss and semantic copies. Explain the `planning_data.cpp` ~
   `model.py` semantic pair in the PR (a C++ loader on the host against the
   generator's validation).
3. **hwcaps C++** (D-41). Share the lookup loops where one helper reads
   better: the const and mutable `findUnit`/`findFreq` pairs and the
   claim-counting loops in `hwcaps/src/checker.cpp`, `findPool` and
   `findOverlay` in `hwcaps/src/mcu.cpp`, and `checker.cpp` 431-435 ~
   662-666 and 684-688 ~ 705-709. The `PinFunction` switches and the enum
   lists in `types.hpp` and `checker.hpp` get categories, most likely
   `coincidental`. Tests: the hwcaps tests (`hwcaps/test/`), the native
   layout and allocation tests, and the host tests that run the checker.
   Each changed path gets a test that fails if a conflict kind or the claim
   count changes.
4. **Host tools.** Reduce the real repeats in `host/ros/drivelink_hardware`
   (`system.cpp`, `mapping.cpp`, `system.hpp`), `host/ros/drivelink_bringup`
   (`diagnostics.cpp`, `recovery.hpp`), `host/cli` (`format.cpp`,
   `format.hpp`, `main.cpp`, `config_plan_report.cpp`), `host/vdev/src/main.cpp`
   (including its group with `host/ros/drivelink_hardware/test/harness.cpp`)
   and `host/config_yaml/src/parse.cpp`. Categorize the rest, along with the
   reported near-miss groups (`mapping.cpp` 43-54 ~ 56-67 and 186-200 ~
   203-217) and the semantic `format.cpp` ~ `system.cpp` pair. Tests: the
   host tests (`host-linux`), the CLI's tests and the ROS package tests
   (`ros`). Pure logic that moves gets a unit test.
5. **Tools scripts.** Reduce or categorize the groups in `tools/doctor.py`,
   `tools/package_h723.py` ~ `tools/package_win.py`, `tools/package_linux.py`,
   `tools/setup_windows.py` ~ `tools/validation/toolchains.py`,
   `tools/stamp_app_descriptor.py` ~ `tools/stamp_h723_descriptor.py`,
   `tools/validation/{scheduler,state,checks}.py` (with its
   `tools/tests/validate_tests/test_affected.py` copy) and `tools/vendor.py`.
   Do the same for the reported groups: the `setup_windows.py` near-miss
   copies (160-171 ~ 226-237, and 194-213 ~ 240-259 ~ 262-281) and the
   three-copy semantic groups (`apt_repo.py` ~ `setup_windows.py` ~
   `validation/state.py`, and `guide_sync.py` ~ `release.py` ~
   `version.py`). Leave the two `bench_fw.py` groups alone (D-42). Tests:
   `tools/tests/`, with a unit test for each new helper. Record whether
   `setup_windows.py`, `doctor.py` or `validation/toolchains.py` changed:
   that decides B2.
6. **Guide components** (D-39). Reduce the repeats in
   `guide/src/components/ProtocolCodes.astro` and `ProtocolModules.astro`,
   and the SVG `<defs>` copies across `guide/src/components/diagrams/*.astro`
   (`BenchWiring`, `ImuWiring`, `Ros2Control`, `ServoWiring`, `SystemPaths`,
   `LoopArchitecture`, `OtaLifecycle`, `SafetyState`, `PiUartWiring`,
   `WireFrame`, `AgentLease`). Use a shared component that takes the
   diagram's ID prefix, so every page keeps the same IDs. Check: build the
   guide on the base and on the branch (`python tools/guide.py prepare`
   then the build, or `python tools/validate.py --only guide`), and diff the
   built HTML. It must be identical apart from hashed asset names. Name
   the diff command and its result in the PR.
7. **Baseline, docs, sizes and checks.** Run `python tools/dup.py update`.
   Give every X7 group that stays a real category and reason. Confirm that
   no X7 group is left `existing` apart from the two X4 now owns. Rebuild
   the step 1 images with the same settings and put the sizes in the PR.
   Any growth goes to the user before the size check closes. Update the
   READMEs that are affected (`hwcaps/README.md`, `tools/genlib/README.md`
   and any others). Run `python tools/validate.py affected` and name in the
   PR what ran and what is left to CI.

## Part 2 (bench PC, `/bench-run`)

- **B1.** Needed only if step 3 changed `hwcaps/` sources; otherwise the
  PR says so and B1 drops. Run unloaded under the shared lock, with the
  standing approval for pins the inventory declares unconnected (docs/bench.md):
  - on the ESP32-S3: HIL-CORE-LAYOUT and HIL-CORE-SMOKE;
  - on the H723: HIL-H723-SHARED and HIL-H723-MOTOR;
  - with the S3 aux image: HIL-AUX-BARE.

  Restore the normal image, the saved layout and the disarmed state.
  Record the runs in the hardware log. A board that is missing defers its
  cases to the hardware checklist with their pass criteria.
- **B2.** Needed only if step 5 changed `tools/setup_windows.py`,
  `tools/doctor.py` or `tools/validation/toolchains.py`. Run
  `python tools/doctor.py --for all` once on Windows, plus the
  `tools/tests` cases for the changed module.

If neither B1 nor B2 is needed, the PR goes ready from the cloud (D-36).

## Gate and exit criteria

- The affected checks in CI. No `ci:full`.
- These checks the affected set misses, run by hand: the guide HTML diff
  (step 6), the image sizes before and after (steps 1 and 7), and Part 2.
- The `dup` gate reports 0 new, grown or stale groups. No X7 group is left
  `existing` apart from the two `bench_fw.py` groups X4 now owns.
- Both generators' `--check` passes, and no generated file changes.
- No wire, safety-rule, CLI-output or ROS-interface change. No image grows
  without the user's approval.
- New helpers have unit or native tests. `tools/genlib/` has a README.
- Part 2 is done, or its cases are deferred in the hardware checklist.
