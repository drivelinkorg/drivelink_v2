# Fixture Rules (`fixture/`)

Read the root [CLAUDE.md](../CLAUDE.md) before editing files here.

## Architecture & Purity

- **Pure logic lives in `fixture/common/`** (C++20, zero Pico SDK or TinyUSB
  dependencies, zero heap allocation). Every new codec, framing, or mathematical
  evaluator gets native unit tests in `fixture/test/native/`, built with
  the [shared warnings](../docs/development.md#compiler-warnings-cmakedrivelinkwarningscmake) under
  `python tools/validate.py --only native`.
- **Hardware glue lives in `fixture/src/` and `fixture/pio/`** and compiles warning-free
  (the same warnings) against the pinned Raspberry Pi Pico SDK (`2.2.0`) and Arm
  GNU Toolchain (`14.3.rel1`).
- **Never hand-edit vendored TinyUSB files** in `vendor/tinyusb/`; update
  `vendor/MANIFEST` and run `tools/vendor.py` if an untouched upstream file is needed.
- **Version:** `fixture/CMakeLists.txt` takes its version from the root `VERSION` via
  `cmake/DriveLinkVersion.cmake` and `tools/version.py --check`.

## Safety & Protocol Invariants

- **Open-drain reset and boot lines only.** `GP18–22` (main/aux `EN` and `GPIO0`, and the
  WeAct H723 `NRST` on `GP22`) must initialize Hi-Z (`GPIO_IN`, pulls disabled, output
  level preloaded to `0`) and may only toggle between `GPIO_OUT` (pull low) and `GPIO_IN`
  (release). Never drive 3.3 V onto any target reset or boot pin. Release all reset/boot
  lines on USB disconnect, suspend, reset, and before entering BOOTSEL.
- **Protocol freeze:** [`docs/protocol.md`](docs/protocol.md) is versioned independently
  of the DriveLink wire protocol with **no backward compatibility**. Ask before making any
  wire change to the fixture protocol, and update `fixture/docs/protocol.md`,
  `fixture/common/`, `host/test/bench/fixture.py`, and their golden tests in the same
  change.
- **Payload structs are the wire order.** The codec sends the members of a struct in
  `protocol.hpp` as they are declared. Moving, adding or retyping one is a wire change;
  `test_codec.cpp` pins every payload's bytes, with every member named. See
  [Adding a message](README.md#adding-a-message).
- **Windows naming rule:** Nothing in `fixture/` (file, folder, or artifact) may be named
  `aux`, with or without an extension.
- **Debug probe rule (multi_controller/D-39):** The RP2350 fixture is dedicated to HIL
  automation and is never repurposed as an SWD `debugprobe`.
