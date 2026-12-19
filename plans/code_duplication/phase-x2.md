# X2 — Host wire and library

The plan for phase X2 of [code duplication](roadmap.md#x2--host-wire-and-library),
agreed on 2026-12-18. Progress, results and the handoff are in the PR
description. The rules are design §11, the workflow's Extra rules and the
roadmap's "Every reduction phase" section (D-17, D-32 to D-36).

**Area:** `protocol/`, `host/libdrivelink/`, `host/agent/`.

**Groups it owns** (D-33), from the first deep run on `main` (run
50289610627, artifact `dup-deep`, on `01d386d`): 124 gate groups inside the
area (81 with production copies, 43 in `protocol/test/` and
`host/agent/test/`) and 25 shared with other areas. Among them are copies
in `host/vdev/`, `host/gui/backend/`, `host/ros/`, `hwcaps/`, `fixture/`,
`firmware/components/core/` and `firmware/components/diag/`. Reported
groups scoring 5 or more: the `agent_wire.cpp` drift groups (0.97, 0.94,
0.81, 0.80), the `crc.cpp` CRC-16 and CRC-32 drift (0.85), `aux_link`'s
`cyclic.cpp` against `session.cpp` (0.89), the connection setup in
`agent.cpp`, `session.cpp` and `host/vdev/src/main.cpp`, the persistence
and `agent_wire` hex parsing, the OTA writer against `tools/h723_ota.py`,
and the CRC copies in the fixture and the Python references.

**Not in scope:**
- The Python HIL reference (`firmware/test/uart_comm/protocol.py`) and
  `host/test/bench/fixture.py` are independent reference implementations
  (design §6). They are semantic copies, not gated, and stay as they are.
- Groups whose copies are in files an open PR of another initiative is
  changing (aux 9a #312, aux 9b #313) move to the next phase owning them,
  named in the PR.

## Part 1 (cloud)

Needs nothing from the user's PC (D-36). Set up with `sh
tools/setup_linux.sh host`, `agent`, `dup` and `arm` (as root where it
says). Every step keeps the wire bytes, the safety rules and the
host's threading rules (`host/libdrivelink/CLAUDE.md`, `host/agent/CLAUDE.md`,
`protocol/CLAUDE.md`).

1. **The missing trend says why.** When the deep level's `--history` pass
   fails, `tools/dup.py` keeps the reason, and `summary.md`,
   `dup-report.txt`, `dup-report.json` and the issue's deep section say
   "Trend: none" with it (today the summary says nothing, and the issue
   text says only that the run had no git history). Test in
   `tools/tests/dup/`: a failing history pass gives the reason in each
   report. Record the Windows cause (a reserved file name in an old
   commit) as a known limit in `tools/dup/README.md`.
2. **The groups X2 owns and the sizes before.**
   - Download the `dup-deep` artifact of run 50289610627 (`gh run
     download`), list the groups X2 owns by D-33, and put the list (gate
     groups with their state, reported groups scoring 5 or more) in the PR
     description, not in a committed file.
   - Build on `origin/main` and record the sizes (text, data, bss) of the
     H723 loader and firmware (`fw-h723`, `arm-none-eabi-size` on the
     ELFs).
   - The ESP32-S3 images and the S3 aux builds (`idf.py size`) only if
     ESP-IDF v5.5.2 can be installed in the session (the
     `espressif/idf:v5.5.2` image CI uses, or Espressif's `install.sh
     esp32s3`). Otherwise they move to Part 2 step B1.
3. **`protocol/`.** Share the repeated parts of `src/aux_link/session.cpp`,
   `src/aux_link/cyclic.cpp` and `src/aux_link/transfer.cpp` and of the
   `aux_link/session.hpp`, `aux_link/cyclic.hpp`, `framing.hpp`,
   `core_codec.hpp`, `time_codec.hpp`, `system_diagnostics.hpp` and
   `defs.hpp` headers. Make the CRC-16 and CRC-32 loops in `src/crc.cpp`
   one implementation where that keeps their tables and speed. Then the
   cross-area groups X2 owns with `hwcaps/` and `fixture/`, where the
   shared code belongs in `protocol/`. The rules: pure C++20, no
   allocation after construction, bounds checks before access.
   - Tests: `protocol/test/` round-trip, exact-length and malformed-input
     cases for any codec whose code moved, registered in the firmware
     native build; the `native` and `aux-native` checks.
   - After: the same sizes as step 2. Any growth goes to the user before
     the step is ticked (D-35).
4. **`host/libdrivelink/`.**
   - `agent_wire.cpp`: the encode and decode families of Command,
     Response and Event and the repeated body codecs. One header writer
     and reader per family keeps each message's checks and error text.
   - `allocation_solver.cpp`, `allocation.cpp`, `client.cpp`,
     `session.cpp`, `model.cpp`, `config.cpp`, `discovery.cpp`,
     `tuning.cpp`, `values.cpp`: their in-file repeats.
   - `capture.cpp` and `testgen.cpp`: the shared preamble.
   - The OTA image writer against `tools/h723_ota.py`: they stay separate
     (C++ and Python); the step names the category.
   - Tests: the host unit tests (`host-linux`), with new cases where a
     helper takes over error paths the old copies had.
5. **`host/agent/` and the groups shared with the host tools.**
   - `agent.cpp`: its in-file repeats.
   - `groups.cpp`; `mdns.cpp` against `libdrivelink`'s `discovery_net.cpp`.
   - The connection setup repeated by `agent.cpp`, `libdrivelink`'s
     `session.cpp` and `host/vdev/src/main.cpp`.
   - Copies against `host/gui/backend/`, `host/ros/` and
     `host/config_yaml/` move to shared code where the copy is the same
     behaviour. Where it is not, they get a category.
   - Tests: the `agent` check (unit and integration), `host-linux` and
     `ros` where `host/ros` moved.
6. **In-component tests.** Shared helpers in `protocol/test/` and
   `host/agent/test/` for the groups of test copies only that X2 owns;
   the rest gets `test-arrange`.
7. **No `existing` left.** Every group X2 owns that is still in the
   baseline gets a real category (design §6) and its reason in
   `tools/dup/baseline.yaml`, with the fields its category needs. Then run
   `python tools/dup.py update`. Every reported group scoring 5 or more
   that X2 owns is reduced, or the PR says why not (D-34).
8. **Docs and checks.** Update the READMEs whose API or files changed
   (`protocol/README.md`, `host/README.md`, `tools/dup/README.md`).
   Run `python tools/validate.py affected` on Linux. CI runs the rest:
   `host-win` and the `installer` on Windows runners, the firmware builds.
   Name both in the PR.

## Part 2 (the user's PC, `/bench-run`)

- **B1** The ESP32-S3 and S3 aux sizes before and after, if step 2
  couldn't take them (`python tools/dev.py size`, `origin/main` against
  the branch). Growth goes to the user.
- **B2** Bench smoke of the link on the ESP32-S3 (D-35): HIL-PROTOCOL and
  HIL-CORE-SMOKE (`test_core.py::test_smoke_protocol_firmware` and
  `test_core.py::test_hardware_smoke`, docs/bench.md), with the branch's
  firmware.
- **B3** Only if step 3 changed `protocol/src/aux_link/`: the H723 main
  with the S3 aux (docs/bench.md, M11 H723 main with the S3 aux), if the
  aux is wired. Otherwise it is deferred to the hardware checklist for X4.
- **B4** `python tools/dup.py deep` once on Windows: the summary says why
  the trend is missing.

## Gate

The affected checks cover the code (`dup`, `native`, `aux-native`,
`host-linux`, `host-win`, `agent`, `ros`, the firmware builds). By hand:
the size table in the PR (step 3, B1) and B2 to B4.

## Exit criteria

- No `existing` entry left among the groups X2 owns, and the baseline is
  smaller.
- Every reported group scoring 5 or more that X2 owns is reduced or
  explained in the PR.
- No change to the wire, a safety rule or hot-path timing. The firmware
  doesn't grow, or the user approved the growth.
- The affected checks pass, and B2 to B4 pass or are deferred with a named
  phase.

**Size:** about 1,500 to 2,500 changed lines. D 5, I 6.
