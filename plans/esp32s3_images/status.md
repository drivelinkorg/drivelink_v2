# ESP32-S3 firmware images — Status

[Design](design.md) · [Roadmap](roadmap.md). Each phase is a PR into `main`
from `esp32s3_images-phase-<id>`, branched from `main`. The `esp32s3_images`
branch carries only the plans.

States: planned, in progress, in review, merged.

Ratings (1–10) are planning estimates, as in
[multi_controller](../multi_controller/status.md): **difficulty (D)** is how
hard it is to get right, **importance (I)** is what rides on it. The phase's
planning stage re-rates it.

| Phase | Scope | D | I | State | PR |
|---|---|---|---|---|---|
| V0 | Plans: design, roadmap, status | 2 | 6 | in review | |
| V1 | Configuration fragments and the 4 MB layout | 4 | 8 | planned | |
| V2 | bench_fw.py `--image` | 3 | 6 | planned | |
| V3 | Packaging and image names | 3 | 7 | planned | |
| V4 | CI matrix and size check | 3 | 6 | planned | |
| V5 | Pin groups in hwcaps and at boot | 6 | 8 | planned | |
| V6 | Core v14: image name and closed groups | 7 | 9 | planned | |
| V7 | HIL runner support | 4 | 6 | planned | |
| V8 | Guide | 2 | 5 | planned | |
| V9 | Hardware and HIL (last) | 6 | 9 | planned | |

## Open points

- **Generic's nightly scope.** Proposed: generic's nightly pass runs only the
  normal-image cases, not rebuilt `bench` and `hil-app` images. Pending the
  user; settle before V7.
- **OTA from 16 MB boards** (design §5): checked in V9.
- **An R2 board** for the bench, to test r2-xip and the no-PSRAM fallback.

## Deferred to V9

Each phase adds its hardware checks here and in the
[hardware checklist](../hardware-checklist.md) as it closes.

## Handoffs

None yet.
