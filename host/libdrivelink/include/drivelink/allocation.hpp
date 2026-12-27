#pragma once

#include "drivelink/error.hpp"
#include "drivelink/planning.hpp"

#include <set>

namespace drivelink
{
enum class AllocationStatus { Optimal, Feasible, Infeasible, Exhausted };
enum class AllocationDiagnosticSeverity { Warning, Error };

struct AllocationDiagnostic
{
    std::string domain; // Empty for the main board, otherwise the aux node label.
    std::string path;
    std::string message;
    std::string competing_path;
    hwcaps::CheckResult resource{};
    AllocationDiagnosticSeverity severity = AllocationDiagnosticSeverity::Error;
};

struct AllocationLayouts
{
    DeviceConfig resolved;  // Input shape with only eligible auto values replaced.
    DeviceConfig effective; // Full layout, including inherited patch entries.
};

struct [[nodiscard]] AllocationResult
{
    AllocationStatus status = AllocationStatus::Exhausted;
    std::optional<AllocationLayouts> layouts;
    std::vector<AllocationDiagnostic> diagnostics;
    size_t work_used = 0;
};

// The most entries the device accepts in one SET.
inline constexpr size_t kMaxAllocationBatch = 64;

// One SET. The device checks the layout as it is after the whole batch.
struct AllocationBatch
{
    std::vector<Ref> refs;
    std::vector<uint32_t> values;
};

struct UartLinkPins
{
    uint8_t tx = hwcaps::kNoPin;
    uint8_t rx = hwcaps::kNoPin;
};

struct AllocationOptions
{
    const hwcaps::Board *board = nullptr; // Required offline, optional declaration online.
    std::map<std::string, PlanningAuxBoard> aux_boards{}; // Already checked with resolvePlanningAuxBoard.
    const DeviceSnapshot *snapshot = nullptr; // Online baseline is the complete pending snapshot.
    const DeviceConfig *baseline = nullptr;   // Optional full resolved config, offline only.
    bool patch = false;
    bool reset_defaults = false;
    std::optional<UartLinkPins> offline_link_pins{};
    // The caller may lower the deterministic work limit, including to zero.
    std::optional<size_t> work_limit{};
    // With a patch to exactly these existing instances, validate their resource
    // domains and bus dependencies. Fixed claims on peers in those domains
    // still count.
    std::set<std::string> target_instances{};
    // Place `auto` fields without preferring their assignments in the baseline.
    bool reassign = false;
};

// Read-only planning. Input errors carry config paths. Layouts accompany
// Optimal and Feasible results.
std::expected<AllocationResult, ConfigIssues> allocateConfig(
    const PlanningCatalogue &catalogue, const DeviceConfig &desired, const AllocationOptions &options);

struct AllocationStaging
{
    size_t batches = 0; // staged, in order
    // Why a later batch stopped the staging. The ones before it stay staged.
    std::optional<Error> error;
};

// Stage reviewed pending batches in order. Re-read the layout and fresh disarm
// state first. Each batch must leave a valid layout by itself. Throws when
// nothing was staged, or when the first write is uncertain. The caller holds the
// configuration lease and reads the layout back, with no automatic retry.
[[nodiscard]] AllocationStaging stageAllocation(Client &client, const DeviceSnapshot &reviewed, std::span<const AllocationBatch> batches,
                     std::span<const std::string> aux_nodes = {}, const std::function<bool()> &still_allowed = {});
} // namespace drivelink
