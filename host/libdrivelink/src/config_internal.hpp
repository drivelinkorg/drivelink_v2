#pragma once

#include "drivelink/config.hpp"

namespace drivelink::detail
{
// Checks independent of the current layout and its inherited values.
ConfigIssues validateConfigInput(const DeviceSnapshot &snapshot, const DeviceConfig &config,
                                 const ConfigOptions &options);
std::expected<uint32_t, std::string> encodeConfigScalar(const ModelItem &item, const ConfigScalar &value);
void requireConfigGeneration(Client &client, uint64_t generation);
DeviceInfo currentConfigInfo(Client &client, const DeviceSnapshot &snapshot);
DeviceSnapshot refreshConfigSnapshot(Client &client, const DeviceSnapshot &snapshot);
}
