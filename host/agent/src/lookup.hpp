#pragma once
// Which configured device a Hello names (docs/protocol/agent.md, "Hello"): pure.
#include "drivelink/protocol/identity_codec.hpp"
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace drivelink::agent
{
struct DeviceEntry
{
    std::string_view alias;
    protocol::DeviceId id; // the last one read; empty when never read
    bool online = false;
};
struct DeviceLookup
{
    enum class Result : uint8_t { Found, Unknown, Ambiguous };
    Result result = Result::Unknown;
    size_t index = 0;             // Found: the entry
    std::vector<size_t> matches;  // Ambiguous: the online entries with the ID
};
// An alias names its entry. A device ID names the one online entry that has
// it: a device moved to another port leaves its ID on the old, offline entry.
// Two online entries with it are Ambiguous; an offline one is Found only when
// none is online.
DeviceLookup lookupDevice(std::span<const DeviceEntry> devices, std::string_view name);
} // namespace drivelink::agent
