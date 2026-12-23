#pragma once

#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/session.hpp"

namespace drivelink {

enum class SubscriptionParse : uint8_t {
    Ok,
    Other,     ///< another group's channel, or another epoch of this one
    Malformed, ///< this group's channel, but no valid frame of `width` values
};

/// A subscription frame's header, with `slots` at its raw 4-byte values.
struct SubscriptionFrame
{
    uint16_t counter = 0;
    uint64_t device_us = 0;
    protocol::wire::Reader slots{nullptr, 0};
};

/// The one parser of `version u8 | epoch u8 | counter u16 | device_us u64 |
/// width * u32`. Neither allocates nor throws: GroupBuffer runs it per sample.
inline SubscriptionParse parseSubscription(const Frame &frame, uint8_t channel, uint8_t epoch, size_t width,
                                           SubscriptionFrame &out) noexcept
{
    if (frame.type != channel) {
        return SubscriptionParse::Other;
    }
    protocol::wire::Reader reader(frame.payload.data(), frame.payload.size());
    const uint8_t version = reader.readU8();
    const uint8_t frame_epoch = reader.readU8();
    if (!reader.ok() || version != protocol::core_wire::kVersion) {
        return SubscriptionParse::Malformed;
    }
    if (frame_epoch != epoch) {
        return SubscriptionParse::Other;
    }
    if (frame.payload.size() != 12 + 4 * width) {
        return SubscriptionParse::Malformed;
    }
    out.counter = reader.readU16Le();
    out.device_us = reader.readU64Le();
    out.slots = reader;
    return SubscriptionParse::Ok;
}

} // namespace drivelink
