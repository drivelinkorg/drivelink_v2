# X8 — HIL fixture

Agreed on 2026-12-26. The [roadmap](roadmap.md#x8--hil-fixture) gives the area,
and design §11 and the roadmap's "Every reduction phase" give the ownership
rule. Progress, validation and handoff are in the draft PR.

X8 covers `fixture/`. At `main` `936b441f` the gate holds 989 groups, 361 of
them `existing`, and X8 owns 71: 62 with production copies, nearly all in
`common/src/codec.cpp`, `common/include/.../codec.hpp` and `src/main.cpp`, and 9
in the fixture's native tests. The group `led_code.hpp` ~ `protocol.hpp` has a
copy in `firmware/platforms/stm32/` and stays X5's.

A local deep run on that commit reports two groups owned by X8 that score 5 or
more, both near-miss at 0.96 with score 6: the nine encode functions and the nine
decode functions of `codec.cpp` that share one shell. Step 2 removes them. The
CRC-16 group that also scores 6 has a copy in `protocol/`, which was X2's area.

Decisions taken while planning: D-58 (one field list per message), D-59 (golden
bytes first) and D-60 (the bench runs with `/bench-run`).

Difficulty 5, importance 5. One PR, an estimated 1,500–2,000 changed lines (the
baseline file is written by `dup.py`).

## Rules for this phase

- The wire stays byte for byte the same: Fixture Protocol v4, its status codes
  and which request gets which error. `fixture/docs/protocol.md`,
  `kProtocolVersion` and the Python client (`host/test/bench/fixture.py`) don't
  change.
- The pin policy, the reset-line code (`reset_lines.cpp`), the PIO programs, the
  capture and quadrature interrupt paths and the order of the teardown stay as
  they are (`fixture/CLAUDE.md`).
- `fixture/common/` stays free of the Pico SDK and allocates nothing.
- No shims: every caller moves to the shared code and the old functions are
  deleted in this PR.
- Growth of the image's flash (`text` + `data`) or RAM (`data` + `bss`) needs the
  user's approval. The base is 68,408 bytes of flash and 173,852 of RAM.
- [PR 475](https://github.com/drivelinkorg/drivelink_v2/pull/475) (static
  analysis Q2a) changes the fixture's CMake files and `test_pin_policy.cpp`. X8
  leaves those alone, and its code also compiles with that PR's flags:
  `-Wconversion -Wshadow -Wdouble-promotion -Wsign-compare`.
- A copy that stays gets a real category (design §6) and a reason, under D-38.
  Don't use `temporary`.

## Part 1

1. **Golden bytes.** `test_codec.cpp` gets the expected bytes of every payload
   type, written from `fixture/docs/protocol.md`, and cases for a payload that is
   one byte short or long, a count over its limit and a buffer that is too small.
   They pass on the old codec before step 2 starts. Tests: `fixture*` cases of
   `native`.
2. **One field list per message.** A new header in `fixture/common/` has a
   bounds-checked payload writer and reader. `codec.cpp` lists each message's
   fields once and uses the list in both directions. The overloads
   `encodePayload()` and `decodePayload()` replace the 43 named functions. Tests:
   the same cases with unchanged expected bytes, and unit cases for the writer and
   reader.
3. **One request handler.** `main.cpp` decodes, executes, encodes and sends in one
   function template. HELLO, SELF_QUAL and REBOOT_TO_BOOTSEL keep their own steps
   around it. Tests: the `fixture` build.
4. **Hardware helpers.** The pin release loop of `gpio_hw.cpp`, the start and
   result steps of `quad_hw.cpp`, and the channel table of `board_pins.hpp`. Tests:
   the `fixture` build.
5. **Baseline and docs.** `python tools/dup.py update`, then a category and a
   reason for every X8 group that stays. `fixture/README.md` and
   `fixture/CLAUDE.md` say how a message is added, the HIL roadmap gets a note for
   phases D and E, and the image sizes go in the PR.

## Part 2 (bench PC, `/bench-run`)

The user approves the pin-driving runs then. The Pico 2 needs its harness v1
wiring and the H723 lines.

- **B0.** Flash the Pico 2 with the branch's fixture image and run its
  self-qualification. Pass: `HELLO` reports the branch's version and protocol 4,
  `SELF_QUAL` passes with 0 underruns.
- **B1.** ESP32-S3: `python tools/hil.py run --suite fixture`. Pass: no failure and
  no rerun.
- **B2.** STM32H723: the `fixture` and `recovery` suites
  (`tools/hil.py run --board h723`). Pass: as B1.

A board or harness that is missing defers its step to the hardware checklist with
a named later phase.

## Gate and exit criteria

- The affected checks in CI. No `ci:full`.
- The golden bytes are the same before and after step 2.
- The image doesn't grow, or the user approved the growth.
- The `dup` gate reports 0 new, grown or stale groups, and no X8 group is left
  `existing`.
- Part 2 passed or is deferred as above.
