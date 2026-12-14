# ESP32-S3 firmware images — Status

[Design](design.md) · [Roadmap](roadmap.md). Every phase is a PR into the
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
| V0 | Plans: design, roadmap, status | | 2 | 6 | in review | on the branch |
| V1 | Configuration fragments and the 4 MB layout | V0 | 4 | 8 | planned | |
| V2 | bench_fw.py `--image` | V1 | 3 | 6 | planned | |
| V3 | Packaging and image names | V1 | 3 | 7 | planned | |
| V4 | CI matrix and size check | V3 | 3 | 6 | planned | |
| V5 | Pin groups in hwcaps and at boot | V0 | 6 | 8 | in review | [plan](phase-V5.md) |
| V6 | Core v14: image name and closed groups | V1, V5 | 7 | 9 | planned | |
| V7 | HIL runner support | V2 | 4 | 6 | planned | |
| V8 | Guide | V3, V5 | 2 | 5 | planned | |
| V9 | Hardware and HIL (last) | V1–V8 | 6 | 9 | planned | |
| V10 | Promote `esp32s3_images` → `main` | V9 | 3 | 8 | planned | |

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
- **PSRAM that didn't come up** (V5): it opens both pin groups, which is
  right for a board without PSRAM, but on a module whose PSRAM is of the
  other mode GPIO26 is still that chip's select. V1's image configurations
  and V9's R2 board settle whether this can happen
  ([phase-V5.md](phase-V5.md)).

## Handoffs

One short note per finished phase or sub-phase: what later phases can now
use (with links to the READMEs), known limits, and deviations from the
design.

**V0 (plans).** The design, the roadmap and this status file, on
`esp32s3_images`. Nothing to build on yet.

**V5 (pin groups).** The S3 devkit's GPIO33–37 are group `octal` and
GPIO26 group `psram` ([hwcaps README](../../hwcaps/README.md), pin groups).
`core_os::psramMode()` reports the PSRAM that came up; boot turns it into
`CoreConfig::closed_pin_groups` (`core::closedPinGroups()`), which layout
validation and the link checks use. Every other caller, the host included,
keeps both groups closed (`pin_group::kAll`), and vdev reports octal PSRAM so its groups stay closed too. For V6: the byte GET_INFO
carries is `CoreConfig::closed_pin_groups`, already in the GET_INFO bit
order; the host applies it with the `closed_groups` arguments of `pinFlags`,
`isModulePinAllowed` and `CheckOptions`. `hwcaps_hash` is unchanged
(computed with every group closed). Deviation: the phase plan was written
without a planning round with the user ([phase-V5.md](phase-V5.md)).

## Notes for later phases

- **All phases.** Record each hardware check you defer in the
  [hardware checklist](../hardware-checklist.md), naming V9, and list it
  under V9 below.
- **All phases.** `main` keeps moving with other lines (multi-controller,
  HIL, aux). Sync before each phase, and expect conflicts in
  `tools/validate.py`, `docs/development.md`, `docs/bench.md` and
  `tools/hil.py`.
- **V9.** Deferred hardware checks, added by each phase as it closes:
  - V5: [both pin groups close at boot on the N16R8 bench board and a
    layout on GPIO33–37 or GPIO26 is refused](../hardware-checklist.md#esp32-s3-images-pin-groups-v5).
