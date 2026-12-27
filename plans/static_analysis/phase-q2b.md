# Q2b — The stack-frame limit

The plan for phase Q2b of [Static analysis](roadmap.md#q2b--the-stack-frame-limit), agreed on
2026-12-26. Progress, results and the handoff are in the PR description. It implements the
frames of design §3, with D-8, D-18, D-25, D-34 and D-45 to D-48.

**Goal:** no first-party function of a microcontroller build has a stack frame over 1,024
bytes, and the compiler refuses one. What the firmware does stays the same.

**Not in scope:** the sum over a call chain, vendored code, native and host builds, any change
to the wire, timing or a safety rule.

**Size:** about 500 to 700 lines. Difficulty 6, importance 8.

## What was measured

At `37e726e7` with `-fstack-usage` on every first-party target: the ESP32-S3 generic image, the
S3 aux images, the S3 HIL app, every H723 and F411 image, and the fixture. Eight functions are over the
limit:

| Function | Bytes | Built for |
|---|---|---|
| `main` of the F411 bootloaders | 18,152 | F411 |
| `hwcaps::checkLayout` | 2,368 | S3, S3 aux, H723, F411; linked in none |
| `Reporter::Impl::encodeEntriesPage` | 1,888 | S3, H723 |
| `Reporter::Impl::sendCounterDeltas` | 1,520 | S3, H723 |
| `fw_update::runBoot` | 1,400 | H723 loader; built for the F411, not linked |
| `aux_link::decodeReply` | 1,152 | S3, S3 aux, H723, F411; linked in none |
| `aux_link::decodeState` | 1,136 | the same |
| `LinkSlave::buildCyclicReply` | 1,136 | S3 aux, F411 app and bootloaders |

- The design's table didn't have `buildCyclicReply` and the F411's `main`. The bootloaders' own
  limit of 20,480 bytes allowed the latter.
- The fixture has none, and no function has a frame of unknown size.
- `-Wstack-usage` works on the Xtensa compiler (GCC 14.2) as on Arm. It also reports a frame of
  unknown size.

## Order with other PRs

X5 ([PR 482](https://github.com/drivelinkorg/drivelink_v2/pull/482)) also rewrites the decoders
in `cyclic.cpp`. The user chose not to wait: whichever merges second resolves the conflict. If X5
is first, take `main` in and redo step 1 on its version before Part 2.

## Part 1 — code

1. **Aux link.** `decodeState` and `decodeReply` decode into the caller's state, and the copying
   versions go (D-45). `LinkSlave` holds the state that `buildCyclicReply` fills. Tests: the
   `aux_link` cases of `protocol`, the engine's native tests, aux-native `link_slave` and
   conformance.
2. **`checkLayout`** takes the `LayoutChecker` from its caller. Tests: hwcaps, allocation solver.
3. **Diag reporter.** Both functions use one buffer of the reporter, for they run only in its
   task. The task's stack shrinks by what the reporter grows (D-48, after the PR review). No
   native test compiles the reporter; the target builds do. B1 measures the stack, and the
   rest of its device check goes to Q8.
4. **`runBoot`.** The steps of the engine stay functions of their own, so only the running one's
   frame is on the stack. Tests: `fw_update`.
5. **F411 bootloader** (D-46). The objects of `main` become static, constructed at the same point
   as now, without a destructor that runs. `boot_bytes` goes from 24 KB to 8 KB. README.
6. **The limit** (D-47) in `drivelink_warnings()`, for every build that isn't for a desktop
   operating system. The F411's own limit goes. The guard test covers the flag. A frame over the
   limit is tried once on each toolchain and must fail the build.
7. **Finish.** `docs/adding-a-target.md`, `docs/development.md`, the design and the roadmap; the
   frames and image sizes before and after; `tools/compare_code.py` against the build of
   `37e726e7`, with each function that differs listed; a file in
   [hardware-checks](../hardware-checks/README.md) for Q8 with the diag and aux link changes.

**Stop and ask** when a fix would change behaviour, or when the same CI job still fails after two
attempts.

## Part 2 — the bench PC

With `/bench-run <pr>`, on the final code with `main` taken in. Boards unloaded, driver supply off.

- **B0.** Boards and wiring identified, configurations saved, the new H723 loader and app and the
  new F411 bootloader and app flashed.
- **B1. H723 over USB:** the `bare` suite, an update that is confirmed, and one that isn't, which the
  loader rolls back. **Pass:** the right image runs in the right slot each time.
  Then the diag task's stack (D-48) on the H723 and on an ESP32-S3, which has to be connected:
  the `bare` suite, `diag-entries`, `events` while a counter moves, and `task-stats`; on the S3 with
  the normal and the bench image. **Pass:** more than 1,024 bytes free. The new marks go into
  the HIL stack baselines. If one is lower, the stack grows, and the check runs again.
  Delete the generated `sdkconfig` files first ([development guide](../../docs/development.md)):
  an old one keeps the 4,096 bytes.
- **B2. H723 with the fixture:** the `recovery` suite. **Pass:** every case.
- **B3. F411 on the aux harness,** SPI and I2C: `boot`, `window`, `hold` and `update` of
  `aux_hil_bench.py`, with a cut and resumed update. **Pass:** every case. Also the lowest free
  stack of the bootloader after an update, read with a debugger: more than 1 KB. Startup
  doesn't fill the stack, so fill `0x20000000` to `0x20002000` with a pattern first, halted at
  reset.
- **B4.** Boards restored, hardware log, board notes.

## Gate

- `ci:full`, on `amd64` and `arm64`.
- The table of frames before and after, and B0 to B3.

## Exit criteria

- Every microcontroller build has the limit, and none has an exception.
- Every function whose machine code changed is listed with its reason.
- The update, rollback and hold of the H723 and the F411 pass on the bench.
