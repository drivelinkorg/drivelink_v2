#include "lookup.hpp"
#include "drivelink/agent.hpp"
#include <optional>

namespace drivelink::agent
{
DeviceLookup lookupDevice(std::span<const DeviceEntry> devices, std::string_view name)
{
    using Result = DeviceLookup::Result;
    for (size_t i = 0; i < devices.size(); ++i)
    {
        if (devices[i].alias == name) { return {Result::Found, i, {}}; }
    }
    protocol::DeviceId id{};
    if (!parseDeviceId(name, id)) { return {}; }
    std::vector<size_t> online;
    std::optional<size_t> offline;
    for (size_t i = 0; i < devices.size(); ++i)
    {
        if (devices[i].id != id) { continue; }
        if (devices[i].online) { online.push_back(i); }
        else if (!offline) { offline = i; }
    }
    if (online.size() > 1) { return {Result::Ambiguous, 0, std::move(online)}; }
    if (online.size() == 1) { return {Result::Found, online.front(), {}}; }
    if (offline) { return {Result::Found, *offline, {}}; }
    return {};
}
} // namespace drivelink::agent
