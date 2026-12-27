#pragma once

#include "drivelink/allocation.hpp"

namespace drivelink::detail
{
inline constexpr size_t kDefaultAllocationWorkLimit = 2'000'000;

struct AllocationField
{
    uint8_t value = hwcaps::kNoPin;
    bool automatic = false;
    std::optional<uint8_t> preferred;
    uint8_t min = 0;
    uint8_t max = hwcaps::kNoPin;
    std::string path;
};

struct AllocationInstance
{
    std::string label;
    std::vector<PlanningPinNeed> pins;
    std::map<uint16_t, AllocationField> fields;
    uint16_t frequency_param = hwcaps::kNoParamId;
    uint32_t frequency_hz = 0;
};

struct AllocationDomain
{
    const hwcaps::Board &board;
    std::string node;
    hwcaps::PinSet reserved;
    std::vector<AllocationInstance> instances;
    /// The board's pin groups closed on the device (GET_INFO); all of them
    /// offline and on auxiliary boards.
    uint8_t closed_groups = hwcaps::pin_group::kAll;
};

// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): without a default the compiler refuses one that leaves the budget out
struct AllocationBudget
{
    size_t remaining;
    bool exhausted = false;

    bool spend(size_t work = 1)
    {
        if (work > remaining)
        {
            remaining = 0;
            exhausted = true;
            return false;
        }
        remaining -= work;
        return true;
    }
};

struct DomainResult
{
    AllocationStatus status = AllocationStatus::Exhausted;
    std::optional<AllocationDiagnostic> diagnostic;
};

size_t countAutomaticFields(const AllocationDomain &domain);

// Commits the best validated assignments to domain only when one was found.
DomainResult solveAllocationDomain(AllocationDomain &domain, AllocationBudget &budget);
} // namespace drivelink::detail
