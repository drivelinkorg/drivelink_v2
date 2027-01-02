# Shared protocol rules

These add to the root rules. Definitions/schema details are in
[definitions.md](../docs/protocol/definitions.md); wire contracts live in
`docs/protocol/`.

- Pure C++20: no IDF/RTOS/OS headers, `CONFIG_*`, logging or clocks. No blocking,
  exceptions, RTTI or allocation after construction (Scanner may allocate once).
- Bounds-check bytes before access. Scanner payloads are views valid only until
  its next call.
- Descriptor enums in `defs.hpp` are wire values; changing this hand-written
  format also changes the generator. Firmware payload capacity must meet
  `kDescriptorMinPayload`.
- Namespace is `drivelink::protocol`; follow existing naming conventions.
  Generated headers stay pure/constexpr/allocation-free.
- When a wire change affects behavior or a version constant implemented by the
  [Python HIL reference](../firmware/test/uart_comm/protocol.py), update the
  reference in the same PR.
- **A raised core version keeps the old one updatable** (distribution/D-1). The PR that raises `core_wire::kVersion` adds
  the version before it to the table in `host/libdrivelink/src/core_version.cpp`, records frames of its firmware in
  `host/test/older_core_frames.hpp`, and describes the differences in
  [ota.md](../docs/protocol/ota.md#devices-of-older-core-versions). A test in `test_older_core.cpp` fails until the table has it.
  The table finds the diag version by the core version, so a raised diag version raises the core version too.
- Time pings explicitly drop/count malformed input instead of ordinary error
  replies; see [time.md](../docs/protocol/time.md).
- Keep full-file SHA, appended ESP image digest and ELF identity distinct.
- OTA's `OtaOffset` WRITE rejection carries the expected offset. `OtaBackend`
  carries the portable category, backend error and stage. See [ota.md](../docs/protocol/ota.md).
- Cover changed codecs with round-trip, exact-length and malformed-input cases
  as applicable, and changes to scanner recovery with resynchronization cases.
  Keep these tests in `protocol/test/` and register new test sources in the
  firmware native build.
- Generator changes need tests in `tools/gen/tests/`.
