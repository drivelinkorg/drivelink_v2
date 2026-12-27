#include "allocation_search.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <tuple>
#include <vector>

namespace drivelink::detail::allocation
{
namespace
{
using Claims = std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance>;

// Matrix pins and software chip selects carry no alternate-function choice.
bool independentPin(const hw::Mcu &mcu, Fn fn)
{
    return mcu.gpio_matrix || fn == Fn::SpiCs || !hw::isPeripheralFunction(fn);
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
            largest_penalty = std::max(largest_penalty, int64_t{pinPenalty(board, pin)});
        }
    }
    std::vector<uint8_t> pins;
    for (const auto &pin : board.mcu->pins)
    {
        if (available.contains(pin.code)) { pins.push_back(pin.code); }
    }
    std::vector<int64_t> penalties;
    for (const auto pin : pins) { penalties.push_back(pinPenalty(board, pin)); }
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
} // namespace

bool isClaimExclusive(const hw::Mcu &mcu, Peripheral kind, Fn fn)
{
    if (kind == Peripheral::Timer)
    {
        return fn == Fn::EncoderA || fn == Fn::EncoderB;
    }
    if (mcu.gpio_matrix)
    {
        const auto *pool = hw::findPool(mcu, kind);
        return pool ? pool->exclusive : true;
    }
    return true;
}

uint8_t spiCsLimit(const hw::Mcu &mcu, Peripheral kind, uint8_t unit)
{
    const auto *pool = hw::findPool(mcu, kind);
    if (!pool || pool->unit_cs_limits.empty() || unit < pool->first_unit) { return 0; }
    const size_t slot = static_cast<size_t>(unit - pool->first_unit);
    return slot < pool->unit_cs_limits.size() ? pool->unit_cs_limits[slot] : 0;
}

bool isBoardReservedUnit(const hw::Board &board, Peripheral kind, uint8_t unit)
{
    return std::ranges::any_of(board.reserved_units, [kind, unit](const auto &reserved) {
        return reserved.peripheral == kind && reserved.unit == unit;
    });
}

// Lower penalty means preferred for automatic assignment:
// input-only pins first (freeing general GPIOs for outputs), then clean pins
// sorted by AF flexibility, then board_used headers, then strap/unsafe pins.
// Open pin groups are a last resort, even after strap pins.
int pinPenalty(const hw::Board &board, uint8_t pin)
{
    const auto *desc = hw::findPin(*board.mcu, pin);
    if (!desc) { return 0; }
    const auto flags = hw::pinFlags(board, pin);
    int score = static_cast<int>(desc->alt_funcs.size());
    if ((flags & hw::pin_flag::kInputOnly) == 0) { score += 1; }
    if ((flags & hw::pin_flag::kBoardUsed) != 0) { score += 64; }
    if ((flags & (hw::pin_flag::kStrap | hw::pin_flag::kUnsafeAtReset)) != 0) { score += 1024; }
    if (hw::pinGroup(board, pin) != hw::pin_group::kNone) { score += 2048; }
    return score;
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

void Search::setRootDiagnostic(std::string path, std::string message, std::string competing,
                               hw::CheckResult resource)
{
    if (!root_conflict)
    {
        root_conflict = AllocationDiagnostic{domain.node, std::move(path), std::move(message),
                                             std::move(competing), resource, AllocationDiagnosticSeverity::Error};
    }
}

bool Search::prepare()
{
    buildDemands();
    if (!validateFixedFields()) { return false; }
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
            Peripheral kind = Peripheral::None;
            auto domain_vals = candidates(instance, id, role, kind);
            vars.push_back({index, field, role, kind, std::move(domain_vals)});
            if (budget.exhausted) { return false; }
            if (vars.back().domain.empty())
            {
                setRootDiagnostic(field.path, role == Role::Pin ? "no eligible pins on this board" : "no eligible peripheral units");
                return false;
            }
            if (role == Role::Pin)
            {
                const auto value = std::ranges::min(vars.back().domain, {}, [&](uint8_t pin_code) {
                    return pinPenalty(domain.board, pin_code);
                });
                vars.back().minimum_penalty = static_cast<size_t>(pinPenalty(domain.board, value));
            }
        }
        for (const auto &need : instance.pins)
        {
            const auto &pin = instance.fields.at(need.param_id);
            const auto kind = hw::defaultPeripheralFor(mcu, need.function);
            if (activePin(pin) && instance.frequency_hz &&
                hw::usesFrequency(need.function) && (kind == Peripheral::Ledc || kind == Peripheral::Timer))
            {
                required_clocks.emplace(kind, instance.frequency_hz);
            }
        }
    }
    if (!checkRootBounds()) { return false; }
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

