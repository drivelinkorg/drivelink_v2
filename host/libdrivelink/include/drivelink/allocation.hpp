#pragma once

#include "drivelink/planning.hpp"

namespace drivelink
{
enum class AllocationStatus { Optimal, Feasible, Infeasible, Exhausted };

struct AllocationDiagnostic
{
    std::string domain; // Empty for the main board, otherwise the aux node label.
    std::string path;
    std::string message;
    std::string competing_path;
    hwcaps::CheckResult resource{};
};

struct AllocationLayouts
{
    DeviceConfig resolved;  // Input shape with only eligible auto values replaced.
    DeviceConfig effective; // Full layout, including inherited patch entries.
};

struct AllocationResult
{
    AllocationStatus status;
    std::optional<AllocationLayouts> layouts;
    std::vector<AllocationDiagnostic> diagnostics;
    size_t work_used;
};

struct AllocationOptions
{
    const hwcaps::Board *board = nullptr; // Required offline, optional declaration online.
    std::map<std::string, PlanningAuxBoard> aux_boards; // Already checked with resolvePlanningAuxBoard.
    const DeviceSnapshot *snapshot = nullptr; // Online baseline is the complete pending snapshot.
    const DeviceConfig *baseline = nullptr;   // Optional full resolved config, offline only.
    bool patch = false;
    // The caller may lower the deterministic work limit, including to zero.
    std::optional<size_t> work_limit;
};

// Read-only planning. Input errors carry config paths. Layouts accompany
// Optimal and Feasible results.
std::expected<AllocationResult, ConfigIssues> allocateConfig(
    const PlanningCatalogue &catalogue, const DeviceConfig &desired, const AllocationOptions &options);
} // namespace drivelink
