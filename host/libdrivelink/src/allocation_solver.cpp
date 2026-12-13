#include "allocation_solver.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <tuple>

namespace drivelink::detail
{
namespace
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
    std::vector<uint8_t> domain;
    size_t minimum_scarcity = 0;
};

// The first two components keep wiring and unit changes lexicographically
// ahead of the secondary goals. The first minimum visited breaks ties.
using Cost = std::array<size_t, 4>;
using Claims = std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance>;

bool unassigned(const AllocationField &field)
{
    return field.automatic && field.value == hw::kNoPin;
}

// Matrix pins and software chip selects carry no alternate-function choice.
bool independentPin(const hw::Mcu &mcu, Fn fn)
{
    return mcu.gpio_matrix || fn == Fn::SpiCs || !hw::isPeripheralFunction(fn);
}

int scarcity(const hw::Board &board, uint8_t pin)
{
    const auto *desc = hw::findPin(*board.mcu, pin);
    return desc ? static_cast<int>(desc->alt_funcs.size()) +
        ((hw::pinFlags(board, pin) & (hw::pin_flag::kUnsafeAtReset | hw::pin_flag::kInputOnly)) == 0) : 0;
}

std::string_view conflictMessage(hw::ConflictKind kind)
{
    using enum hw::ConflictKind;
    switch (kind)
    {
        case NoSuchPin: return "pin is unavailable on this board";
        case PinReserved: return "pin is reserved";
        case UnsafeAtReset: return "pin is unsafe for output at reset";
        case InputOnly: return "pin only supports input";
        case PinConflict: return "pin is already claimed";
        case PinFunction: return "pin cannot serve this function";
        case InvalidUnit: return "peripheral unit is invalid or reserved";
        case UnitPinMismatch: return "pin cannot serve the selected peripheral unit";
        case GroupMismatch: return "pins in this group cannot share the same peripheral unit";
        case ChannelConflict: return "timer channel is already claimed";
        case UnitBusy: return "peripheral unit is already claimed";
        case PoolExhausted: return "no peripheral units remain";
        case FrequencyConflict: return "timer is already used at a different frequency";
        case TooManyClaims: return "layout exceeds the resource checker's capacity";
        case UnitRequired: return "a peripheral unit or frequency unit is required";
        case CsLimit: return "SPI unit has too few chip selects";
        case None: return "no compatible assignment";
    }
    return "no compatible assignment";
}

// Rectangular minimum-cost assignment by successive shortest augmenting paths.
// Absent edges stay absent during augmentation. Potentials keep reduced costs
// nonnegative, including those on reassignments to previously matched pins.
bool match(const hw::Board &board, std::span<Variable *const> rows, const hw::PinSet &occupied,
           AllocationBudget &budget, size_t &failed_row)
{
    if (rows.empty()) { return true; }
    std::vector<hw::PinSet> allowed(rows.size());
    hw::PinSet available;
    int64_t largest_penalty = 0;
    for (size_t row = 0; row < rows.size(); ++row)
    {
        for (const auto pin : rows[row]->domain)
        {
            if (!budget.spend()) { return false; }
            if (occupied.contains(pin)) { continue; }
            allowed[row].insert(pin);
            available.insert(pin);
            largest_penalty = std::max(largest_penalty, int64_t{scarcity(board, pin)});
        }
    }
    std::vector<uint8_t> pins;
    for (const auto &pin : board.mcu->pins)
    {
        if (available.contains(pin.code)) { pins.push_back(pin.code); }
    }
    std::vector<int64_t> penalties;
    for (const auto pin : pins) { penalties.push_back(scarcity(board, pin)); }
    const auto weight = largest_penalty * static_cast<int64_t>(rows.size()) + 1;
    const size_t columns = pins.size() + 1;
    const auto infinity = std::numeric_limits<int64_t>::max() / 4;
    std::vector<int64_t> row_potential(rows.size() + 1), column_potential(columns);
    std::vector<size_t> assigned(columns), parent(columns);
    for (size_t row = 1; row <= rows.size(); ++row)
    {
        failed_row = row - 1;
        assigned[0] = row;
        std::vector<int64_t> distance(columns, infinity);
        std::vector<bool> visited(columns);
        size_t current = 0;
        do
        {
            if (!budget.spend(pins.size() + 1)) { return false; }
            visited[current] = true;
            const size_t active_row = assigned[current];
            size_t next = 0;
            int64_t delta = infinity;
            const auto preferred = rows[active_row - 1]->field.preferred;
            for (size_t col = 1; col < columns; ++col)
            {
                if (visited[col]) { continue; }
                if (allowed[active_row - 1].contains(pins[col - 1]))
                {
                    const auto cost = penalties[col - 1] + (preferred && *preferred != pins[col - 1] ? weight : 0);
                    const auto reduced = cost - row_potential[active_row] - column_potential[col];
                    if (reduced < distance[col])
                    {
                        distance[col] = reduced;
                        parent[col] = current;
                    }
                }
                if (distance[col] < delta)
                {
                    delta = distance[col];
                    next = col;
                }
            }
            if (!next) { return false; }
            for (size_t col = 0; col < columns; ++col)
            {
                if (visited[col])
                {
                    row_potential[assigned[col]] += delta;
                    column_potential[col] -= delta;
                }
                else if (distance[col] != infinity) { distance[col] -= delta; }
            }
            current = next;
        } while (assigned[current] != 0);

        do
        {
            const size_t previous = parent[current];
            assigned[current] = assigned[previous];
            current = previous;
        } while (current != 0);
    }
    for (size_t col = 1; col < columns; ++col)
    {
        if (assigned[col]) { rows[assigned[col] - 1]->field.value = pins[col - 1]; }
    }
    return true;
}

