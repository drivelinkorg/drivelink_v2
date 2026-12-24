#pragma once

// The row filling of core_os::fixedTaskStats(), shared by the device
// backends (core_os/detail/fixed_tasks.hpp) and tested natively. Pure.

#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/protocol/system_diagnostics.hpp"

namespace core_os::detail {

/// Fill `rows` with one row per fixed task that exists, in table order, until
/// `rows` is full. `handle_of(i)` is task i's handle, null when it doesn't
/// exist; `free_bytes(handle)` its least free stack in bytes and
/// `pinned_core(handle)` the core it is pinned to, -1 for none. Each row is
/// reset first, so only its kind, free stack and effective placement are set.
/// Returns the rows filled. Always inlined: each device calls it once, from a
/// stack read.
template <class HandleOf, class FreeBytes, class PinnedCore>
[[gnu::always_inline]] inline size_t fillFixedTaskRows(std::span<const drivelink::protocol::FixedTaskName> names,
                         std::span<drivelink::protocol::TaskStats> rows, HandleOf handle_of, FreeBytes free_bytes,
                         PinnedCore pinned_core)
{
    size_t count = 0;
    for (size_t i = 0; i < names.size() && count < rows.size(); ++i) {
        const auto handle = handle_of(i);
        if (handle) {
            auto &row = rows[count++];
            row = {};
            row.kind = names[i].kind;
            row.free_stack = free_bytes(handle);
            row.placement.effective = pinned_core(handle);
        }
    }
    return count;
}

} // namespace core_os::detail
