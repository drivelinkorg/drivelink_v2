# ESP32-S3 firmware images — Status

**Finished.** Every phase has merged. New work follows the
[agent workflow](../../docs/agent-workflow.md). This folder is kept as the
record.

[Design](design.md) · [Roadmap](roadmap.md) ·
[Handoffs](handoffs.md). Every phase is a PR into the
`esp32s3_images` integration branch from `esp32s3_images-phase-<id>`,
branched from `esp32s3_images`. The branch was cut from `main` at `e7f995e`
on 2026-12-14, carries the plans (V0) as its first commits, takes `main`
through sync PRs, and is promoted into `main` once (V10). Phases V1 to V8
are verified in the cloud only; every hardware check waits for V9.

States: planned, in progress, in review, merged. A phase split into
sub-phases gets one row per sub-phase, each with its own ratings.

Ratings (1–10) are planning estimates, to choose the agent and model for a
phase. The phase's planning stage re-rates it.
- **Difficulty (D):** how hard it is to get right: reasoning depth, how
  subtle the failure modes are (boot, flash layout, the wire), and whether
  bugs only show on hardware.
- **Importance (I):** what rides on it: how many later phases build on it,
  and the cost of a mistake that ships (a board that won't boot or update,
  the wire, a wrong pin).

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| V0 | Plans: design, roadmap, status | | 2 | 6 | merged | on the branch |
| V1 | Configuration fragments and the 4 MB layout | V0 | 4 | 8 | merged | [#270](https://github.com/drivelinkorg/drivelink_v2/pull/270) |
| V2 | bench_fw.py `--image` | V1 | 3 | 6 | merged | [#274](https://github.com/drivelinkorg/drivelink_v2/pull/274) |
| V3 | Packaging and image names | V1 | 3 | 7 | merged | [#275](https://github.com/drivelinkorg/drivelink_v2/pull/275) |
| V4 | CI matrix and size check | V3 | 3 | 6 | merged | [#281](https://github.com/drivelinkorg/drivelink_v2/pull/281) |
| V5 | Pin groups in hwcaps and at boot | V0 | 6 | 8 | merged | [#271](https://github.com/drivelinkorg/drivelink_v2/pull/271) |
| V6 | Core v14: image name and closed groups | V1, V5 | 7 | 9 | merged | [#280](https://github.com/drivelinkorg/drivelink_v2/pull/280) |
| V7 | HIL runner support | V2 | 4 | 6 | merged | [#279](https://github.com/drivelinkorg/drivelink_v2/pull/279) |
| V8 | Guide | V3, V5 | 2 | 5 | merged | [#282](https://github.com/drivelinkorg/drivelink_v2/pull/282) |
| V9 | Hardware and HIL (last) | V1–V8 | 6 | 9 | merged | [#291](https://github.com/drivelinkorg/drivelink_v2/pull/291) |
| V10 | Promote `esp32s3_images` → `main` | V9 | 3 | 8 | merged | [#292](https://github.com/drivelinkorg/drivelink_v2/pull/292) |

Why the highest ratings:
- **V6 (7, 9):** a wire bump across firmware, host, GUI, vdev and the
  agent, plus an app descriptor format change that OTA relies on.
- **V9 (I 9):** the first time any of this runs on a board: boot of each
  image, OTA from the old 16 MB table, and the nightly on two images.
- **V1, V5 (I 8):** V1 changes the flash layout every later phase builds on;
  V5 changes which pins a layout may use.

## Decisions

Decided with the user in chat on 2026-12-14; the full list is in
[design §2](design.md#2-decisions-in-brief). The most consequential:

- **Three images** (generic, r8-xip, r2-xip), XiP recommended for boards
  with PSRAM, picked manually; octal flash deferred.
- **A 4 MB partition table** for every image.
- **Runtime pin groups** (option B) reported in GET_INFO, in one core v14
  bump with the image name.
- **Armed rules unchanged** in every image.
- **The XiP images ship on the current HIL tests**; nightly covers r8-xip
  and generic; a release needs both green.
- **One integration branch**, promoted to `main` once; hardware tests last.

Confirmed with the user on 2026-12-14 after the roadmap was written:

- **App descriptor:** its format is bumped to carry the image name; the H723
  writes its own name (V6).
- **Aux boards:** the aux S3 board files keep GPIO26 and 33–37 reserved (V5).
- **Bench default:** `bench_fw.py` builds r8-xip by default from V2, before
  V9 tests it on hardware.
- **Generic's nightly:** the normal-image cases only, without rebuilt
  `bench` and `hil-app` images (V7, V9).
- **Branch:** the plans branch `esp32s3_images` is the integration branch.
- **V5** (pin groups) depends only on V0 and may run alongside V1.

## Open points

- **OTA from 16 MB boards** (design §5): checked in V9.
- **An R2 board** for the bench, to test r2-xip and the no-PSRAM fallback.
- **PSRAM that didn't come up** (V5): the generic image (octal,
  ignore-not-found) closes `psram` when it finds none, because a quad chip's
  select may still be on GPIO26; an R0 board loses GPIO26 under it. V9's R2
  board checks the quad case ([phase-V5.md](phase-V5.md)).