class Search
{
public:
    Search(AllocationDomain &domain, AllocationBudget &budget)
        : domain(domain), budget(budget), mcu(*domain.board.mcu),
          options{.extra_reserved_pins = domain.reserved, .require_explicit_units = true} {}

    DomainResult solve();

private:
    AllocationDomain &domain;
    AllocationBudget &budget;
    const hw::Mcu &mcu;
    hw::CheckOptions options;
    hw::LayoutChecker checker;
    std::vector<Variable> vars;
    std::vector<Variable *> coupled, matching;
    std::vector<uint8_t> best;
    std::optional<Cost> best_cost;
    std::optional<AllocationDiagnostic> conflict;
    size_t minimum_clocks = 0;

    bool prepare();
    void search();
    bool check(bool partial);
    bool matchPins();
    Cost cost(bool lower_bound) const;
    std::vector<uint8_t> candidates(const AllocationInstance &instance, uint16_t id, Role role);
    bool compatible(const Variable &var, uint8_t value) const;
    bool completesClaim(const Variable &var) const;
    void explain(size_t instance, const hw::CheckResult &error);
    void noCandidate(const Variable &var, std::string message);
};

std::vector<uint8_t> Search::candidates(const AllocationInstance &instance, uint16_t id, Role role)
{
    const auto &field = instance.fields.at(id);
    std::vector<uint8_t> out;
    if (role == Role::Pin)
    {
        const auto need = std::ranges::find(instance.pins, id, &PlanningPinNeed::param_id);
        for (const auto &pin : mcu.pins)
        {
            if (!budget.spend()) { break; }
            const auto flags = hw::pinFlags(domain.board, pin.code);
            if (pin.code >= field.min && pin.code <= field.max && !domain.reserved.contains(pin.code) &&
                hw::isModulePinAllowed(domain.board, pin.code) &&
                (!hw::isOutputFunction(need->function) ||
                 !(flags & (hw::pin_flag::kUnsafeAtReset | hw::pin_flag::kInputOnly))) &&
                hw::pinSupportsFunction(mcu, pin, need->function))
            {
                out.push_back(pin.code);
            }
        }
    }
    else
    {
        const auto need = std::ranges::find_if(instance.pins, [id, role](const auto &p) {
            return id == (role == Role::Unit ? p.unit_param_id : p.sub_unit_param_id);
        });
        const auto kind = hw::defaultPeripheralFor(mcu, need->function);
        if (const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, kind) : nullptr)
        {
            const unsigned first = role == Role::Unit ? pool->first_unit : pool->freq_first_unit;
            const unsigned count = role == Role::Unit ? pool->unit_count : pool->freq_unit_count;
            for (unsigned n = first; n < first + count && n < hw::kNoUnit; ++n)
            {
                out.push_back(static_cast<uint8_t>(n));
            }
        }
        else if (role == Role::Unit && !mcu.gpio_matrix)
        {
            hw::PinSet units;
            for (const auto &pin : mcu.pins)
            {
                if (!budget.spend(pin.alt_funcs.size() + 1)) { break; }
                for (const auto &af : pin.alt_funcs)
                {
                    if (af.peripheral == kind) { units.insert(af.unit); }
                }
            }
            for (unsigned unit = 0; unit < hw::kNoUnit; ++unit)
            {
                if (units.contains(static_cast<uint8_t>(unit))) { out.push_back(static_cast<uint8_t>(unit)); }
            }
        }
        std::erase_if(out, [&](uint8_t value) {
            return value < field.min || value > field.max || (role == Role::Unit &&
                std::ranges::any_of(domain.board.reserved_units, [kind, value](const auto &reserved) {
                    return reserved.peripheral == kind && reserved.unit == value;
                }));
        });
    }
    std::ranges::sort(out, [&](uint8_t lhs, uint8_t rhs) {
        const auto order = [&](uint8_t value) {
            return std::tuple{field.preferred != value, role == Role::Pin ? scarcity(domain.board, value) : 0, value};
        };
        return order(lhs) < order(rhs);
    });
    return out;
}

