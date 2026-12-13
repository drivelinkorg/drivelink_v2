#pragma once

#include "drivelink/planning.hpp"
#include <filesystem>

namespace drivelink
{
std::expected<PlanningCatalogue, ConfigValidationIssue> parsePlanningCatalogue(std::string_view text);

// executable is the application's absolute path. Explicit overrides are
// interpreted relative to the calling process and never fall back to defaults.
std::expected<PlanningCatalogue, ConfigValidationIssue> loadPlanningCatalogue(
    const std::filesystem::path &executable, const std::filesystem::path &override_path = {});
} // namespace drivelink
