# X9a — Firmware and aux tests

Agreed on 2026-12-25. The [roadmap](roadmap.md#x9a--firmware-and-aux-tests)
gives the area, and design §11 and the roadmap's "Every reduction phase" give
the ownership rule. Progress, validation and handoff are in the draft PR.

X9a covers the native tests in `firmware/test/` and `aux_controller/test/`. At
`main` `c06dce19` the gate holds 1,107 groups, 597 of them `existing`, and X9a
owns 236: 180 inside `firmware/test/`, 46 inside `aux_controller/test/`, 2
across both, and 8 with a copy in `host/test/` or `protocol/test/`. A local
deep run on that commit reports no near-miss or semantic group owned by X9a
that scores 5 or more (the highest is 2). The group
`fake_bus_master.cpp` ~ `firmware/platforms/stm32/bus_master/src/i2c.cpp` has a
non-test copy and stays X5's.

Decisions taken while planning: D-55 (how far to reduce), D-56 (one aux test
endpoint) and D-57 (the STM32 shims now, no bench run).

Difficulty 5, importance 5. One PR, an estimated 2,000–3,000 changed lines
(the baseline file is written by `dup.py`).

## Rules for this phase

- Only test code, test support, their CMake files and docs change. No
  production source changes.
- Every test case keeps its name and what it checks. Shared code holds
  fixtures, set-up and look-ups; the steps and CHECKs of one case stay in that
  case, as `test-arrange` with a reason (D-55).
- No shims: a helper's old copies are deleted in this PR.
- Helpers in a real-time path allocate nothing (`firmware/test/CLAUDE.md`).
- One check gets stricter: the module tests' own `active()` helpers fall back
  to "anything blocks ARM" when the diagnostic slots run out. They move to
  `diag_active::safetyActive()`, which asks for the exact code.
- A copy that stays gets a real category (design §6) and a reason, under D-38.
  Don't use `temporary`.

## Part 1

This session runs on the user's PC, so the Windows runs the roadmap lists as
Part 2 are part of these steps.

1. **Starting point.** Build both native projects on the base on Windows, and
   save the list of test cases and the assertion counts of every test program.
2. **Module tests.** A header `firmware/test/native/tests/module_test_support.hpp`
   with the manual scheduling guard, layout entries, boot, command group, item
   get and set, command send and report look-up. The motor, servo, aux link, aux
   types and IMU module tests use it, along with `core_test_modules.hpp` where
   that is the narrower home. Tests: the module test files.
3. **Core, boot and update tests.** The core tests' shared names, `test_fw_update.cpp`'s
   power-cut loops, `test_stm32_boot.cpp`'s reset causes, and the slot check and
   reset of the fake motor and servo hardware. Tests: the files changed.
4. **Aux tests.** `aux_controller/test/support/include/aux_test/` gets the link
   endpoint both test masters use (frame build and decode, mailbox pumping,
   CONFIGURE and START); each master keeps its own delivery (D-56). The engine
   and conformance tests share their steps through `aux_link_rig.hpp`. Tests:
   `aux-native`, and the native engine and conformance tests.
5. **STM32 driver tests.** One header for the interrupt model (PRIMASK, NVIC) and
   the hooked register, used by the I2C, SPI and USART shims. Each keeps its own
   register layout and model (D-57). Tests: the three driver test programs.
6. **Baseline and docs.** `python tools/dup.py update`, then a category and a
   reason for every X9a group that stays, the UART scripts' five groups
   included. Update `aux_controller/test/support/README.md`,
   `firmware/test/CLAUDE.md` and the roadmap.

No Part 2: nothing in this phase runs on a board (D-57).

## Gate and exit criteria

- The affected checks in CI. No `ci:full`, no bench run.
- `native` and `aux-native` pass on Windows.
- The list of test cases is the same before and after, and a lower assertion
  count is explained in the PR.
- The `dup` gate reports 0 new, grown or stale groups, and no X9a group is left
  `existing`.
