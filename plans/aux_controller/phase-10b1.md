# Phase 10b1 — Aux updates from the host (core v15)

The host updates an F411 aux through the main: a new core family,
`AuxUpdate` (**core v15**), carries the image, and the `link.aux` node
streams it to 10a's bootloader over aux link v4 from its own loop. The
library, CLI, agent, ROS, vdev and the Python HIL reference follow in the
same change. The GUI's dialog is Phase 10b2. Design:
[design.md](design.md) §8. Decisions: D-34 to D-40 in
[decisions.md](decisions.md). Agreed with the user on 2026-12-22.

## Starting

- The branch is `aux_controller-phase-10b1`, based on `handbook-e6`
  ([#350](https://github.com/drivelinkorg/drivelink_v2/pull/350), open) with
  `main` merged in for 10a's bench fixes (the bootloader stack). The PR
  targets `handbook-e6` and moves to `main` once #350 merges (D-36).
- Read: [workflow.md](workflow.md), the 10b sections of
  [implementation.md](implementation.md), design §8,
  [aux-link.md](../../docs/protocol/aux-link.md),
  [ota.md](../../docs/protocol/ota.md) (the offset and SHA rules this family
  borrows), the [mod_aux_link README](../../firmware/components/mod_aux_link/README.md),
  the [bootloader README](../../aux_controller/bootloader/README.md) and the
  `CLAUDE.md` files on the path of every file you edit.
- The safety rules and aux link v4 don't change; ask before changing one.
  The bootloader images have about 2.4 KB left: add nothing to them.

## The wire (core v15, family 10 `AuxUpdate`)

Integers are little-endian. Exact lengths are required.

| Op | Request body | Reply body |
|---|---|---|
| BEGIN 1 | node type u8, node instance u8, size u32, SHA-256 [32], MCU u8, board ID u16, image name [16] | empty |
| WRITE 2 | offset u32, length u16 (1..512), bytes | next_offset u32, free u16 |
| FINISH 3 | empty | empty |
| ABORT 4 | empty | empty |
| STATUS 5 | empty | 59 bytes: state u8, error u8, node type u8, node instance u8, size u32, next_offset u32, programmed u32, free u16, chunk u16, erase_done u8, erase_total u8, hold_reason u8, error_detail u32, SHA-256 [32] |

- **States:** Idle 0, Entering 1, Erasing 2, Receiving 3, Verifying 4,
  Starting 5, Done 6, Error 7. Entering to Starting are active.
- **BEGIN** is accepted at once; the host polls STATUS until Receiving and
  sends from its `next_offset`, which is not 0 when the aux resumes. The same
  node, size and SHA-256 while active is accepted again without effect;
  another image is Busy/AuxUpdateActive.
- **WRITE** appends at `next_offset`. A range wholly below it is acknowledged
  without a comparison (the SHA-256 covers it); any other offset is
  InvalidArgument/AuxUpdateOffset with `next_offset`. A chunk larger than
  `free` is Busy/AuxUpdateFull with `next_offset` and `free`.
- **FINISH** needs every byte accepted; the node programs the rest, has the
  aux verify it, and starts the new app. Done means the new app answered HELLO.
- **ABORT** before the aux erased anything starts its app again. After that the
  aux stays in its bootloader (`AuxInBootloader`) until an update completes.
- **Armed:** all but STATUS need disarmed. An active update refuses ARM with
  Busy/AuxUpdateActive. Aux updates and OTA transactions refuse each other.
- **New details:** AuxUpdateActive 76, AuxUpdateOffset 77, AuxUpdateFull 78,
  AuxUpdateImage 79.

## Steps

Commit at the end of each step (`aux_controller 10b1: <what>`).

1. **Protocol.** `registry.yaml` (family, ops, states, errors, details), core
   v15, the body codecs shared by firmware and host, the F411 image names and
   their link clocks, regenerated outputs. Tests: codec round trips, exact
   lengths, malformed bodies.
2. **Update driver.** A pure driver in `mod_aux_link` over the engine: entry
   from a running or version-mismatched app, a hung app (NRST, up to three
   pulses, when the line is wired) and an aux already in its bootloader; the
   check of MCU, board ID, bus and clock before UPDATE_BEGIN; streaming,
   resume, verification, start, abort. `Bus` reports its clock. `link.aux`
   reports `updating`. Tests over `FakeBus` against the real `LinkSlave` and
   `Updater`: each entry path, lost frames, an aux reset in every state, a
   power cut and resume, each refusal, SPI and I2C.
3. **Core.** The interface a node offers, the `AuxUpdate` service with its
   buffer (allocated at boot only when a node offers updates, and in the RAM
   estimate), the command handler, the ARM gate and the OTA exclusion. Tests:
   every op and refusal, armed, buffer flow, threaded handoff.
4. **Simulator.** `bus.sim` hosts an aux with a bootloader and RAM flash, so
   vdev runs the whole path. Tests: a full update through the core.
5. **Host.** Library (`AuxImage`, begin/write/finish/abort/status, the whole
   update with progress and resume), CLI `aux-update`, `aux-update-status`,
   `aux-update-abort`; the version check with `--allow-version-mismatch`;
   agent routing; ROS detail names; the Python reference; an end-to-end vdev
   test in the HIL suite. A bench case `update` in `aux_hil_bench.py`.
6. **Docs.** `docs/protocol/aux-update.md`, core, agent and aux-link docs, the
   affected READMEs, design §8, the hardware checklist, `docs/bench.md`.

## Gate

The affected set with `ci:full`; `aux-f411` and `tools/version.py --check`
once locally on Windows. Part 2 on the bench.

## Part 2 — bench (`/bench-run`)

- **B0** flash the main (H723) and the F411 with this branch's images.
- **B1 SPI:** update the F411 from the host; the new app's HELLO and cyclic
  return. Record the time and rate.
- **B2 I2C:** the same at 400 kHz with the S3 aux at 0x28 on the bus, which
  must stay cyclic. The `i2c_100khz` image is refused before any erase.
- **B3 Interrupted:** cut the host mid-WRITE, then resume; pulse NRST
  mid-erase, and the same update finishes; pulse it mid-transfer, then a new
  update recovers.
- **B4 Hung app:** the `hang` image updated through the NRST window on the
  1 kHz SPI loop, and on the 100 Hz I2C loop.
- **B5 Timing:** loop execution time and overruns during an update; every
  task keeps more than 1 KB of stack.

## Exit criteria

- The host updates an aux from each entry state on vdev and in the native
  tests, and on the bench over SPI and I2C.
- No interrupted update leaves an aux that a new update can't recover.
- ARM is refused from BEGIN until the aux is cyclic again.
