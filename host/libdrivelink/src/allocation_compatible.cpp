#include "allocation_search.hpp"

#include <algorithm>
#include <set>

// Which values of a field go with the values that the others have so far.
namespace drivelink::detail::allocation
{
bool Search::compatible(const Variable &var, uint8_t value) const
{
    switch (var.role)
    {
        case Role::Pin: return pinCompatible(var, value);
        case Role::Unit: return unitCompatible(var, value);
        case Role::FrequencyUnit: return frequencyUnitCompatible(var, value);
    }
    return false;
}

bool Search::pinCompatible(const Variable &var, uint8_t pin) const
{
    // Reject pins already held by any other field.
    for (const auto &other_inst : domain.instances)
    {
        for (const auto &other_need : other_inst.pins)
        {
            const auto &other_pin = other_inst.fields.at(other_need.param_id);
            if (&other_pin != &var.field && other_pin.value == pin) { return false; }
        }
    }
    if (mcu.gpio_matrix) { return true; }
    const auto &instance = domain.instances[var.instance];
    return std::ranges::all_of(instance.pins, [&](const PlanningPinNeed &need) {
        return need.unit_param_id == hw::kNoParamId || need.function == Fn::SpiCs ||
               &instance.fields.at(need.param_id) != &var.field || pinServesUnit(var.field, pin, instance, need);
    });
}

// Whether the pin reaches the unit that its need has so far, on a channel of its own.
bool Search::pinServesUnit(const AllocationField &field, uint8_t pin, const AllocationInstance &instance,
                           const PlanningPinNeed &need) const
{
    const auto &unit = instance.fields.at(need.unit_param_id);
    if (unit.value == hw::kNoUnit) { return true; }
    const auto kind = hw::defaultPeripheralFor(mcu, need.function);
    const auto *desc = hw::findPin(mcu, pin);
    const auto *af = desc ? hw::findAltFunc(*desc, need.function, unit.value, kind) : nullptr;
    if (!af) { return false; }
    return kind != Peripheral::Timer || af->channel == hw::kNoChannel || !channelTaken(field, unit.value, af->channel);
}

// Channel uniqueness on this timer across both same-instance group members and other instances.
bool Search::channelTaken(const AllocationField &field, uint8_t unit, uint8_t channel) const
{
    for (const auto &other_inst : domain.instances)
    {
        for (const auto &other_need : other_inst.pins)
        {
            if (other_need.unit_param_id == hw::kNoParamId || other_need.function == Fn::SpiCs) { continue; }
            const auto &other_pin = other_inst.fields.at(other_need.param_id);
            if (&other_pin == &field || other_pin.value == hw::kNoPin) { continue; }
            if (other_inst.fields.at(other_need.unit_param_id).value != unit) { continue; }
            if (hw::defaultPeripheralFor(mcu, other_need.function) != Peripheral::Timer) { continue; }
            const auto *od = hw::findPin(mcu, other_pin.value);
            const auto *oaf = od ? hw::findAltFunc(*od, other_need.function, unit, Peripheral::Timer) : nullptr;
            if (oaf && oaf->channel == channel) { return true; }
        }
    }
    return false;
}

// What the active pins of a unit field ask of the unit.
struct Search::UnitClaims
{
    uint16_t channels = 0; // the timer channels of the pins chosen so far
    bool exclusive = false;
    const PlanningPinNeed *first = nullptr;
};

// False when the need's pin can't reach the unit, or only on a channel already claimed.
bool Search::addUnitClaim(const AllocationInstance &instance, const PlanningPinNeed &need, Peripheral kind, uint8_t unit,
                          UnitClaims &claims) const
{
    if (!claims.first) { claims.first = &need; }
    claims.exclusive = claims.exclusive || isClaimExclusive(mcu, kind, need.function);
    if (mcu.gpio_matrix || need.function == Fn::SpiCs) { return true; }
    const uint8_t p = instance.fields.at(need.param_id).value;
    if (p == hw::kNoPin) { return true; }
    const auto *desc = hw::findPin(mcu, p);
    const auto *af = desc ? hw::findAltFunc(*desc, need.function, unit, kind) : nullptr;
    if (!af) { return false; }
    if (kind == Peripheral::Timer && af->channel < 16)
    {
        const uint16_t bit = static_cast<uint16_t>(1U << af->channel);
        if ((claims.channels & bit) != 0) { return false; }
        claims.channels |= bit;
    }
    return true;
}

bool Search::unitCompatible(const Variable &var, uint8_t unit) const
{
    const auto &instance = domain.instances[var.instance];
    const Peripheral kind = var.peripheral;
    UnitClaims claims;
    for (const auto &need : instance.pins)
    {
        if (need.unit_param_id == hw::kNoParamId || &instance.fields.at(need.unit_param_id) != &var.field ||
            !activePin(instance.fields.at(need.param_id)))
        {
            continue;
        }
        if (!addUnitClaim(instance, need, kind, unit, claims)) { return false; }
    }
    const uint32_t my_freq = claims.first && hw::usesFrequency(claims.first->function) ? instance.frequency_hz : 0;
    for (const auto &d : demands)
    {
        if (d.peripheral != kind || d.unit_param_id == hw::kNoParamId) { continue; }
        const auto &other_unit = domain.instances[d.instance].fields.at(d.unit_param_id);
        if (&other_unit == &var.field || other_unit.value != unit) { continue; }
        if (claims.exclusive || d.exclusive) { return false; }
        if (!mcu.gpio_matrix && kind == Peripheral::Timer && !sharesTimer(d, unit, my_freq, claims.channels))
        {
            return false;
        }
    }
    return true;
}

// Whether a demand on this timer leaves it to one more at the frequency and on the channels.
bool Search::sharesTimer(const Demand &d, uint8_t unit, uint32_t frequency_hz, uint16_t channels) const
{
    if (frequency_hz != 0 && d.frequency_hz != 0 && frequency_hz != d.frequency_hz) { return false; }
    if (channels == 0) { return true; }
    const auto &other_inst = domain.instances[d.instance];
    for (const size_t pin_idx : d.pin_indices)
    {
        const auto &other_need = other_inst.pins[pin_idx];
        const uint8_t op = other_inst.fields.at(other_need.param_id).value;
        if (op == hw::kNoPin || other_need.function == Fn::SpiCs) { continue; }
        const auto *od = hw::findPin(mcu, op);
        const auto *oaf = od ? hw::findAltFunc(*od, other_need.function, unit, Peripheral::Timer) : nullptr;
        if (oaf && oaf->channel < 16 && (channels & (1U << oaf->channel)) != 0) { return false; }
    }
    return true;
}

bool Search::frequencyUnitCompatible(const Variable &var, uint8_t unit) const
{
    const auto &instance = domain.instances[var.instance];
    const Peripheral kind = var.peripheral;
    const bool uses_frequency = std::ranges::any_of(instance.pins, [&](const PlanningPinNeed &need) {
        return need.sub_unit_param_id != hw::kNoParamId && &instance.fields.at(need.sub_unit_param_id) == &var.field &&
               activePin(instance.fields.at(need.param_id)) && hw::usesFrequency(need.function);
    });
    const uint32_t my_freq = uses_frequency ? instance.frequency_hz : 0;
    if (my_freq == 0) { return true; }
    for (const auto &d : demands)
    {
        if (d.peripheral != kind || d.sub_unit_param_id == hw::kNoParamId || d.frequency_hz == 0) { continue; }
        const auto &other_sub = domain.instances[d.instance].fields.at(d.sub_unit_param_id);
        if (&other_sub != &var.field && other_sub.value == unit && d.frequency_hz != my_freq) { return false; }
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

} // namespace drivelink::detail::allocation
