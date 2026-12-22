# Engineering Handbook — Phase E7c plan

Write the Platforms section of the handbook: the two main controllers, the
virtual device, the layers between the shared firmware and the hardware,
pins, images and memory, the aux controller and the third-party code.
Design §5 (Platforms row) and §6.

A guide phase, run in a cloud session on the integration branch `handbook-e7`
under [Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together).
The orchestrating session holds the decision making for the user, so the open
choices below were taken in this plan. No bench, no photos.

## Pages

All in `guide/src/content/docs/handbook/platforms/`:

| Page | Kind | Subject |
|---|---|---|
| `comparison` (exists) | reference | The generated matrix; links to the new pages |
| `esp32s3` | subsystem | The S3 main controller: cores, peripherals, link, storage, crash record, what stops it |
| `stm32h723` | subsystem | The H723 main controller: loader and app, clock, USB and UART link, watchdog supervision, LED and key |
| `virtual-device` | subsystem | How `drivelink-vdev` runs the real core: native backends, simulated plant and buses, state folder. Using it is E7g's |
| `hardware-layers` | overview | Component, seam, backend, HAL, target: who may know about the hardware, and how one module type reaches a pin on each platform |
| `pins` | subsystem | `hwcaps`: board files, pin flags and groups, units, the checker and its three callers; the pin figures of both main boards |
| `images-and-memory` | subsystem | The three S3 images, partitions, PSRAM and XiP; the H723's flash, RAM and NOR maps |
| `aux-controller` | subsystem | The aux boards (S3 and F411): boards, runtime, outputs and driver enable, its bootloader, what works and what doesn't. The link is E7d's |
| `vendor-libraries` | overview | What is vendored, what comes from an SDK, where each part is used, how it is pinned and checked, the notices |

## Decisions taken here

1. **Pin figures are maps, not board outlines.** `hwcaps` knows each pin's
   number, flags and label but not where it sits on a header. A figure of the
   header would need a source outside the repository, so each figure draws one
   cell per pin in number order (by port on the STM32), coloured and marked by
   use. The mark repeats the colour's meaning, so colour is never the only
   signal.
2. **The figures are checked against `hwcaps/defs/boards/`** by a unit test in
   a file of its own (`guide/tests/test_pin_maps.py`), so a board change can't
   leave a figure wrong unnoticed.
3. **`vendor-libraries` is an overview, not a reference.** A reference page
   needs a generated table, and `generated.json` has no vendor data; adding a
   section is tool work outside a guide phase. The page names parts, uses and
   licences and links to the manifest for versions, so a version bump doesn't
   make it wrong.
4. **Figures for memory** are hand-drawn components: the S3 flash table and
   the H723's three memories, checked against `partitions.csv` and
   `memory_map.json` by `guide/tests/test_memory_maps.py`. The remaining
   diagrams are Mermaid.
5. **The aux controller page describes only what this checkout has** and
   carries `<Incomplete>` and the sidebar badge.
6. **OTA slots and the loader's update steps** get a sentence here and are
   explained by E7b's `firmware-updates`; the watchdog of the control stream,
   arming and faults by E7f; the aux link's frames by E7d.
7. **No `<PhotoSlot>`.** No page needs a photo to be followed.

## Steps

1. Plan, roadmap link, draft PR.
2. The pin map figures with their test; `pins`.
3. `hardware-layers`, `esp32s3`, `stm32h723`.
4. `images-and-memory` with its figures.
5. `virtual-device`, `aux-controller`, `vendor-libraries`.
6. `comparison` links, glossary terms, sidebar group, page count.
7. Every diagram looked at in the built pages, light and dark; the guide
   check; `affected` against `origin/handbook-e7`.

Pages are registered in the sidebar as they are written, so the site builds
at each push.

## Gate

The `guide` check only. No `ci:full`, no bench.

## Exit criteria

- The nine pages follow their templates, with valid `kind` and `sources`.
- Every pin in a figure matches the board's `hwcaps` file (test).
- Every diagram reads in light and dark.
- Agent-doc mismatches, links to add later and decisions worth a row are in
  the PR.

## Size

About 2000–2800 changed lines, no split. D 5, I 6.
