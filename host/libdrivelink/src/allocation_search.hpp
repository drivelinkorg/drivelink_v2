#pragma once

// The search of allocation_solver.cpp, whose steps are in the allocation_*.cpp files.

#include "allocation_solver.hpp"

#include <array>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace drivelink::detail::allocation
{
namespace hw = hwcaps;
using Fn = hw::PinFunction;
using Peripheral = hw::PeripheralKind;
enum class Role { Pin, Unit, FrequencyUnit };

struct Variable
{
    size_t instance;
    AllocationField &field;
    Role role;
    Peripheral peripheral;
    std::vector<uint8_t> domain;
    size_t minimum_penalty = 0;
};

struct Demand
{
    size_t instance = 0;
    uint8_t group = hw::kNoGroup;
    Peripheral peripheral = Peripheral::None;
    bool exclusive = false;
    uint16_t unit_param_id = hw::kNoParamId;
    uint16_t sub_unit_param_id = hw::kNoParamId;
    uint32_t frequency_hz = 0;
    size_t cs_count = 0;
    std::string unit_path;
    std::string sub_unit_path;
    std::vector<size_t> pin_indices;
};

// The first two components keep wiring and unit changes lexicographically
// ahead of the secondary goals. The first minimum visited breaks ties.
using Cost = std::array<size_t, 4>;

inline bool unassigned(const AllocationField &field)
{
    return field.automatic && field.value == hw::kNoPin;
}

inline bool activePin(const AllocationField &field)
{
    return field.automatic || field.value != hw::kNoPin;
}

bool isClaimExclusive(const hw::Mcu &mcu, Peripheral kind, Fn fn);
uint8_t spiCsLimit(const hw::Mcu &mcu, Peripheral kind, uint8_t unit);
bool isBoardReservedUnit(const hw::Board &board, Peripheral kind, uint8_t unit);
int pinPenalty(const hw::Board &board, uint8_t pin);
std::string_view conflictMessage(hw::ConflictKind kind);

class Search
{
public:
    Search(AllocationDomain &search_domain, AllocationBudget &search_budget)
        : domain(search_domain), budget(search_budget), mcu(*domain.board.mcu),
          options{.extra_reserved_pins = domain.reserved, .closed_groups = domain.closed_groups,
                  .require_explicit_units = true} {}

    DomainResult solve();

private:
    AllocationDomain &domain;
    AllocationBudget &budget;
    const hw::Mcu &mcu;
    hw::CheckOptions options;
    hw::LayoutChecker checker;
    std::vector<Variable> vars;
    std::vector<Variable *> coupled, matching;
    std::vector<Demand> demands;
    std::vector<uint8_t> best;
    std::optional<Cost> best_cost;
    std::optional<AllocationDiagnostic> root_conflict;
    std::optional<AllocationDiagnostic> single_var_conflict;
    std::set<std::pair<Peripheral, uint32_t>> required_clocks;

    bool prepare();

    // allocation_candidates.cpp
    struct FixedUnits;
    void buildDemands();
    bool validateFixedFields();
    bool validateFixedPins();
    bool validateFixedUnit(const Demand &d, FixedUnits &used);
    bool validateFixedFrequencyUnit(const Demand &d, FixedUnits &used);
    bool claimFrequency(const std::string &path, Peripheral peripheral, uint8_t unit, uint32_t frequency_hz,
                        FixedUnits &used);
    bool failUnit(const std::string &path, hw::ConflictKind kind, Peripheral peripheral, uint8_t unit,
                  std::string competing = {}, uint8_t other_inst = hw::kNoInstance);
    std::vector<uint8_t> candidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out);
    std::vector<uint8_t> pinCandidates(const AllocationInstance &instance, uint16_t id, Peripheral &kind_out);
    std::vector<uint8_t> unitCandidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out);
    std::vector<uint8_t> alternateFunctionUnits(const AllocationInstance &instance, uint16_t id, Peripheral kind);
    bool unitServesPins(const AllocationInstance &instance, uint16_t id, uint8_t unit, Peripheral kind) const;

    // allocation_bounds.cpp
    struct ExclusiveUse;
    struct ClockUse;
    struct OpenChoices;
    bool checkRootBounds();
    bool checkPeripheralBounds(Peripheral kind);
    bool chipSelectsFit(Peripheral kind, const hw::PeripheralPool &pool, const ExclusiveUse &exclusive);
    bool frequencyUnitsFit(Peripheral kind);
    bool failClocks(const ClockUse &clocks, Peripheral kind);
    bool sharedTimersFit(const ExclusiveUse &exclusive);
    bool pinsFit();
    std::vector<uint8_t> fieldOptions(const AllocationField &field) const;
    bool dynamicBoundsOk(const std::vector<std::vector<uint8_t>> &valid_choices) const;
    void addAssigned(const Demand &d, OpenChoices &open) const;
    void addChoices(const Variable &var, const std::vector<uint8_t> &choices, OpenChoices &open) const;
    bool claimsExclusively(const Variable &var) const;

    // allocation_compatible.cpp
    struct UnitClaims;
    bool compatible(const Variable &var, uint8_t value) const;
    bool pinCompatible(const Variable &var, uint8_t pin) const;
    bool pinServesUnit(const AllocationField &field, uint8_t pin, const AllocationInstance &instance,
                       const PlanningPinNeed &need) const;
    bool channelTaken(const AllocationField &field, uint8_t unit, uint8_t channel) const;
    bool unitCompatible(const Variable &var, uint8_t unit) const;
    bool addUnitClaim(const AllocationInstance &instance, const PlanningPinNeed &need, Peripheral kind, uint8_t unit,
                      UnitClaims &claims) const;
    bool sharesTimer(const Demand &d, uint8_t unit, uint32_t frequency_hz, uint16_t channels) const;
    bool frequencyUnitCompatible(const Variable &var, uint8_t unit) const;
    bool completesClaim(const Variable &var) const;
    std::vector<uint8_t> filterSymmetricChoices(const Variable &next, const std::vector<uint8_t> &possible,
                                                const std::vector<std::vector<uint8_t>> &valid_choices) const;

    void search(size_t depth = 0);
    bool check(bool partial, bool charge_budget, std::optional<AllocationDiagnostic> *out_error = nullptr);
    bool matchPins(bool at_root);
    void keepIfBetter();
    bool solveInOrder(std::span<const size_t> order, AllocationBudget &seed_budget);
    void seedFromOrders();
    Cost cost(bool lower_bound) const;
    AllocationDiagnostic explain(size_t instance, const hw::CheckResult &error) const;
    void setRootDiagnostic(std::string path, std::string message, std::string competing = {},
                           hw::CheckResult resource = {});
};
} // namespace drivelink::detail::allocation
