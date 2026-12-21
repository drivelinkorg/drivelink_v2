#pragma once

#include <cstdint>

namespace core {

/// The link connection a command arrived on (multi_controller/D-114). ARM checks it after its
/// ticket and every other check, right before the commit: a link loss closes
/// the connection first and then disarms, so a loss at any point fails safe —
/// either this check sees the closed connection, or the disarm that follows it
/// invalidates the ticket or the commit. A default guard is always open
/// (permanent links, native tests). SET and group CLEAR carry a copy to the
/// task that accepts the mutation. The Link must outlive those calls and their
/// bounded handoffs. The callback must be real-time safe.
struct ConnectionGuard {
    bool (*open)(const void *ctx, uint32_t connection) = nullptr;
    const void *ctx = nullptr;
    uint32_t connection = 0;

    bool isOpen() const { return open == nullptr || open(ctx, connection); }
};

} // namespace core