bool Search::check(bool partial, bool charge_budget, std::optional<AllocationDiagnostic> *out_error)
{
    checker.reset(domain.board, options);
    size_t index = 0;
    for (const auto &instance : domain.instances)
    {
        if (charge_budget && !budget.spend(instance.pins.size() + 1)) { return false; }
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
            if (out_error && !*out_error) { *out_error = explain(index, checked); }
            return false;
        }
        checker.commit();
        ++index;
    }
    return true;
}

AllocationDiagnostic Search::explain(size_t index, const hw::CheckResult &error) const
{
    const auto &instance = domain.instances[index];
    const auto &need = instance.pins[error.claim_index];

    const auto targetFieldId = [&](const AllocationInstance &inst, const PlanningPinNeed &pin_need,
                                   const hw::CheckResult &err, bool for_other) -> uint16_t {
        using enum hw::ConflictKind;
        switch (err.conflict)
        {
            case UnitBusy:
            case PoolExhausted:
            case CsLimit:
                return pin_need.unit_param_id != hw::kNoParamId ? pin_need.unit_param_id : pin_need.param_id;
            case FrequencyConflict:
                if (err.peripheral == Peripheral::Ledc && pin_need.sub_unit_param_id != hw::kNoParamId)
                {
                    return pin_need.sub_unit_param_id;
                }
                return pin_need.unit_param_id != hw::kNoParamId ? pin_need.unit_param_id : pin_need.param_id;
            case InvalidUnit:
            case UnitRequired:
                if (pin_need.sub_unit_param_id != hw::kNoParamId)
                {
                    const uint8_t sub_val = inst.fields.at(pin_need.sub_unit_param_id).value;
                    const uint8_t unit_val = pin_need.unit_param_id != hw::kNoParamId
                                                 ? inst.fields.at(pin_need.unit_param_id).value
                                                 : hw::kNoUnit;
                    const auto *pool = hw::findPool(mcu, err.peripheral);
                    const bool sub_missing = err.conflict == UnitRequired && unit_val != hw::kNoUnit && sub_val == hw::kNoUnit;
                    const bool sub_bad = err.conflict == InvalidUnit && sub_val != hw::kNoUnit && err.unit == sub_val &&
                                         (unit_val != sub_val || !pool || pool->freq_unit_count == 0);
                    if (sub_missing || sub_bad) { return pin_need.sub_unit_param_id; }
                }
                return pin_need.unit_param_id != hw::kNoParamId ? pin_need.unit_param_id : pin_need.param_id;
            default:
                (void)for_other;
                return pin_need.param_id;
        }
    };

    const uint16_t target_id = targetFieldId(instance, need, error, false);
    const auto &path = instance.fields.at(target_id).path;

    std::string owner;
    if (error.conflict_with_instance < domain.instances.size())
    {
        const auto &other = domain.instances[error.conflict_with_instance];
        owner = "instances." + other.label;
        const hw::PinAltFunc *conflicting_af = nullptr;
        if (error.conflict == hw::ConflictKind::ChannelConflict)
        {
            const auto *pd = hw::findPin(mcu, error.pin);
            conflicting_af = pd ? hw::findAltFunc(*pd, need.function, error.unit, error.peripheral) : nullptr;
        }
        for (const auto &pin : other.pins)
        {
            const auto &pin_field = other.fields.at(pin.param_id);
            if (&pin_field == &instance.fields.at(need.param_id)) { continue; }
            if (error.conflict == hw::ConflictKind::PinConflict && pin_field.value == error.pin)
            {
                owner = pin_field.path;
                break;
            }
            if (error.peripheral == Peripheral::None ||
                hw::defaultPeripheralFor(mcu, pin.function) != error.peripheral)
            {
                continue;
            }
            if (error.conflict == hw::ConflictKind::ChannelConflict && conflicting_af &&
                pin.unit_param_id != hw::kNoParamId &&
                other.fields.at(pin.unit_param_id).value == error.unit &&
                pin.function != Fn::SpiCs)
            {
                const auto *od = hw::findPin(mcu, pin_field.value);
                const auto *oaf = od ? hw::findAltFunc(*od, pin.function, error.unit, error.peripheral) : nullptr;
                if (oaf && oaf->channel == conflicting_af->channel)
                {
                    owner = pin_field.path;
                    break;
                }
                continue;
            }
            const auto id = error.conflict == hw::ConflictKind::FrequencyConflict &&
                                    pin.sub_unit_param_id != hw::kNoParamId &&
                                    error.peripheral == Peripheral::Ledc
                                ? pin.sub_unit_param_id
                                : pin.unit_param_id;
            if (id != hw::kNoParamId && other.fields.at(id).value == error.unit)
            {
                owner = other.fields.at(id).path;
                break;
            }
        }
    }
    return AllocationDiagnostic{domain.node, path, std::string(conflictMessage(error.conflict)), owner, error,
                                AllocationDiagnosticSeverity::Error};
}

