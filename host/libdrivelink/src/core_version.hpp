#pragma once
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <string>

namespace drivelink::detail
{
// Whether a core_response payload refuses a request because the device has
// another core version. Such a device reads nothing after the version, so it
// can't echo the sequence ID, family or op (docs/protocol/core.md, Messages).
// The version byte is always the device's own, so a late refusal is still true.
inline bool refusesCoreVersion(const uint8_t *payload, size_t len)
{
    return len >= protocol::core_wire::kResponseHeader && payload[0] != protocol::core_wire::kVersion &&
           payload[2] == 0xFF && payload[3] == 0xFF;
}
inline std::string incompatibleCore(uint8_t peer)
{
    return "incompatible core protocol v" + std::to_string(peer) + "; expected v" +
           std::to_string(protocol::core_wire::kVersion);
}
} // namespace drivelink::detail
