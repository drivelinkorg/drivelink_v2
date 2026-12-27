#include "allocation_search.hpp"

#include <algorithm>
#include <map>
#include <tuple>

// What the fixed fields already use, and which pins and units each automatic field may get.
namespace drivelink::detail::allocation
{
namespace
{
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
} // namespace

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

// The units that fixed fields ask for so far, and the frequency each one runs at.
struct Search::FixedUnits
{
    struct Use
    {
        size_t instance;
        bool exclusive;
        std::string path;
    };
    std::map<std::pair<Peripheral, uint8_t>, Use> units;
    std::map<std::pair<Peripheral, uint8_t>, std::pair<uint32_t, std::string>> frequencies;
};

bool Search::validateFixedFields()
{
    if (!validateFixedPins()) { return false; }
    FixedUnits used;
    for (const auto &d : demands)
    {
        if (!validateFixedUnit(d, used) || !validateFixedFrequencyUnit(d, used)) { return false; }
    }
    return true;
}

bool Search::validateFixedPins()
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
    return true;
}

bool Search::failUnit(const std::string &path, hw::ConflictKind kind, Peripheral peripheral, uint8_t unit,
                      std::string competing, uint8_t other_inst)
{
    setRootDiagnostic(path, std::string(conflictMessage(kind)), std::move(competing),
                      {kind, 0, hw::kNoPin, peripheral, unit, other_inst});
    return false;
}

// A fixed unit runs at one frequency: false when another fixed field asked
// for a different one.
bool Search::claimFrequency(const std::string &path, Peripheral peripheral, uint8_t unit, uint32_t frequency_hz,
                            FixedUnits &used)
{
    const auto key = std::pair{peripheral, unit};
    const auto it = used.frequencies.find(key);
    if (it != used.frequencies.end() && it->second.first != frequency_hz)
    {
        return failUnit(path, hw::ConflictKind::FrequencyConflict, peripheral, unit, it->second.second);
    }
    used.frequencies.try_emplace(key, frequency_hz, path);
    return true;
}

bool Search::validateFixedUnit(const Demand &d, FixedUnits &used)
{
    if (d.unit_param_id == hw::kNoParamId) { return true; }
    const auto &unit = domain.instances[d.instance].fields.at(d.unit_param_id);
    if (unit.automatic) { return true; }
    const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, d.peripheral) : nullptr;
    if (unit.value == hw::kNoUnit)
    {
        return failUnit(unit.path, hw::ConflictKind::UnitRequired, d.peripheral, hw::kNoUnit);
    }
    if (isBoardReservedUnit(domain.board, d.peripheral, unit.value) ||
        (pool && (unit.value < pool->first_unit || unit.value >= pool->first_unit + pool->unit_count)))
    {
        return failUnit(unit.path, hw::ConflictKind::InvalidUnit, d.peripheral, unit.value);
    }
    if (const uint8_t limit = spiCsLimit(mcu, d.peripheral, unit.value); limit > 0 && d.cs_count > limit)
    {
        return failUnit(unit.path, hw::ConflictKind::CsLimit, d.peripheral, unit.value);
    }
    const auto [uit, uinserted] =
        used.units.try_emplace(std::pair{d.peripheral, unit.value}, FixedUnits::Use{d.instance, d.exclusive, unit.path});
    if (!uinserted && (d.exclusive || uit->second.exclusive))
    {
        return failUnit(unit.path, hw::ConflictKind::UnitBusy, d.peripheral, unit.value, uit->second.path,
                        static_cast<uint8_t>(uit->second.instance));
    }
    if (!mcu.gpio_matrix && d.peripheral == Peripheral::Timer && !d.exclusive && d.frequency_hz != 0)
    {
        return claimFrequency(unit.path, Peripheral::Timer, unit.value, d.frequency_hz, used);
    }
    return true;
}