bool Search::matchPins(bool at_root)
{
    hw::PinSet occupied;
    for (const auto &instance : domain.instances)
    {
        for (const auto &need : instance.pins) { occupied.insert(instance.fields.at(need.param_id).value); }
    }
    size_t row = 0;
    if (match(domain.board, matching, occupied, budget, row)) { return true; }
    if (at_root && !budget.exhausted && row < matching.size())
    {
        setRootDiagnostic(matching[row]->field.path, "no distinct eligible pins remain for these fields");
    }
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
            if (component == 0) { sum[3] += static_cast<size_t>(pinPenalty(domain.board, field.value)); }
        }
        else if (lower_bound)
        {
            sum[component] += field.preferred && std::ranges::find(var.domain, *field.preferred) == var.domain.end();
            sum[3] += var.minimum_penalty;
        }
    }
    std::set<std::pair<Peripheral, uint8_t>> clocks;
    std::set<std::pair<Peripheral, uint8_t>> locked_clocks;
    std::set<std::pair<Peripheral, uint32_t>> covered_freqs;
    for (const auto &instance : domain.instances)
    {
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
                if (number != hw::kNoUnit)
                {
                    clocks.emplace(kind, number);
                    if (instance.frequency_hz != 0)
                    {
                        locked_clocks.emplace(kind, number);
                        covered_freqs.emplace(kind, instance.frequency_hz);
                    }
                }
            }
        }
    }
    if (!lower_bound)
    {
        sum[2] = clocks.size();
    }
    else
    {
        size_t uncovered = 0;
        for (const auto &freq : required_clocks)
        {
            if (!covered_freqs.contains(freq)) { ++uncovered; }
        }
        const size_t unlocked_clocks = clocks.size() - locked_clocks.size();
        const size_t additional = uncovered > unlocked_clocks ? uncovered - unlocked_clocks : 0;
        sum[2] = clocks.size() + additional;
    }
    return sum;
}

// Keeps the current, checked assignment when it costs less than the best one.
void Search::keepIfBetter()
{
    const auto found_cost = cost(false);
    if (best_cost && found_cost >= *best_cost) { return; }
    best_cost = found_cost;
    best.clear();
    for (const auto &var : vars) { best.push_back(var.field.value); }
}