bool Search::prepare()
{
    std::set<std::pair<Peripheral, uint32_t>> frequencies;
    for (size_t index = 0; index < domain.instances.size(); ++index)
    {
        auto &instance = domain.instances[index];
        for (auto &[id, field] : instance.fields)
        {
            if (!field.automatic) { continue; }
            const auto pin = std::ranges::find(instance.pins, id, &PlanningPinNeed::param_id);
            const Role role = pin != instance.pins.end() ? Role::Pin :
                std::ranges::any_of(instance.pins, [id](const auto &p) { return p.unit_param_id == id; })
                    ? Role::Unit : Role::FrequencyUnit;
            vars.push_back({index, field, role, candidates(instance, id, role)});
            if (budget.exhausted) { return false; }
            if (vars.back().domain.empty())
            {
                noCandidate(vars.back(), role == Role::Pin ? "no eligible pins on this board" : "no eligible peripheral units");
                return false;
            }
            if (role == Role::Pin)
            {
                const auto value = std::ranges::min(vars.back().domain, {}, [&](uint8_t pin) {
                    return scarcity(domain.board, pin);
                });
                vars.back().minimum_scarcity = scarcity(domain.board, value);
            }
        }
        for (const auto &need : instance.pins)
        {
            const auto &pin = instance.fields.at(need.param_id);
            const auto kind = hw::defaultPeripheralFor(mcu, need.function);
            if ((pin.value != hw::kNoPin || pin.automatic) && instance.frequency_hz &&
                hw::usesFrequency(need.function) && (kind == Peripheral::Ledc || kind == Peripheral::Timer))
            {
                frequencies.emplace(kind, instance.frequency_hz);
            }
        }
    }
    minimum_clocks = frequencies.size();
    for (auto &var : vars)
    {
        const auto &instance = domain.instances[var.instance];
        const auto pin = std::ranges::find_if(instance.pins, [&](const auto &need) {
            return &instance.fields.at(need.param_id) == &var.field;
        });
        if (var.role == Role::Pin && independentPin(mcu, pin->function)) { matching.push_back(&var); }
        else { coupled.push_back(&var); }
    }
    return true;
}

bool Search::compatible(const Variable &var, uint8_t value) const
{
    if (mcu.gpio_matrix || var.role == Role::FrequencyUnit) { return true; }
    const auto &instance = domain.instances[var.instance];
    for (const auto &need : instance.pins)
    {
        if (need.unit_param_id == hw::kNoParamId || need.function == Fn::SpiCs) { continue; }
        const auto &pin = instance.fields.at(need.param_id);
        const auto &unit = instance.fields.at(need.unit_param_id);
        if (&pin != &var.field && &unit != &var.field) { continue; }
        const auto p = &pin == &var.field ? value : pin.value;
        const auto u = &unit == &var.field ? value : unit.value;
        const auto *desc = hw::findPin(mcu, p);
        if (p != hw::kNoPin && u != hw::kNoUnit &&
            (!desc || !hw::findAltFunc(*desc, need.function, u, hw::defaultPeripheralFor(mcu, need.function))))
        {
            return false;
        }
    }
    return true;
}