bool Search::validateFixedFrequencyUnit(const Demand &d, FixedUnits &used)
{
    if (!mcu.gpio_matrix || d.peripheral != Peripheral::Ledc || d.sub_unit_param_id == hw::kNoParamId) { return true; }
    const auto &sub = domain.instances[d.instance].fields.at(d.sub_unit_param_id);
    if (sub.automatic) { return true; }
    const auto *pool = hw::findPool(mcu, d.peripheral);
    if (!pool || pool->freq_unit_count == 0)
    {
        return sub.value == hw::kNoUnit ||
               failUnit(sub.path, hw::ConflictKind::InvalidUnit, d.peripheral, sub.value);
    }
    if (sub.value == hw::kNoUnit)
    {
        return failUnit(sub.path, hw::ConflictKind::UnitRequired, d.peripheral, hw::kNoUnit);
    }
    if (sub.value < pool->freq_first_unit || sub.value >= pool->freq_first_unit + pool->freq_unit_count)
    {
        return failUnit(sub.path, hw::ConflictKind::InvalidUnit, d.peripheral, sub.value);
    }
    return d.frequency_hz == 0 || claimFrequency(sub.path, d.peripheral, sub.value, d.frequency_hz, used);
}

std::vector<uint8_t> Search::candidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out)
{
    const auto &field = instance.fields.at(id);
    auto out = role == Role::Pin ? pinCandidates(instance, id, kind_out) : unitCandidates(instance, id, role, kind_out);
    std::ranges::sort(out, [&](uint8_t lhs, uint8_t rhs) {
        const auto order = [&](uint8_t value) {
            return std::tuple{field.preferred != value, role == Role::Pin ? pinPenalty(domain.board, value) : 0, value};
        };
        return order(lhs) < order(rhs);
    });
    return out;
}

std::vector<uint8_t> Search::pinCandidates(const AllocationInstance &instance, uint16_t id, Peripheral &kind_out)
{
    const auto &field = instance.fields.at(id);
    std::vector<uint8_t> out;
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
    return out;
}

// The units or, for Role::FrequencyUnit, the frequency units that a field may name.
std::vector<uint8_t> Search::unitCandidates(const AllocationInstance &instance, uint16_t id, Role role, Peripheral &kind_out)
{
    const auto &field = instance.fields.at(id);
    std::vector<uint8_t> out;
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
    else if (role == Role::Unit && !mcu.gpio_matrix) { out = alternateFunctionUnits(instance, id, kind); }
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
    return out;
}

// Without a GPIO matrix, the units that some pin reaches for each of the field's needs.
std::vector<uint8_t> Search::alternateFunctionUnits(const AllocationInstance &instance, uint16_t id, Peripheral kind)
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
    std::vector<uint8_t> out;
    for (unsigned unit = 0; unit < hw::kNoUnit; ++unit)
    {
        const auto unit_val = static_cast<uint8_t>(unit);
        if (units.contains(unit_val) && unitServesPins(instance, id, unit_val, kind)) { out.push_back(unit_val); }
    }
    return out;
}

bool Search::unitServesPins(const AllocationInstance &instance, uint16_t id, uint8_t unit, Peripheral kind) const
{
    return std::ranges::all_of(instance.pins, [&](const PlanningPinNeed &need) {
        if (need.unit_param_id != id) { return true; }
        const auto &pin_field = instance.fields.at(need.param_id);
        if (!activePin(pin_field) || need.function == Fn::SpiCs) { return true; }
        if (!pin_field.automatic)
        {
            const auto *desc = hw::findPin(mcu, pin_field.value);
            return desc && hw::findAltFunc(*desc, need.function, unit, kind);
        }
        return std::ranges::any_of(mcu.pins, [&](const hw::PinDesc &p) {
            return pinAllowedForNeed(domain.board, mcu, pin_field, need, p, domain.reserved, domain.closed_groups) &&
                   hw::findAltFunc(p, need.function, unit, kind) != nullptr;
        });
    });
}
} // namespace drivelink::detail::allocation