// Solves the instances one at a time, each around the ones before it, and
// writes the result to this search's fields. False when one has no place left.
bool Search::solveInOrder(std::span<const size_t> order, AllocationBudget &seed_budget)
{
    AllocationDomain partial{domain.board, domain.node, {}, {}, domain.closed_groups};
    for (size_t placed = 0; placed < order.size(); ++placed)
    {
        // The fixed pins of the instances still to come stay free for them.
        partial.reserved = domain.reserved;
        for (const size_t later : order.subspan(placed + 1))
        {
            const auto &instance = domain.instances[later];
            for (const auto &need : instance.pins)
            {
                const auto &pin = instance.fields.at(need.param_id);
                if (!pin.automatic) { partial.reserved.insert(pin.value); }
            }
        }
        partial.instances.push_back(domain.instances[order[placed]]);
        const auto status = solveAllocationDomain(partial, seed_budget).status;
        if (status != AllocationStatus::Optimal && status != AllocationStatus::Feasible) { return false; }
        for (auto &[_, field] : partial.instances.back().fields) { field.automatic = false; }
    }
    for (auto &var : vars)
    {
        const auto placed = static_cast<size_t>(std::ranges::find(order, var.instance) - order.begin());
        const auto &fields = domain.instances[var.instance].fields;
        const auto id = std::ranges::find_if(fields, [&](const auto &entry) { return &entry.second == &var.field; })->first;
        var.field.value = partial.instances[placed].fields.at(id).value;
    }
    return true;
}

// With fixed alternate functions the joint search can spend its whole budget
// near a poor first layout. Up to a quarter of the budget first goes to placing
// the instances one by one in several orders. The joint search then has to beat
// the best of those layouts.
void Search::seedFromOrders()
{
    constexpr size_t kBudgetShare = 4;
    constexpr size_t kOrders = 16;
    std::vector<size_t> choices(domain.instances.size(), 0); // 0: nothing to assign
    for (const auto &var : vars)
    {
        auto &fewest = choices[var.instance];
        fewest = fewest ? std::min(fewest, var.domain.size()) : var.domain.size();
    }
    if (choices.size() - static_cast<size_t>(std::ranges::count(choices, size_t{0})) < 2) { return; }

    // Instances that already hold a pin or unit go first, so the others are
    // placed around them. Only the free ones change places between orders.
    std::vector<size_t> order(choices.size());
    for (size_t index = 0; index < order.size(); ++index) { order[index] = index; }
    const auto free = std::ranges::stable_partition(order, [&](size_t index) {
        return choices[index] == 0 || std::ranges::any_of(domain.instances[index].fields, [](const auto &entry) {
            return !entry.second.automatic && entry.second.value != hw::kNoPin;
        });
    });

    const size_t share = budget.remaining / kBudgetShare;
    AllocationBudget seed_budget{share};
    uint64_t random = 1; // a fixed Lehmer sequence: the same orders on every run and platform
    // Fewer than two free instances have only one order.
    const size_t orders = free.size() < 2 ? 1 : kOrders;
    for (size_t attempt = 0; attempt < orders && !seed_budget.exhausted; ++attempt)
    {
        if (attempt == 1) { std::ranges::stable_sort(free, {}, [&](size_t index) { return choices[index]; }); }
        for (size_t left = free.size(); attempt > 1 && left > 1; --left)
        {
            random = random * 48271 % 2147483647;
            std::swap(free[left - 1], free[random % left]);
        }
        if (solveInOrder(order, seed_budget) && check(false, false)) { keepIfBetter(); }
        for (auto &var : vars) { var.field.value = hw::kNoPin; }
    }
    budget.spend(share - seed_budget.remaining);
}

void Search::search(size_t depth)
{
    if (!budget.spend() || (best_cost && cost(true) >= *best_cost)) { return; }
    std::optional<AllocationDiagnostic> child_err;
    if (!check(true, true, (depth <= 1 && vars.size() == 1) ? &child_err : nullptr))
    {
        if (depth == 1 && vars.size() == 1 && child_err && !single_var_conflict)
        {
            single_var_conflict = std::move(*child_err);
        }
        return;
    }

    std::vector<std::vector<uint8_t>> valid_choices(coupled.size());
    Variable *next = nullptr;
    size_t next_idx = 0;
    bool next_completes = false;
    for (size_t i = 0; i < coupled.size(); ++i)
    {
        auto *var = coupled[i];
        if (!unassigned(var->field)) { continue; }
        if (!budget.spend(var->domain.size())) { return; }
        auto &choices = valid_choices[i];
        for (const auto v : var->domain)
        {
            if (compatible(*var, v)) { choices.push_back(v); }
        }
        if (choices.empty())
        {
            if (depth == 0 && vars.size() == 1 && !single_var_conflict)
            {
                const auto saved = var->field.value;
                var->field.value = var->domain.front();
                (void)check(false, false, &single_var_conflict);
                var->field.value = saved;
            }
            return;
        }
    }
    if (!dynamicBoundsOk(valid_choices)) { return; }

    for (size_t i = 0; i < coupled.size(); ++i)
    {
        auto *var = coupled[i];
        if (!unassigned(var->field)) { continue; }
        const bool completes = completesClaim(*var);
        if (!next || std::tuple{!completes, valid_choices[i].size()} <
                         std::tuple{!next_completes, valid_choices[next_idx].size()})
        {
            next = var;
            next_idx = i;
            next_completes = completes;
        }
    }
    if (next)
    {
        const auto choices = filterSymmetricChoices(*next, valid_choices[next_idx], valid_choices);
        for (const auto choice : choices)
        {
            next->field.value = choice;
            search(depth + 1);
            if (budget.exhausted) { break; }
        }
        next->field.value = hw::kNoPin;
        return;
    }

    if (!matchPins(false)) { return; }
    if (check(false, true, (depth == 0 && vars.size() == 1) ? &child_err : nullptr)) { keepIfBetter(); }
    for (auto *var : matching) { var->field.value = hw::kNoPin; }
}