bool Search::completesClaim(const Variable &var) const
{
    const auto &instance = domain.instances[var.instance];
    for (const auto &need : instance.pins)
    {
        const auto &pin = instance.fields.at(need.param_id);
        if (!pin.automatic && pin.value == hw::kNoPin) { continue; }
        bool uses_field = false;
        bool ready = true;
        for (const auto id : {need.param_id, need.unit_param_id, need.sub_unit_param_id})
        {
            if (id == hw::kNoParamId) { continue; }
            const auto &field = instance.fields.at(id);
            if (&field == &var.field) { uses_field = true; }
            else if (unassigned(field)) { ready = false; }
        }
        if (uses_field && ready) { return true; }
    }
    return false;
}

bool Search::check(bool partial)
{
    checker.reset(domain.board, options);
    size_t index = 0;
    for (const auto &instance : domain.instances)
    {
        if (!budget.spend(instance.pins.size() + 1)) { return false; }
        Claims claims;
        const auto count = hw::claimsFor(std::span{instance.pins}, instance.frequency_param,
            [&](uint16_t id) -> uint32_t {
                if (id == instance.frequency_param) { return instance.frequency_hz; }
                return instance.fields.at(id).value;
            }, claims);
        if (partial)
        {
            for (size_t i = 0; i < count; ++i)
            {
                const auto &pin = instance.pins[i];
                for (const auto id : {pin.unit_param_id, pin.sub_unit_param_id})
                {
                    if (id != hw::kNoParamId && unassigned(instance.fields.at(id)))
                    {
                        claims[i].pin = hw::kNoPin;
                    }
                }
            }
        }
        const auto checked = checker.check({static_cast<uint8_t>(index), std::span{claims}.first(count)});
        if (!checked.ok())
        {
            explain(index, checked);
            return false;
        }
        checker.commit();
        ++index;
    }
    return true;
}

void Search::explain(size_t index, const hw::CheckResult &error)
{
    const auto &instance = domain.instances[index];
    const auto &need = instance.pins[error.claim_index];
    const auto &path = instance.fields.at(need.param_id).path;
    std::string owner;
    if (error.conflict_with_instance < domain.instances.size())
    {
        const auto &other = domain.instances[error.conflict_with_instance];
        owner = "instances." + other.label;
        for (const auto &pin : other.pins)
        {
            const auto &field = other.fields.at(pin.param_id);
            if (&field == &instance.fields.at(need.param_id)) { continue; }
            if (error.conflict == hw::ConflictKind::PinConflict && field.value == error.pin)
            {
                owner = field.path;
                break;
            }
            if (error.peripheral == Peripheral::None || hw::defaultPeripheralFor(mcu, pin.function) != error.peripheral)
            {
                continue;
            }
            const auto id = error.conflict == hw::ConflictKind::FrequencyConflict && pin.sub_unit_param_id != hw::kNoParamId &&
                            error.peripheral == Peripheral::Ledc ? pin.sub_unit_param_id : pin.unit_param_id;
            if (id != hw::kNoParamId && other.fields.at(id).value == error.unit)
            {
                owner = field.path;
                break;
            }
        }
    }
    if (!conflict) { conflict = AllocationDiagnostic{domain.node, path, std::string(conflictMessage(error.conflict)), owner, error}; }
}

void Search::noCandidate(const Variable &var, std::string message)
{
    if (!conflict) { conflict = AllocationDiagnostic{domain.node, var.field.path, std::move(message), {}, {}}; }
}

bool Search::matchPins()
{
    hw::PinSet occupied;
    for (const auto &instance : domain.instances)
    {
        for (const auto &need : instance.pins) { occupied.insert(instance.fields.at(need.param_id).value); }
    }
    size_t row = 0;
    if (match(domain.board, matching, occupied, budget, row)) { return true; }
    if (!budget.exhausted) { noCandidate(*matching[row], "no distinct eligible pins remain for these fields"); }
    return false;
}

