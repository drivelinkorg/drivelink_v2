# Q6b — Size and stack trend

The plan for phase Q6b of [Static analysis](roadmap.md#q6b--size-and-stack-trend), planned with
the user on 2026-12-26. Progress, results and the handoff are in the PR description. It
implements design §8, with D-1, D-6, D-43, D-44 and D-60 to D-62.

**Goal:** one open issue shows the flash, the static RAM and the largest stack frames of every
firmware image, brought up to date each night. A value that grew by more than its step gets a
mark and a comment.

**Not in scope:** a check that fails a build or a pull request (D-6), the heap and the stack marks
of a running board, sizes of the host programs, any change to what a device does.

**Size:** about 700 to 900 lines. Difficulty 4, importance 4.

## What was measured

On ELF, map and `.su` files of builds from 2026-12-26 on the PC:

- **Flash is the size of the `.bin`.** The segments of an ESP32-S3 ELF add up to 566,091 bytes for a
  `.bin` of 508,016.
- **RAM needs a rule for the ESP32-S3.** Its `*dummy` sections (`.dram0.dummy`, `.ext_ram.dummy`,
  `.flash_rodata_dummy`) only reserve addresses, and `size` counts them as bss. Instruction and data
  RAM are one memory at two addresses: the length of `iram0_0_seg` is the whole of it.
- **The regions are in the map.** The ELF's sections, sorted into the map's *Memory Configuration*,
  give each region's use on the S3, H723 and F411. The fixture writes no map yet.
- **Frames can be told apart by image.** One build folder holds the H723's app and loader, and
  another the F411's app and bootloader. A `.su` file belongs to an image when the image's map
  lists its object file, and a function in it when the ELF has a symbol for it: the linker drops
  those that nothing calls (found in the review: 640 bytes for a function that the H723's app
  doesn't have). The result has the frames Q2b measured, such as 872 bytes in `consoleTask` and
  808 in `runBoot`.
- **ccache restores the `.su` files** on a hit: tried with 4.9.1 and 4.14.4. The versions in the CI
  images were not tried.
- **CI builds all of this in 1 to 3 minutes per job** with its caches.

## Order with other PRs

Q5a ([PR 500](https://github.com/drivelinkorg/drivelink_v2/pull/500)) is open at the same time and takes
D-55 to D-59, so this phase's decisions start at D-60. Both change `docs/development.md` and this folder.
Whichever merges second takes `main` in and runs `python tools/decisions.py`.

## Steps

1. **The files to read.** `drivelink_warnings()` adds `-fstack-usage` next to the limit, so every
   microcontroller build writes the `.su` files and CI's compiler caches serve the nightly build.
   The fixture's link writes a map. Tests: `test_cmake_warnings.py`, whose rules for the helper
   cover the flag.
2. **`tools/size_trend.py measure`.** It reads the images of the build folders it is given, prints a table
   and writes JSON. Standard library only, and no toolchain: it parses the ELF headers itself.
   - One table in the tool lists the 12 images: S3 generic, `r8-xip` and `r2-xip`; S3 aux SPI and
     I2C; H723 app and loader; F411 app and bootloader, each for SPI and I2C; the fixture. Not the
     100 kHz, bench, hang and test images.
   - Each image has its flash, its RAM per region, each with its limit, and its five largest
     frames with their functions. The limits come from the build: the map's regions, and the app
     slot of the partition table for the S3. Internal RAM of the S3 is one value, without the dummy
     sections; PSRAM is another.
   - A missing ELF, map or `.bin`, and an image without a `.su` file, is an error that names the
     image, and outside ESP-IDF also a C++ object file without one. The others are still measured.
   - Tests in `tools/tests/test_size_trend.py` with small ELF, map and `.su` files made by the test.
     One test fails when a folder in `firmware/targets/`, `aux_controller/targets/` or the fixture
     has no image in the table.
3. **`tools/size_trend.py issue`.** It takes the JSON of all jobs and the issue as it is, and makes the
   new text.
   - **Text:** one table with a row per value: now, its limit, the share used, the change since the
     last run and in 30 days, and the mark. Then the largest frames, the commit with the run, the
     range since the last run as a compare link, and what the marks mean. Values above 90 % of
     their limit are listed, without the regions that a linker script reserves whole.
   - **Marks** (D-61): over 1 % of the limit since the last run, or over 3 % in 30 days; for the
     largest frame over 64 bytes since either.
   - **Comment** (D-62): only for a mark that the last text didn't have. Each growth since the last
     run is a new mark. A mark links the commits between which its value grew.
   - **History:** in the issue itself, in a hidden block of JSON: a point per commit for 35 days,
     then one per month for a year. It stays below GitHub's limit of 65,536 characters by dropping
     the oldest months. A block that can't be read starts a new history and says so in the text.
   - An image that wasn't measured keeps its last values and is named. A run on a commit that is
     already the last point adds none. An older run that is run again changes nothing.
   - Writing goes through `tools/github_rest.py`, not `update_issue`, whose issue closes. The label is
     `size-trend`.
   - Tests with the fake GitHub: first run, quiet run, each mark, a mark that stays without a second
     comment, a missing image, a broken block, the length limit.
4. **`.github/workflows/size-trend.yml`.** Each night at 05:11 UTC on `main`, by hand, and on a pull
   request that changes the workflow, the tool or `cmake/DriveLinkWarnings.cmake` (D-44).
   - Four jobs build with the checks that exist and measure: `fw-s3-package`, `aux-s3`,
     `fw-h723-package` with `aux-f411`, and `fixture`, each in the image its job in `ci.yml` uses. They
     restore that job's compiler cache and save none.
   - The last job gathers the results. On `main` it writes the issue, and it alone may
     (`issues: write`). On a pull request it prints the text to the job summary and posts nothing.
     It also runs when a build failed, and the run is then red.
   - Tests in `validate_tests`: the workflow builds every image of the table, its cache inputs
     match `ci.yml`, its permissions, and that it posts on `main` only.
5. **Docs.** `docs/development.md` (a section, the note on `-fstack-usage`, the caches),
   `docs/adding-a-target.md` (the row in the table), the fixture's README if it lists its outputs, design
   §8, and the index in `docs/README.md` if it needs it.

**Stop and ask** when the CI images' ccache doesn't restore `.su` files, when an image's numbers can't be
explained, or when the same CI job still fails after two attempts.

## Part 1 — the cloud session

All five steps, and the Arm half of the proof that the flag changes no code
([how](../../docs/development.md#comparing-firmware-code-toolscompare_codepy)): the H723, F411 and fixture builds
before and after step 1, in the same folder, with `tools/compare_code.py`. Only version strings and app
descriptors may differ. It needs `arm-none-eabi-objdump`, which is in CI's `arm` image. If
that can't be made to work there, it moves to B0.

## Part 2 — the PC

With `/bench-run <pr>`. No board is connected, flashed or opened.

- **B0. The ESP32-S3's code.** The S3 `generic` image and the S3 aux SPI and I2C images, built from the
  branch's merge base and then from the branch in the same folder, compared with
  `tools/compare_code.py`. **Pass:** nothing differs but version strings and app descriptors.
- **B1. The tool on Windows.** `size_trend.py measure` on the PC's builds of all 12 images.
  **Pass:** every image is measured. Flash and RAM are within 256 bytes of CI's for the same commit,
  and the five largest frames are the same functions.

## Gate

- One run of `size-trend.yml` on the PR: all 12 images measured, and the text it would post read in
  the job summary.
- B0 and B1. No `ci:full`: nothing depends on the host's architecture. No bench run: no device behaves
  differently.
- The PR records the time of each job.

## After the merge — the PC

- **M1.** Start `size-trend.yml` by hand on `main`, twice. **Pass:** the first run opens the issue with
  12 images. The second edits it and adds neither a point nor a comment. The first scheduled run
  is green.

## Exit criteria

- Every image has its flash, RAM and frames in the issue, with limits that match the linker
  scripts and partition tables.
- A growth over the step gives one mark and one comment, shown by the tests.
- A new target without a row fails a test.
- No pull request that leaves the trend's files alone runs the workflow.