DomainResult Search::solve()
{
    if (countAutomaticFields(domain) == 0)
    {
        if (check(false, false, &root_conflict)) { return {AllocationStatus::Optimal, {}}; }
        return {AllocationStatus::Infeasible, std::move(root_conflict)};
    }
    if (check(true, true, &root_conflict) && prepare())
    {
        // On a matrix MCU the optimum pin assignment is independent of
        // peripheral choices. Solve it once, even for large SPI layouts.
        if (!mcu.gpio_matrix || matchPins(true))
        {
            if (mcu.gpio_matrix) { matching.clear(); }
            else { seedFromOrders(); }
            search(0);
        }
    }
    if (best_cost)
    {
        for (size_t i = 0; i < vars.size(); ++i) { vars[i].field.value = best[i]; }
        if (!budget.exhausted) { return {AllocationStatus::Optimal, {}}; }
    }
    else
    {
        for (auto &var : vars) { var.field.value = hw::kNoPin; }
    }
    if (budget.exhausted)
    {
        return {best_cost ? AllocationStatus::Feasible : AllocationStatus::Exhausted,
                AllocationDiagnostic{domain.node, {},
                                     best_cost ? "work limit reached before proving optimality"
                                               : "work limit reached before finding a layout",
                                     {}, {},
                                     best_cost ? AllocationDiagnosticSeverity::Warning
                                               : AllocationDiagnosticSeverity::Error}};
    }
    if (root_conflict) { return {AllocationStatus::Infeasible, std::move(root_conflict)}; }
    if (single_var_conflict) { return {AllocationStatus::Infeasible, std::move(single_var_conflict)}; }
    return {AllocationStatus::Infeasible,
            AllocationDiagnostic{domain.node, {},
                                 "no combination of pin and peripheral assignments satisfies all constraints",
                                 {}, {}, AllocationDiagnosticSeverity::Error}};
}
} // namespace drivelink::detail::allocation

namespace drivelink::detail
{
size_t countAutomaticFields(const AllocationDomain &domain)
{
    size_t count = 0;
    for (const auto &instance : domain.instances)
    {
        for (const auto &[_, field] : instance.fields)
        {
            if (field.automatic) { ++count; }
        }
    }
    return count;
}

DomainResult solveAllocationDomain(AllocationDomain &domain, AllocationBudget &budget)
{
    if (domain.instances.empty()) { return {AllocationStatus::Optimal, {}}; }
    namespace hw = hwcaps;
    if (domain.instances.size() > hw::kMaxInstances ||
        std::ranges::any_of(domain.instances, [](const auto &entry) { return entry.pins.size() > hw::kMaxPinsPerInstance; }))
    {
        return {AllocationStatus::Infeasible, AllocationDiagnostic{domain.node, "instances",
                "layout exceeds the resource checker's capacity", {}, {hw::ConflictKind::TooManyClaims},
                AllocationDiagnosticSeverity::Error}};
    }
    return allocation::Search(domain, budget).solve();
}
} // namespace drivelink::detail