Cost Search::cost(bool lower_bound) const
{
    Cost sum{};
    for (const auto &var : vars)
    {
        const auto &field = var.field;
        const size_t component = var.role == Role::Pin ? 0 : 1;
        if (field.value != hw::kNoPin)
        {
            sum[component] += field.preferred && field.preferred != field.value;
            if (component == 0) { sum[3] += scarcity(domain.board, field.value); }
        }
        else if (lower_bound)
        {
            sum[component] += field.preferred && std::ranges::find(var.domain, *field.preferred) == var.domain.end();
            sum[3] += var.minimum_scarcity;
        }
    }
    std::set<std::pair<Peripheral, uint8_t>> clocks;
    for (const auto &instance : domain.instances)
    {
        if (!instance.frequency_hz) { continue; }
        for (const auto &need : instance.pins)
        {
            if (!hw::usesFrequency(need.function)) { continue; }
            const auto &pin = instance.fields.at(need.param_id);
            if (pin.value == hw::kNoPin && (!lower_bound || !pin.automatic)) { continue; }
            const auto kind = hw::defaultPeripheralFor(mcu, need.function);
            const auto id = kind == Peripheral::Ledc ? need.sub_unit_param_id : need.unit_param_id;
            if ((kind == Peripheral::Ledc || kind == Peripheral::Timer) && id != hw::kNoParamId)
            {
                const auto number = instance.fields.at(id).value;
                if (number != hw::kNoUnit) { clocks.emplace(kind, number); }
            }
        }
    }
    sum[2] = lower_bound ? std::max(minimum_clocks, clocks.size()) : clocks.size();
    return sum;
}

void Search::search()
{
    if (!budget.spend() || (best_cost && cost(true) >= *best_cost) || !check(true)) { return; }
    Variable *next = nullptr;
    bool next_completes = false;
    std::vector<uint8_t> possible;
    for (auto *var : coupled)
    {
        if (!unassigned(var->field)) { continue; }
        if (!budget.spend(var->domain.size())) { return; }
        std::vector<uint8_t> choices;
        for (const auto v : var->domain)
        {
            if (compatible(*var, v)) { choices.push_back(v); }
        }
        if (choices.empty())
        {
            noCandidate(*var, "pin and peripheral selections cannot be combined");
            return;
        }
        // Complete claims early so the checker can prune before exploring
        // unrelated assignments. Within each group use the smallest domain.
        const bool completes = completesClaim(*var);
        if (!next || std::tuple{!completes, choices.size()} < std::tuple{!next_completes, possible.size()})
        {
            next = var;
            next_completes = completes;
            possible = std::move(choices);
        }
    }
    if (next)
    {
        for (const auto choice : possible)
        {
            next->field.value = choice;
            search();
            if (budget.exhausted) { break; }
        }
        next->field.value = hw::kNoPin;
        return;
    }

    if (!matchPins()) { return; }
    if (check(false))
    {
        const auto found_cost = cost(false);
        if (!best_cost || found_cost < *best_cost)
        {
            best_cost = found_cost;
            best.clear();
            for (const auto &var : vars) { best.push_back(var.field.value); }
        }
    }
    for (auto *var : matching) { var->field.value = hw::kNoPin; }
}

DomainResult Search::solve()
{
    if (check(true) && prepare())
    {
        // On a matrix MCU the optimum pin assignment is independent of
        // peripheral choices. Solve it once, even for large SPI layouts.
        if (!mcu.gpio_matrix || matchPins())
        {
            if (mcu.gpio_matrix) { matching.clear(); }
            search();
        }
    }
    if (best_cost)
    {
        for (size_t i = 0; i < vars.size(); ++i) { vars[i].field.value = best[i]; }
        if (!budget.exhausted) { return {AllocationStatus::Optimal, {}}; }
    }
    if (budget.exhausted)
    {
        return {best_cost ? AllocationStatus::Feasible : AllocationStatus::Exhausted,
                AllocationDiagnostic{domain.node, {}, best_cost ? "work limit reached before proving optimality" :
                                     "work limit reached before finding a layout", {}, {}}};
    }
    return {AllocationStatus::Infeasible, std::move(conflict)};
}
} // namespace

DomainResult solveAllocationDomain(AllocationDomain &domain, AllocationBudget &budget)
{
    if (domain.instances.empty()) { return {AllocationStatus::Optimal, {}}; }
    if (domain.instances.size() > hw::kMaxInstances ||
        std::ranges::any_of(domain.instances, [](const auto &entry) { return entry.pins.size() > hw::kMaxPinsPerInstance; }))
    {
        return {AllocationStatus::Infeasible, AllocationDiagnostic{domain.node, "instances",
                "layout exceeds the resource checker's capacity", {}, {hw::ConflictKind::TooManyClaims}}};
    }
    return Search(domain, budget).solve();
}
} // namespace drivelink::detail
