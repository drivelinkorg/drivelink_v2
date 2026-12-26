#include "allocation_solver.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <vector>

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
using Claims = std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance>;

bool unassigned(const AllocationField &field)
{
    return field.automatic && field.value == hw::kNoPin;
}

bool activePin(const AllocationField &field)
{
    return field.automatic || field.value != hw::kNoPin;
}

// Matrix pins and software chip selects carry no alternate-function choice.
bool independentPin(const hw::Mcu &mcu, Fn fn)
{
    return mcu.gpio_matrix || fn == Fn::SpiCs || !hw::isPeripheralFunction(fn);
}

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

std::string peripheralName(Peripheral kind)
{
    switch (kind)
    {
        case Peripheral::None: return "peripheral";
        case Peripheral::Gpio: return "GPIO";
        case Peripheral::Timer: return "Timer";
        case Peripheral::Mcpwm: return "MCPWM";
        case Peripheral::Pcnt: return "PCNT";
        case Peripheral::Ledc: return "LEDC";
        case Peripheral::I2c: return "I2C";
        case Peripheral::Spi: return "SPI";
        case Peripheral::Uart: return "UART";
        case Peripheral::PwmSlice: return "PWM slice";
        case Peripheral::Pio: return "PIO";
        case Peripheral::Hrtim: return "HRTIM";
        case Peripheral::Octospi: return "OCTOSPI";
    }
    return "peripheral";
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

bool pinAllowedForNeed(const hw::Board &board, const hw::Mcu &mcu, const AllocationField &field,
                       const PlanningPinNeed &need, const hw::PinDesc &pin, const hw::PinSet &reserved,
                       uint8_t closed_groups)
{
    const auto flags = hw::pinFlags(board, pin.code, closed_groups);
    return pin.code >= field.min && pin.code <= field.max && !reserved.contains(pin.code) &&
           hw::isModulePinAllowed(board, pin.code, closed_groups) &&
           (!hw::isOutputFunction(need.function) ||
            !(flags & (hw::pin_flag::kUnsafeAtReset | hw::pin_flag::kInputOnly))) &&
           hw::pinSupportsFunction(mcu, pin, need.function);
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

// Maximum cardinality matching via Kuhn's algorithm to detect over-subscribed
// unit pools at the root and in dynamic search bounds without false positives.
bool canMatchDistinct(const std::vector<std::vector<uint8_t>> &options)
{
    std::map<uint8_t, size_t> owner;
    auto augment = [&](auto &self, size_t left, std::set<uint8_t> &visited) -> bool {
        for (const uint8_t right : options[left])
        {
            if (!visited.insert(right).second) { continue; }
            const auto it = owner.find(right);
            if (it == owner.end() || self(self, it->second, visited))
            {
                owner[right] = left;
                return true;
            }
        }
        return false;
    };
    for (size_t i = 0; i < options.size(); ++i)
    {
        std::set<uint8_t> visited;
        if (!augment(augment, i, visited)) { return false; }
    }
    return true;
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
    void buildDemands();
    bool validateFixedFields();
    bool checkRootBounds();
    void search(size_t depth = 0);
    bool check(bool partial, bool charge_budget, std::optional<AllocationDiagnostic> *out_error = nullptr);
    bool matchPins(bool at_root);
    void keepIfBetter();
    bool solveInOrder(std::span<const size_t> order, AllocationBudget &seed_budget);
    void seedFromOrders();
    Cost cost(bool lower_bound) const;
    std::vector<uint8_t> candidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out);
    bool compatible(const Variable &var, uint8_t value) const;
    bool completesClaim(const Variable &var) const;
    bool dynamicBoundsOk(const std::vector<std::vector<uint8_t>> &valid_choices) const;
    std::vector<uint8_t> filterSymmetricChoices(const Variable &next, const std::vector<uint8_t> &possible,
                                                const std::vector<std::vector<uint8_t>> &valid_choices) const;
    AllocationDiagnostic explain(size_t instance, const hw::CheckResult &error) const;
    void setRootDiagnostic(std::string path, std::string message, std::string competing = {},
                           hw::CheckResult resource = {});
};

void Search::setRootDiagnostic(std::string path, std::string message, std::string competing,
                               hw::CheckResult resource)
{
    if (!root_conflict)
    {
        root_conflict = AllocationDiagnostic{domain.node, std::move(path), std::move(message),
                                             std::move(competing), resource, AllocationDiagnosticSeverity::Error};
    }
}

void Search::buildDemands()
{
    demands.clear();
    for (size_t inst_idx = 0; inst_idx < domain.instances.size(); ++inst_idx)
    {
        const auto &instance = domain.instances[inst_idx];
        for (size_t need_idx = 0; need_idx < instance.pins.size(); ++need_idx)
        {
            const auto &need = instance.pins[need_idx];
            if (!activePin(instance.fields.at(need.param_id))) { continue; }
            const auto kind = hw::defaultPeripheralFor(mcu, need.function);
            if (!hw::isPeripheralFunction(need.function) || kind == Peripheral::None) { continue; }
            const bool excl = isClaimExclusive(mcu, kind, need.function);
            auto existing = std::ranges::find_if(demands, [&](const Demand &d) {
                return d.instance == inst_idx && d.peripheral == kind &&
                       need.group != hw::kNoGroup && d.group == need.group;
            });
            if (existing != demands.end())
            {
                existing->exclusive = existing->exclusive || excl;
                existing->cs_count += (need.function == Fn::SpiCs);
                if (existing->unit_param_id == hw::kNoParamId && need.unit_param_id != hw::kNoParamId)
                {
                    existing->unit_param_id = need.unit_param_id;
                    existing->unit_path = instance.fields.at(need.unit_param_id).path;
                }
                if (existing->sub_unit_param_id == hw::kNoParamId && need.sub_unit_param_id != hw::kNoParamId)
                {
                    existing->sub_unit_param_id = need.sub_unit_param_id;
                    existing->sub_unit_path = instance.fields.at(need.sub_unit_param_id).path;
                }
                existing->pin_indices.push_back(need_idx);
            }
            else
            {
                Demand d;
                d.instance = inst_idx;
                d.group = need.group;
                d.peripheral = kind;
                d.exclusive = excl;
                d.unit_param_id = need.unit_param_id;
                d.sub_unit_param_id = need.sub_unit_param_id;
                d.frequency_hz = hw::usesFrequency(need.function) ? instance.frequency_hz : 0;
                d.cs_count = (need.function == Fn::SpiCs) ? 1 : 0;
                if (d.unit_param_id != hw::kNoParamId)
                {
                    d.unit_path = instance.fields.at(d.unit_param_id).path;
                }
                else
                {
                    d.unit_path = instance.fields.at(need.param_id).path;
                }
                if (mcu.gpio_matrix && d.peripheral == Peripheral::Ledc && d.sub_unit_param_id != hw::kNoParamId)
                {
                    d.sub_unit_path = instance.fields.at(d.sub_unit_param_id).path;
                }
                d.pin_indices.push_back(need_idx);
                demands.push_back(std::move(d));
            }
        }
    }
}

bool Search::validateFixedFields()
{
    std::map<uint8_t, std::pair<size_t, std::string>> seen_fixed_pins;
    for (size_t inst_idx = 0; inst_idx < domain.instances.size(); ++inst_idx)
    {
        const auto &instance = domain.instances[inst_idx];
        for (size_t need_idx = 0; need_idx < instance.pins.size(); ++need_idx)
        {
            const auto &need = instance.pins[need_idx];
            const auto &pin = instance.fields.at(need.param_id);
            if (pin.automatic || pin.value == hw::kNoPin) { continue; }
            const auto failPin = [&](hw::ConflictKind kind, std::string competing = {},
                                     uint8_t other_inst = hw::kNoInstance) {
                setRootDiagnostic(pin.path, std::string(conflictMessage(kind)), std::move(competing),
                                  {kind, static_cast<uint8_t>(need_idx), pin.value, Peripheral::None, hw::kNoUnit, other_inst});
                return false;
            };
            const auto *desc = hw::findPin(mcu, pin.value);
            if (!desc) { return failPin(hw::ConflictKind::NoSuchPin); }
            if (domain.reserved.contains(pin.value) ||
                !hw::isModulePinAllowed(domain.board, pin.value, domain.closed_groups))
            {
                return failPin(hw::ConflictKind::PinReserved);
            }
            const auto flags = hw::pinFlags(domain.board, pin.value, domain.closed_groups);
            if (hw::isOutputFunction(need.function))
            {
                if ((flags & hw::pin_flag::kInputOnly) != 0) { return failPin(hw::ConflictKind::InputOnly); }
                if ((flags & hw::pin_flag::kUnsafeAtReset) != 0) { return failPin(hw::ConflictKind::UnsafeAtReset); }
            }
            if (!hw::pinSupportsFunction(mcu, *desc, need.function))
            {
                return failPin(hw::ConflictKind::PinFunction);
            }
            const auto [it, inserted] = seen_fixed_pins.try_emplace(pin.value, inst_idx, pin.path);
            if (!inserted)
            {
                return failPin(hw::ConflictKind::PinConflict, it->second.second, static_cast<uint8_t>(it->second.first));
            }
        }
    }

    struct FixedUnitUse
    {
        size_t instance;
        bool exclusive;
        std::string path;
    };
    std::map<std::pair<Peripheral, uint8_t>, FixedUnitUse> fixed_units;
    std::map<std::pair<Peripheral, uint8_t>, std::pair<uint32_t, std::string>> fixed_freqs;
    const auto failUnit = [&](const std::string &path, hw::ConflictKind kind, Peripheral peripheral, uint8_t unit,
                              std::string competing = {}, uint8_t other_inst = hw::kNoInstance) {
        setRootDiagnostic(path, std::string(conflictMessage(kind)), std::move(competing),
                          {kind, 0, hw::kNoPin, peripheral, unit, other_inst});
        return false;
    };
    // A fixed unit runs at one frequency: false when another fixed field asked
    // for a different one.
    const auto claimFrequency = [&](const std::string &path, Peripheral peripheral, uint8_t unit, uint32_t frequency_hz) {
        const auto key = std::pair{peripheral, unit};
        const auto it = fixed_freqs.find(key);
        if (it != fixed_freqs.end() && it->second.first != frequency_hz)
        {
            return failUnit(path, hw::ConflictKind::FrequencyConflict, peripheral, unit, it->second.second);
        }
        fixed_freqs.try_emplace(key, frequency_hz, path);
        return true;
    };
    for (const auto &d : demands)
    {
        const auto &instance = domain.instances[d.instance];
        const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, d.peripheral) : nullptr;
        if (d.unit_param_id != hw::kNoParamId)
        {
            const auto &unit = instance.fields.at(d.unit_param_id);
            if (!unit.automatic)
            {
                if (unit.value == hw::kNoUnit)
                {
                    return failUnit(unit.path, hw::ConflictKind::UnitRequired, d.peripheral, hw::kNoUnit);
                }
                if (isBoardReservedUnit(domain.board, d.peripheral, unit.value) ||
                    (pool && (unit.value < pool->first_unit || unit.value >= pool->first_unit + pool->unit_count)))
                {
                    return failUnit(unit.path, hw::ConflictKind::InvalidUnit, d.peripheral, unit.value);
                }
                if (const uint8_t limit = spiCsLimit(mcu, d.peripheral, unit.value);
                    limit > 0 && d.cs_count > limit)
                {
                    return failUnit(unit.path, hw::ConflictKind::CsLimit, d.peripheral, unit.value);
                }
                const auto [uit, uinserted] =
                    fixed_units.try_emplace(std::pair{d.peripheral, unit.value}, FixedUnitUse{d.instance, d.exclusive, unit.path});
                if (!uinserted && (d.exclusive || uit->second.exclusive))
                {
                    return failUnit(unit.path, hw::ConflictKind::UnitBusy, d.peripheral, unit.value, uit->second.path,
                                    static_cast<uint8_t>(uit->second.instance));
                }
                if (!mcu.gpio_matrix && d.peripheral == Peripheral::Timer && !d.exclusive && d.frequency_hz != 0 &&
                    !claimFrequency(unit.path, Peripheral::Timer, unit.value, d.frequency_hz))
                {
                    return false;
                }
            }
        }
        if (mcu.gpio_matrix && d.peripheral == Peripheral::Ledc && d.sub_unit_param_id != hw::kNoParamId)
        {
            const auto &sub = instance.fields.at(d.sub_unit_param_id);
            if (!sub.automatic)
            {
                if (!pool || pool->freq_unit_count == 0)
                {
                    if (sub.value != hw::kNoUnit)
                    {
                        return failUnit(sub.path, hw::ConflictKind::InvalidUnit, d.peripheral, sub.value);
                    }
                }
                else
                {
                    if (sub.value == hw::kNoUnit)
                    {
                        return failUnit(sub.path, hw::ConflictKind::UnitRequired, d.peripheral, hw::kNoUnit);
                    }
                    if (sub.value < pool->freq_first_unit || sub.value >= pool->freq_first_unit + pool->freq_unit_count)
                    {
                        return failUnit(sub.path, hw::ConflictKind::InvalidUnit, d.peripheral, sub.value);
                    }
                    if (d.frequency_hz != 0 && !claimFrequency(sub.path, d.peripheral, sub.value, d.frequency_hz))
                    {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

std::vector<uint8_t> Search::candidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out)
{
    const auto &field = instance.fields.at(id);
    std::vector<uint8_t> out;
    if (role == Role::Pin)
    {
        const auto need = std::ranges::find(instance.pins, id, &PlanningPinNeed::param_id);
        kind_out = hw::defaultPeripheralFor(mcu, need->function);
        std::optional<uint8_t> fixed_unit;
        if (!mcu.gpio_matrix && need->unit_param_id != hw::kNoParamId && need->function != Fn::SpiCs)
        {
            const auto &uf = instance.fields.at(need->unit_param_id);
            if (!uf.automatic && uf.value != hw::kNoUnit) { fixed_unit = uf.value; }
        }
        for (const auto &pin : mcu.pins)
        {
            if (!budget.spend()) { break; }
            if (!pinAllowedForNeed(domain.board, mcu, field, *need, pin, domain.reserved, domain.closed_groups)) { continue; }
            if (fixed_unit && !hw::findAltFunc(pin, need->function, *fixed_unit, kind_out)) { continue; }
            out.push_back(pin.code);
        }
    }
    else
    {
        const auto need = std::ranges::find_if(instance.pins, [id, role](const auto &p) {
            return id == (role == Role::Unit ? p.unit_param_id : p.sub_unit_param_id);
        });
        const auto kind = hw::defaultPeripheralFor(mcu, need->function);
        kind_out = kind;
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
                if (!units.contains(static_cast<uint8_t>(unit))) { continue; }
                const auto unit_val = static_cast<uint8_t>(unit);
                bool feasible = true;
                for (const auto &group_need : instance.pins)
                {
                    if (group_need.unit_param_id != id) { continue; }
                    const auto &pin_field = instance.fields.at(group_need.param_id);
                    if (!activePin(pin_field) || group_need.function == Fn::SpiCs) { continue; }
                    if (!pin_field.automatic)
                    {
                        const auto *desc = hw::findPin(mcu, pin_field.value);
                        if (!desc || !hw::findAltFunc(*desc, group_need.function, unit_val, kind))
                        {
                            feasible = false;
                            break;
                        }
                    }
                    else
                    {
                        const bool has_pin = std::ranges::any_of(mcu.pins, [&](const hw::PinDesc &p) {
                            return pinAllowedForNeed(domain.board, mcu, pin_field, group_need, p, domain.reserved,
                                                     domain.closed_groups) &&
                                   hw::findAltFunc(p, group_need.function, unit_val, kind) != nullptr;
                        });
                        if (!has_pin)
                        {
                            feasible = false;
                            break;
                        }
                    }
                }
                if (feasible) { out.push_back(unit_val); }
            }
        }
        size_t cs_needed = 0;
        if (role == Role::Unit && kind == Peripheral::Spi)
        {
            for (const auto &group_need : instance.pins)
            {
                if (group_need.function == Fn::SpiCs && activePin(instance.fields.at(group_need.param_id)) &&
                    (group_need.unit_param_id == id || (need->group != hw::kNoGroup && group_need.group == need->group)))
                {
                    ++cs_needed;
                }
            }
        }
        std::erase_if(out, [&](uint8_t value) {
            if (value < field.min || value > field.max) { return true; }
            if (role == Role::Unit && isBoardReservedUnit(domain.board, kind, value)) { return true; }
            if (role == Role::Unit && cs_needed > 0)
            {
                const uint8_t limit = spiCsLimit(mcu, kind, value);
                if (limit > 0 && cs_needed > limit) { return true; }
            }
            return false;
        });
    }
    std::ranges::sort(out, [&](uint8_t lhs, uint8_t rhs) {
        const auto order = [&](uint8_t value) {
            return std::tuple{field.preferred != value, role == Role::Pin ? pinPenalty(domain.board, value) : 0, value};
        };
        return order(lhs) < order(rhs);
    });
    return out;
}

bool Search::checkRootBounds()
{
    // Helper: candidate unit domain for a Demand's unit or sub_unit field.
    const auto fieldOptions = [&](const AllocationInstance &inst, uint16_t param_id) -> std::vector<uint8_t> {
        if (param_id == hw::kNoParamId) { return {}; }
        const auto &f = inst.fields.at(param_id);
        if (!f.automatic) { return f.value == hw::kNoUnit ? std::vector<uint8_t>{} : std::vector<uint8_t>{f.value}; }
        const auto var = std::ranges::find_if(vars, [&](const Variable &v) { return &v.field == &f; });
        return var != vars.end() ? var->domain : std::vector<uint8_t>{};
    };

    // 1. Per-peripheral unit, SPI CS, and frequency counting bounds.
    std::set<Peripheral> peripherals;
    for (const auto &d : demands) { peripherals.insert(d.peripheral); }
    for (const Peripheral kind : peripherals)
    {
        const auto unit_word = [&](bool plural) {
            if (kind == Peripheral::Ledc) { return plural ? "channels" : "channel"; }
            return plural ? "units" : "unit";
        };
        std::vector<const Demand *> excl_demands;
        std::vector<std::vector<uint8_t>> excl_options;
        std::set<uint8_t> excl_union;
        for (const auto &d : demands)
        {
            if (d.peripheral != kind || !d.exclusive) { continue; }
            auto opts = fieldOptions(domain.instances[d.instance], d.unit_param_id);
            for (const uint8_t u : opts) { excl_union.insert(u); }
            excl_demands.push_back(&d);
            excl_options.push_back(std::move(opts));
        }

        // SPI CS Hall check against all non-reserved pool units first so CS-limited
        // exhaustion reports CsLimit rather than generic PoolExhausted.
        const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, kind) : nullptr;
        if (pool && !pool->unit_cs_limits.empty() && !excl_demands.empty())
        {
            std::vector<std::pair<size_t, std::string>> cs_demands;
            for (const auto *d : excl_demands)
            {
                cs_demands.emplace_back(d->cs_count, d->unit_path);
            }
            std::vector<size_t> capacities;
            for (unsigned n = pool->first_unit; n < pool->first_unit + pool->unit_count && n < hw::kNoUnit; ++n)
            {
                const auto u = static_cast<uint8_t>(n);
                if (isBoardReservedUnit(domain.board, kind, u)) { continue; }
                const uint8_t lim = spiCsLimit(mcu, kind, u);
                capacities.push_back(lim == 0 ? std::numeric_limits<size_t>::max() : size_t{lim});
            }
            std::ranges::sort(cs_demands, [](const auto &a, const auto &b) { return a.first > b.first; });
            std::ranges::sort(capacities, std::greater<>{});
            for (size_t i = 0; i < cs_demands.size() && i < capacities.size(); ++i)
            {
                if (cs_demands[i].first > capacities[i])
                {
                    setRootDiagnostic(cs_demands[i].second,
                                      peripheralName(kind) + ": chip-select requirements exceed unit capacities", {},
                                      {hw::ConflictKind::CsLimit, 0, hw::kNoPin, kind, hw::kNoUnit});
                    return false;
                }
            }
        }

        if (excl_demands.size() > excl_union.size() || !canMatchDistinct(excl_options))
        {
            const auto *culprit = excl_demands.back();
            std::string msg = peripheralName(kind) + ": " + std::to_string(excl_demands.size()) + " " +
                              (kind == Peripheral::Timer ? "exclusive units" : unit_word(excl_demands.size() != 1)) +
                              " needed, " + std::to_string(excl_union.size()) + " available";
            setRootDiagnostic(culprit->unit_path, std::move(msg), {},
                              {hw::ConflictKind::PoolExhausted, 0, hw::kNoPin, kind, hw::kNoUnit});
            return false;
        }

        // GPIO-matrix shared frequency sub-units (e.g. LEDC timers).
        if (pool && pool->freq_unit_count > 0)
        {
            std::set<uint8_t> freq_union;
            std::set<uint8_t> fixed_sub_units;
            std::set<uint32_t> covered_freqs;
            std::set<uint32_t> all_freqs;
            std::string last_sub_path;
            for (const auto &d : demands)
            {
                if (d.peripheral != kind || d.sub_unit_param_id == hw::kNoParamId) { continue; }
                last_sub_path = d.sub_unit_path;
                const auto &sub = domain.instances[d.instance].fields.at(d.sub_unit_param_id);
                if (!sub.automatic)
                {
                    fixed_sub_units.insert(sub.value);
                    freq_union.insert(sub.value);
                    if (d.frequency_hz != 0) { covered_freqs.insert(d.frequency_hz); }
                }
                else
                {
                    for (const uint8_t u : fieldOptions(domain.instances[d.instance], d.sub_unit_param_id))
                    {
                        freq_union.insert(u);
                    }
                }
                if (d.frequency_hz != 0) { all_freqs.insert(d.frequency_hz); }
            }
            size_t uncovered_freqs = 0;
            for (const uint32_t hz : all_freqs)
            {
                if (!covered_freqs.contains(hz)) { ++uncovered_freqs; }
            }
            const size_t min_timers_needed = fixed_sub_units.size() + uncovered_freqs;
            if (min_timers_needed > freq_union.size())
            {
                setRootDiagnostic(last_sub_path,
                                  peripheralName(kind) + ": " + std::to_string(all_freqs.size()) +
                                      " distinct frequencies needed, " + std::to_string(freq_union.size()) +
                                      " timers available",
                                  {}, {hw::ConflictKind::FrequencyConflict, 0, hw::kNoPin, kind, hw::kNoUnit});
                return false;
            }
        }

        // Fixed-AF shared timers: distinct PWM frequencies + exclusive timers cannot exceed Timer union.
        if (!mcu.gpio_matrix && kind == Peripheral::Timer)
        {
            std::set<uint8_t> shared_union;
            std::set<uint8_t> fixed_shared_units;
            std::set<uint32_t> covered_freqs;
            std::set<uint32_t> all_freqs;
            bool has_zero_freq_auto = false;
            std::string last_shared_path;
            for (const auto &d : demands)
            {
                if (d.peripheral != Peripheral::Timer || d.exclusive) { continue; }
                last_shared_path = d.unit_path;
                const auto &uf = domain.instances[d.instance].fields.at(d.unit_param_id);
                if (!uf.automatic)
                {
                    fixed_shared_units.insert(uf.value);
                    shared_union.insert(uf.value);
                    if (d.frequency_hz != 0) { covered_freqs.insert(d.frequency_hz); }
                }
                else
                {
                    for (const uint8_t u : fieldOptions(domain.instances[d.instance], d.unit_param_id))
                    {
                        shared_union.insert(u);
                    }
                    if (d.frequency_hz == 0) { has_zero_freq_auto = true; }
                }
                if (d.frequency_hz != 0) { all_freqs.insert(d.frequency_hz); }
            }
            size_t uncovered_pwm = 0;
            for (const uint32_t hz : all_freqs)
            {
                if (!covered_freqs.contains(hz)) { ++uncovered_pwm; }
            }
            if (has_zero_freq_auto && fixed_shared_units.empty() && uncovered_pwm == 0)
            {
                uncovered_pwm = 1;
            }
            const size_t min_shared_units = fixed_shared_units.size() + uncovered_pwm;
            if (min_shared_units > shared_union.size())
            {
                setRootDiagnostic(last_shared_path,
                                  "Timer: " + std::to_string(all_freqs.size()) + " distinct frequencies needed, " +
                                      std::to_string(shared_union.size()) + " timers available",
                                  {}, {hw::ConflictKind::FrequencyConflict, 0, hw::kNoPin, Peripheral::Timer, hw::kNoUnit});
                return false;
            }
            std::set<uint8_t> all_timer_union = excl_union;
            all_timer_union.insert(shared_union.begin(), shared_union.end());
            if (excl_demands.size() + min_shared_units > all_timer_union.size())
            {
                const std::string &path = !excl_demands.empty() ? excl_demands.back()->unit_path : last_shared_path;
                setRootDiagnostic(path,
                                  "Timer: " + std::to_string(excl_demands.size() + min_shared_units) +
                                      " units needed, " + std::to_string(all_timer_union.size()) + " available",
                                  {}, {hw::ConflictKind::PoolExhausted, 0, hw::kNoPin, Peripheral::Timer, hw::kNoUnit});
                return false;
            }
        }
    }

    // 2. Distinct active pin supply vs demand.
    size_t active_pin_count = 0;
    std::set<uint8_t> eligible_pins;
    std::string overflow_pin_path;
    for (const auto &instance : domain.instances)
    {
        for (const auto &need : instance.pins)
        {
            const auto &pin = instance.fields.at(need.param_id);
            if (!activePin(pin)) { continue; }
            ++active_pin_count;
            overflow_pin_path = pin.path;
            if (!pin.automatic)
            {
                eligible_pins.insert(pin.value);
            }
            else
            {
                const auto var = std::ranges::find_if(vars, [&](const Variable &v) { return &v.field == &pin; });
                if (var != vars.end())
                {
                    eligible_pins.insert(var->domain.begin(), var->domain.end());
                }
            }
        }
    }
    if (active_pin_count > eligible_pins.size())
    {
        setRootDiagnostic(overflow_pin_path,
                          "GPIO: " + std::to_string(active_pin_count) + " pins needed, " +
                              std::to_string(eligible_pins.size()) + " available",
                          {}, {hw::ConflictKind::PoolExhausted, 0, hw::kNoPin, Peripheral::Gpio, hw::kNoUnit});
        return false;
    }
    return true;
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

bool Search::compatible(const Variable &var, uint8_t value) const
{
    const auto &instance = domain.instances[var.instance];
    if (var.role == Role::Pin)
    {
        // Reject pins already held by any other field.
        for (const auto &other_inst : domain.instances)
        {
            for (const auto &other_need : other_inst.pins)
            {
                const auto &other_pin = other_inst.fields.at(other_need.param_id);
                if (&other_pin != &var.field && other_pin.value == value) { return false; }
            }
        }
        if (mcu.gpio_matrix) { return true; }
        for (const auto &need : instance.pins)
        {
            if (need.unit_param_id == hw::kNoParamId || need.function == Fn::SpiCs) { continue; }
            const auto &pin = instance.fields.at(need.param_id);
            if (&pin != &var.field) { continue; }
            const auto &unit = instance.fields.at(need.unit_param_id);
            if (unit.value == hw::kNoUnit) { continue; }
            const auto kind = hw::defaultPeripheralFor(mcu, need.function);
            const auto *desc = hw::findPin(mcu, value);
            const auto *af = desc ? hw::findAltFunc(*desc, need.function, unit.value, kind) : nullptr;
            if (!af) { return false; }
            if (kind == Peripheral::Timer && af->channel != hw::kNoChannel)
            {
                // Channel uniqueness on this timer across both same-instance group members and other instances.
                for (size_t oi = 0; oi < domain.instances.size(); ++oi)
                {
                    const auto &other_inst = domain.instances[oi];
                    for (const auto &other_need : other_inst.pins)
                    {
                        if (other_need.unit_param_id == hw::kNoParamId || other_need.function == Fn::SpiCs) { continue; }
                        const auto &other_pin = other_inst.fields.at(other_need.param_id);
                        if (&other_pin == &var.field || other_pin.value == hw::kNoPin) { continue; }
                        if (other_inst.fields.at(other_need.unit_param_id).value != unit.value) { continue; }
                        if (hw::defaultPeripheralFor(mcu, other_need.function) != Peripheral::Timer) { continue; }
                        const auto *od = hw::findPin(mcu, other_pin.value);
                        const auto *oaf = od ? hw::findAltFunc(*od, other_need.function, unit.value, Peripheral::Timer) : nullptr;
                        if (oaf && oaf->channel == af->channel) { return false; }
                    }
                }
            }
        }
        return true;
    }

    if (var.role == Role::Unit)
    {
        const Peripheral kind = var.peripheral;
        uint16_t group_ch_mask = 0;
        bool this_exclusive = false;
        std::vector<const PlanningPinNeed *> my_needs;
        for (const auto &need : instance.pins)
        {
            if (need.unit_param_id != hw::kNoParamId && &instance.fields.at(need.unit_param_id) == &var.field)
            {
                if (!activePin(instance.fields.at(need.param_id))) { continue; }
                my_needs.push_back(&need);
                this_exclusive = this_exclusive || isClaimExclusive(mcu, kind, need.function);
                if (!mcu.gpio_matrix && need.function != Fn::SpiCs)
                {
                    const uint8_t p = instance.fields.at(need.param_id).value;
                    if (p != hw::kNoPin)
                    {
                        const auto *desc = hw::findPin(mcu, p);
                        const auto *af = desc ? hw::findAltFunc(*desc, need.function, value, kind) : nullptr;
                        if (!af) { return false; }
                        if (kind == Peripheral::Timer && af->channel < 16)
                        {
                            const uint16_t bit = static_cast<uint16_t>(1U << af->channel);
                            if ((group_ch_mask & bit) != 0) { return false; }
                            group_ch_mask |= bit;
                        }
                    }
                }
            }
        }
        for (const auto &d : demands)
        {
            if (d.peripheral != kind || d.unit_param_id == hw::kNoParamId) { continue; }
            const auto &other_inst = domain.instances[d.instance];
            const auto &other_unit = other_inst.fields.at(d.unit_param_id);
            if (&other_unit == &var.field || other_unit.value != value) { continue; }
            if (this_exclusive || d.exclusive) { return false; }
            if (!mcu.gpio_matrix && kind == Peripheral::Timer)
            {
                const uint32_t my_freq = my_needs.empty() ? 0 : (hw::usesFrequency(my_needs.front()->function) ? instance.frequency_hz : 0);
                if (my_freq != 0 && d.frequency_hz != 0 && my_freq != d.frequency_hz) { return false; }
                if (group_ch_mask != 0)
                {
                    for (const size_t pin_idx : d.pin_indices)
                    {
                        const auto &other_need = other_inst.pins[pin_idx];
                        const uint8_t op = other_inst.fields.at(other_need.param_id).value;
                        if (op == hw::kNoPin || other_need.function == Fn::SpiCs) { continue; }
                        const auto *od = hw::findPin(mcu, op);
                        const auto *oaf = od ? hw::findAltFunc(*od, other_need.function, value, Peripheral::Timer) : nullptr;
                        if (oaf && oaf->channel < 16 && (group_ch_mask & (1U << oaf->channel)) != 0) { return false; }
                    }
                }
            }
        }
        return true;
    }

    // Role::FrequencyUnit
    const Peripheral kind = var.peripheral;
    uint32_t my_freq = 0;
    for (const auto &need : instance.pins)
    {
        if (need.sub_unit_param_id != hw::kNoParamId && &instance.fields.at(need.sub_unit_param_id) == &var.field &&
            activePin(instance.fields.at(need.param_id)) && hw::usesFrequency(need.function))
        {
            my_freq = instance.frequency_hz;
            break;
        }
    }
    if (my_freq == 0) { return true; }
    for (const auto &d : demands)
    {
        if (d.peripheral != kind || d.sub_unit_param_id == hw::kNoParamId || d.frequency_hz == 0) { continue; }
        const auto &other_sub = domain.instances[d.instance].fields.at(d.sub_unit_param_id);
        if (&other_sub != &var.field && other_sub.value == value && d.frequency_hz != my_freq) { return false; }
    }
    return true;
}

bool Search::completesClaim(const Variable &var) const
{
    const auto &instance = domain.instances[var.instance];
    for (const auto &need : instance.pins)
    {
        const auto &pin = instance.fields.at(need.param_id);
        if (!activePin(pin)) { continue; }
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

bool Search::dynamicBoundsOk(const std::vector<std::vector<uint8_t>> &valid_choices) const
{
    // Exclusive peripheral unit counting per peripheral across unassigned coupled Role::Unit vars.
    std::map<Peripheral, size_t> rem_excl;
    std::map<Peripheral, std::set<uint8_t>> excl_unions;
    std::set<uint8_t> free_ledc_sub_units;
    std::set<uint8_t> used_ledc_sub_units;
    std::set<uint32_t> covered_ledc_freqs;
    std::set<uint32_t> uncovered_ledc_freqs;

    std::set<uint8_t> used_timers;
    std::set<uint8_t> fixed_shared_timer_units;
    std::set<uint32_t> covered_pwm_freqs;
    std::set<uint32_t> uncovered_pwm_freqs;
    bool has_zero_freq_auto_pwm = false;
    std::set<uint8_t> free_timer_union;

    for (const auto &d : demands)
    {
        const auto &inst = domain.instances[d.instance];
        if (mcu.gpio_matrix && d.peripheral == Peripheral::Ledc && d.sub_unit_param_id != hw::kNoParamId)
        {
            const uint8_t su = inst.fields.at(d.sub_unit_param_id).value;
            if (su != hw::kNoUnit)
            {
                used_ledc_sub_units.insert(su);
                if (d.frequency_hz != 0) { covered_ledc_freqs.insert(d.frequency_hz); }
            }
            else if (d.frequency_hz != 0)
            {
                uncovered_ledc_freqs.insert(d.frequency_hz);
            }
        }
        if (!mcu.gpio_matrix && d.peripheral == Peripheral::Timer && d.unit_param_id != hw::kNoParamId)
        {
            const uint8_t u = inst.fields.at(d.unit_param_id).value;
            if (u != hw::kNoUnit)
            {
                used_timers.insert(u);
                if (!d.exclusive)
                {
                    fixed_shared_timer_units.insert(u);
                    if (d.frequency_hz != 0) { covered_pwm_freqs.insert(d.frequency_hz); }
                }
            }
            else if (!d.exclusive)
            {
                if (d.frequency_hz != 0) { uncovered_pwm_freqs.insert(d.frequency_hz); }
                else { has_zero_freq_auto_pwm = true; }
            }
        }
    }

    for (size_t idx = 0; idx < coupled.size(); ++idx)
    {
        const auto *var = coupled[idx];
        if (!unassigned(var->field)) { continue; }
        if (var->role == Role::FrequencyUnit && var->peripheral == Peripheral::Ledc)
        {
            for (const uint8_t c : valid_choices[idx])
            {
                if (!used_ledc_sub_units.contains(c)) { free_ledc_sub_units.insert(c); }
            }
        }
        if (var->role != Role::Unit) { continue; }
        const auto &inst = domain.instances[var->instance];
        bool is_excl = false;
        for (const auto &need : inst.pins)
        {
            if (need.unit_param_id != hw::kNoParamId && &inst.fields.at(need.unit_param_id) == &var->field &&
                activePin(inst.fields.at(need.param_id)))
            {
                is_excl = is_excl || isClaimExclusive(mcu, var->peripheral, need.function);
            }
        }
        if (is_excl)
        {
            ++rem_excl[var->peripheral];
            auto &u = excl_unions[var->peripheral];
            u.insert(valid_choices[idx].begin(), valid_choices[idx].end());
        }
        if (!mcu.gpio_matrix && var->peripheral == Peripheral::Timer)
        {
            for (const uint8_t c : valid_choices[idx])
            {
                if (!used_timers.contains(c)) { free_timer_union.insert(c); }
            }
        }
    }

    for (const auto &[kind, count] : rem_excl)
    {
        if (count > excl_unions[kind].size()) { return false; }
    }
    if (!uncovered_ledc_freqs.empty())
    {
        size_t need = 0;
        for (const uint32_t hz : uncovered_ledc_freqs)
        {
            if (!covered_ledc_freqs.contains(hz)) { ++need; }
        }
        if (need > free_ledc_sub_units.size()) { return false; }
    }
    if (!mcu.gpio_matrix)
    {
        size_t need_pwm = 0;
        for (const uint32_t hz : uncovered_pwm_freqs)
        {
            if (!covered_pwm_freqs.contains(hz)) { ++need_pwm; }
        }
        if (has_zero_freq_auto_pwm && fixed_shared_timer_units.empty() && need_pwm == 0) { need_pwm = 1; }
        const size_t rem_timer_excl = rem_excl.contains(Peripheral::Timer) ? rem_excl.at(Peripheral::Timer) : 0;
        if (rem_timer_excl + need_pwm > free_timer_union.size()) { return false; }
    }
    return true;
}

std::vector<uint8_t> Search::filterSymmetricChoices(
    const Variable &next, const std::vector<uint8_t> &possible,
    const std::vector<std::vector<uint8_t>> &valid_choices) const
{
    if (!mcu.gpio_matrix || (next.role != Role::Unit && next.role != Role::FrequencyUnit) || possible.size() <= 1)
    {
        return possible;
    }

    const Peripheral kind = next.peripheral;
    std::set<uint8_t> non_symmetric;
    for (const auto &d : demands)
    {
        if (d.peripheral != kind) { continue; }
        const uint16_t pid = next.role == Role::Unit ? d.unit_param_id : d.sub_unit_param_id;
        if (pid != hw::kNoParamId)
        {
            const uint8_t v = domain.instances[d.instance].fields.at(pid).value;
            if (v != hw::kNoUnit) { non_symmetric.insert(v); }
        }
    }
    std::vector<size_t> peer_indices;
    for (size_t i = 0; i < coupled.size(); ++i)
    {
        const auto *v = coupled[i];
        if (v == &next || !unassigned(v->field) || v->role != next.role || v->peripheral != kind) { continue; }
        peer_indices.push_back(i);
        if (v->field.preferred) { non_symmetric.insert(*v->field.preferred); }
    }
    if (next.field.preferred) { non_symmetric.insert(*next.field.preferred); }

    std::vector<uint8_t> out;
    std::set<std::pair<uint8_t, std::vector<bool>>> seen_signatures;
    for (const uint8_t u : possible)
    {
        if (non_symmetric.contains(u))
        {
            out.push_back(u);
            continue;
        }
        const uint8_t cap = next.role == Role::Unit ? spiCsLimit(mcu, kind, u) : 0;
        std::vector<bool> mask;
        mask.reserve(peer_indices.size());
        for (const size_t pi : peer_indices)
        {
            mask.push_back(std::ranges::contains(valid_choices[pi], u));
        }
        if (seen_signatures.emplace(cap, std::move(mask)).second)
        {
            out.push_back(u);
        }
    }
    return out;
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
} // namespace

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
    if (domain.instances.size() > hw::kMaxInstances ||
        std::ranges::any_of(domain.instances, [](const auto &entry) { return entry.pins.size() > hw::kMaxPinsPerInstance; }))
    {
        return {AllocationStatus::Infeasible, AllocationDiagnostic{domain.node, "instances",
                "layout exceeds the resource checker's capacity", {}, {hw::ConflictKind::TooManyClaims},
                AllocationDiagnosticSeverity::Error}};
    }
    return Search(domain, budget).solve();
}
} // namespace drivelink::detail
