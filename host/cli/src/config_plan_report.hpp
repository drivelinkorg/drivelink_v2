#pragma once

#include "config_command.hpp"
#include "drivelink/allocation.hpp"

namespace cli
{
ConfigCommandResult configPlanReport(const DeviceConfig &input, const AllocationResult &allocation);
} // namespace cli
