#pragma once

// Whether a latched module diagnostic is active, for the native tests. Sparse
// slots can run out across the test binary, so a code without a slot falls
// back to the safety overflow query (firmware/test/CLAUDE.md).
#include "core_os/native_diag.hpp"
#include "diag_table.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"

namespace diag_active {

inline bool active(const drivelink::protocol::defs::diag::Code &code, uint8_t instance = 0)
{
    auto &table = core_os::native::diagTable();
    const auto slot = table.resolve(code.slot, instance);
    if (slot >= diag::detail::kRuntimeSlots) { return core_os::diagDisarmsActive(); }
    return (table.read(slot).state & diag::protocol::kStateActive) != 0;
}

} // namespace diag_active
