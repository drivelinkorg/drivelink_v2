#pragma once

// Whether a latched module diagnostic is active, for the native tests. Sparse
// slots can run out across the test binary (firmware/test/CLAUDE.md).
#include <optional>

#include "core_os/native_diag.hpp"
#include "diag_table.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"

namespace diag_active {

/// Whether `code` of `instance` is active, or nothing when the binary's
/// slots ran out before it got one: a non-disarming code then leaves no
/// trace to check, so the caller skips the check.
inline std::optional<bool> active(const drivelink::protocol::defs::diag::Code &code, uint8_t instance = 0)
{
    auto &table = core_os::native::diagTable();
    const auto slot = table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) { return std::nullopt; }
    return (table.read(slot).state & diag::protocol::kStateActive) != 0;
}

/// Whether `code` is active or not, as `expected`; true when it got no slot.
/// For codes that neither block ARM nor disarm, such as warnings.
inline bool activeIs(const drivelink::protocol::defs::diag::Code &code, bool expected, uint8_t instance = 0)
{
    return active(code, instance).value_or(expected) == expected;
}

/// Whether `code`, which blocks ARM or disarms, is active. Without a slot it
/// reads the overflow that keeps such codes.
inline bool safetyActive(const drivelink::protocol::defs::diag::Code &code, uint8_t instance = 0)
{
    return active(code, instance).value_or(core_os::native::diagTable().safetyOverflowActive(code, instance));
}

} // namespace diag_active
