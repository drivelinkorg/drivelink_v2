#include "allocation_search.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>

// Counts of units, clocks and pins that show early that a layout has no solution.
namespace drivelink::detail::allocation
{
namespace
{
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

// The frequencies that no fixed or assigned unit runs at yet.
size_t uncoveredFrequencies(const std::set<uint32_t> &wanted, const std::set<uint32_t> &covered)
{
    return static_cast<size_t>(std::ranges::count_if(wanted, [&](uint32_t hz) { return !covered.contains(hz); }));
}
} // namespace

// The demands of one peripheral that need a unit of their own.
struct Search::ExclusiveUse
{
    std::vector<const Demand *> demands;
    std::vector<std::vector<uint8_t>> options; // of each demand
    std::set<uint8_t> units;                   // all of them together
};

// The units that can run at the frequencies that demands share.
struct Search::ClockUse
{
    std::set<uint8_t> units;
    std::set<uint8_t> fixed_units;
    std::set<uint32_t> covered_freqs;
    std::set<uint32_t> all_freqs;
    std::string last_path;

    void add(const Demand &d, const AllocationField &field, const std::string &path, const std::vector<uint8_t> &choices)
    {
        last_path = path;
        if (!field.automatic)
        {
            fixed_units.insert(field.value);
            units.insert(field.value);
            if (d.frequency_hz != 0) { covered_freqs.insert(d.frequency_hz); }
        }
        else { units.insert(choices.begin(), choices.end()); }
        if (d.frequency_hz != 0) { all_freqs.insert(d.frequency_hz); }
    }
};

// Candidate unit domain for a Demand's unit or sub_unit field.
std::vector<uint8_t> Search::fieldOptions(const AllocationField &field) const
{
    if (!field.automatic)
    {
        return field.value == hw::kNoUnit ? std::vector<uint8_t>{} : std::vector<uint8_t>{field.value};
    }
    const auto var = std::ranges::find_if(vars, [&](const Variable &v) { return &v.field == &field; });
    return var != vars.end() ? var->domain : std::vector<uint8_t>{};
}

bool Search::checkRootBounds()
{
    std::set<Peripheral> peripherals;
    for (const auto &d : demands) { peripherals.insert(d.peripheral); }
    for (const Peripheral kind : peripherals)
    {
        if (!checkPeripheralBounds(kind)) { return false; }
    }
    return pinsFit();
}

// Per-peripheral unit, SPI CS, and frequency counting bounds.
bool Search::checkPeripheralBounds(Peripheral kind)
{
    const auto unit_word = [&](bool plural) {
        if (kind == Peripheral::Ledc) { return plural ? "channels" : "channel"; }
        return plural ? "units" : "unit";
    };
    ExclusiveUse exclusive;
    for (const auto &d : demands)
    {
        if (d.peripheral != kind || !d.exclusive) { continue; }
        auto opts = d.unit_param_id == hw::kNoParamId
                        ? std::vector<uint8_t>{}
                        : fieldOptions(domain.instances[d.instance].fields.at(d.unit_param_id));
        exclusive.units.insert(opts.begin(), opts.end());
        exclusive.demands.push_back(&d);
        exclusive.options.push_back(std::move(opts));
    }

    // SPI CS Hall check against all non-reserved pool units first so CS-limited
    // exhaustion reports CsLimit rather than generic PoolExhausted.
    const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, kind) : nullptr;
    if (pool && !pool->unit_cs_limits.empty() && !exclusive.demands.empty() && !chipSelectsFit(kind, *pool, exclusive))
    {
        return false;
    }
    if (exclusive.demands.size() > exclusive.units.size() || !canMatchDistinct(exclusive.options))
    {
        const auto *culprit = exclusive.demands.back();
        std::string msg = peripheralName(kind) + ": " + std::to_string(exclusive.demands.size()) + " " +
                          (kind == Peripheral::Timer ? "exclusive units" : unit_word(exclusive.demands.size() != 1)) +
                          " needed, " + std::to_string(exclusive.units.size()) + " available";
        setRootDiagnostic(culprit->unit_path, std::move(msg), {},
                          {hw::ConflictKind::PoolExhausted, 0, hw::kNoPin, kind, hw::kNoUnit});
        return false;
    }
    if (pool && pool->freq_unit_count > 0 && !frequencyUnitsFit(kind)) { return false; }
    return mcu.gpio_matrix || kind != Peripheral::Timer || sharedTimersFit(exclusive);
}

bool Search::chipSelectsFit(Peripheral kind, const hw::PeripheralPool &pool, const ExclusiveUse &exclusive)
{
    std::vector<std::pair<size_t, std::string>> cs_demands;
    for (const auto *d : exclusive.demands)
    {
        cs_demands.emplace_back(d->cs_count, d->unit_path);
    }
    std::vector<size_t> capacities;
    for (unsigned n = pool.first_unit; n < pool.first_unit + pool.unit_count && n < hw::kNoUnit; ++n)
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
    return true;
}

// GPIO-matrix shared frequency sub-units (e.g. LEDC timers).
bool Search::frequencyUnitsFit(Peripheral kind)
{
    ClockUse clocks;
    for (const auto &d : demands)
    {
        if (d.peripheral != kind || d.sub_unit_param_id == hw::kNoParamId) { continue; }
        const auto &sub = domain.instances[d.instance].fields.at(d.sub_unit_param_id);
        clocks.add(d, sub, d.sub_unit_path, fieldOptions(sub));
    }
    const size_t min_timers_needed =
        clocks.fixed_units.size() + uncoveredFrequencies(clocks.all_freqs, clocks.covered_freqs);
    if (min_timers_needed > clocks.units.size())
    {
        setRootDiagnostic(clocks.last_path,
                          peripheralName(kind) + ": " + std::to_string(clocks.all_freqs.size()) +
                              " distinct frequencies needed, " + std::to_string(clocks.units.size()) +
                              " timers available",
                          {}, {hw::ConflictKind::FrequencyConflict, 0, hw::kNoPin, kind, hw::kNoUnit});
        return false;
    }
    return true;
}

// Fixed-AF shared timers: distinct PWM frequencies + exclusive timers cannot exceed Timer union.
bool Search::sharedTimersFit(const ExclusiveUse &exclusive)
{
    ClockUse clocks;
    bool has_zero_freq_auto = false;
    for (const auto &d : demands)
    {
        if (d.peripheral != Peripheral::Timer || d.exclusive) { continue; }
        const auto &uf = domain.instances[d.instance].fields.at(d.unit_param_id);
        clocks.add(d, uf, d.unit_path, fieldOptions(uf));
        if (uf.automatic && d.frequency_hz == 0) { has_zero_freq_auto = true; }
    }
    size_t uncovered_pwm = uncoveredFrequencies(clocks.all_freqs, clocks.covered_freqs);
    if (has_zero_freq_auto && clocks.fixed_units.empty() && uncovered_pwm == 0)
    {
        uncovered_pwm = 1;
    }
    const size_t min_shared_units = clocks.fixed_units.size() + uncovered_pwm;
    if (min_shared_units > clocks.units.size())
    {
        setRootDiagnostic(clocks.last_path,
                          "Timer: " + std::to_string(clocks.all_freqs.size()) + " distinct frequencies needed, " +
                              std::to_string(clocks.units.size()) + " timers available",
                          {}, {hw::ConflictKind::FrequencyConflict, 0, hw::kNoPin, Peripheral::Timer, hw::kNoUnit});
        return false;
    }
    std::set<uint8_t> all_timer_union = exclusive.units;
    all_timer_union.insert(clocks.units.begin(), clocks.units.end());
    if (exclusive.demands.size() + min_shared_units > all_timer_union.size())
    {
        const std::string &path = !exclusive.demands.empty() ? exclusive.demands.back()->unit_path : clocks.last_path;
        setRootDiagnostic(path,
                          "Timer: " + std::to_string(exclusive.demands.size() + min_shared_units) +
                              " units needed, " + std::to_string(all_timer_union.size()) + " available",
                          {}, {hw::ConflictKind::PoolExhausted, 0, hw::kNoPin, Peripheral::Timer, hw::kNoUnit});
        return false;
    }
    return true;
}

// Distinct active pin supply vs demand.
bool Search::pinsFit()
{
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
                continue;
            }
            const auto var = std::ranges::find_if(vars, [&](const Variable &v) { return &v.field == &pin; });
            if (var != vars.end()) { eligible_pins.insert(var->domain.begin(), var->domain.end()); }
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

// What is assigned at a step of the search, and what the open fields can still get.
struct Search::OpenChoices
{
    struct Clocks
    {
        std::set<uint8_t> used;
        std::set<uint8_t> free;
        std::set<uint32_t> covered_freqs;
        std::set<uint32_t> uncovered_freqs;
    };
    Clocks ledc;
    Clocks timers;
    bool has_shared_timer = false; // an assigned one
    bool has_zero_freq_auto_pwm = false;
    // Exclusive peripheral unit counting per peripheral across unassigned coupled Role::Unit vars.
    std::map<Peripheral, size_t> exclusive_count;
    std::map<Peripheral, std::set<uint8_t>> exclusive_units;
};

void Search::addAssigned(const Demand &d, OpenChoices &open) const
{
    const auto &inst = domain.instances[d.instance];
    if (mcu.gpio_matrix && d.peripheral == Peripheral::Ledc && d.sub_unit_param_id != hw::kNoParamId)
    {
        const uint8_t su = inst.fields.at(d.sub_unit_param_id).value;
        if (su != hw::kNoUnit) { open.ledc.used.insert(su); }
        if (d.frequency_hz != 0)
        {
            (su != hw::kNoUnit ? open.ledc.covered_freqs : open.ledc.uncovered_freqs).insert(d.frequency_hz);
        }
    }
    if (!mcu.gpio_matrix && d.peripheral == Peripheral::Timer && d.unit_param_id != hw::kNoParamId)
    {
        const uint8_t u = inst.fields.at(d.unit_param_id).value;
        if (u != hw::kNoUnit) { open.timers.used.insert(u); }
        if (d.exclusive) { return; }
        if (u != hw::kNoUnit) { open.has_shared_timer = true; }
        if (d.frequency_hz != 0)
        {
            (u != hw::kNoUnit ? open.timers.covered_freqs : open.timers.uncovered_freqs).insert(d.frequency_hz);
        }
        else if (u == hw::kNoUnit) { open.has_zero_freq_auto_pwm = true; }
    }
}

bool Search::claimsExclusively(const Variable &var) const
{
    const auto &inst = domain.instances[var.instance];
    return std::ranges::any_of(inst.pins, [&](const PlanningPinNeed &need) {
        return need.unit_param_id != hw::kNoParamId && &inst.fields.at(need.unit_param_id) == &var.field &&
               activePin(inst.fields.at(need.param_id)) && isClaimExclusive(mcu, var.peripheral, need.function);
    });
}

void Search::addChoices(const Variable &var, const std::vector<uint8_t> &choices, OpenChoices &open) const
{
    const auto addFree = [&](OpenChoices::Clocks &clocks) {
        for (const uint8_t c : choices)
        {
            if (!clocks.used.contains(c)) { clocks.free.insert(c); }
        }
    };
    if (var.role == Role::FrequencyUnit && var.peripheral == Peripheral::Ledc) { addFree(open.ledc); }
    if (var.role != Role::Unit) { return; }
    if (claimsExclusively(var))
    {
        ++open.exclusive_count[var.peripheral];
        open.exclusive_units[var.peripheral].insert(choices.begin(), choices.end());
    }
    if (!mcu.gpio_matrix && var.peripheral == Peripheral::Timer) { addFree(open.timers); }
}

bool Search::dynamicBoundsOk(const std::vector<std::vector<uint8_t>> &valid_choices) const
{
    OpenChoices open;
    for (const auto &d : demands) { addAssigned(d, open); }
    for (size_t idx = 0; idx < coupled.size(); ++idx)
    {
        if (unassigned(coupled[idx]->field)) { addChoices(*coupled[idx], valid_choices[idx], open); }
    }

    for (const auto &[kind, count] : open.exclusive_count)
    {
        if (count > open.exclusive_units[kind].size()) { return false; }
    }
    if (uncoveredFrequencies(open.ledc.uncovered_freqs, open.ledc.covered_freqs) > open.ledc.free.size()) { return false; }
    if (mcu.gpio_matrix) { return true; }
    size_t need_pwm = uncoveredFrequencies(open.timers.uncovered_freqs, open.timers.covered_freqs);
    if (open.has_zero_freq_auto_pwm && !open.has_shared_timer && need_pwm == 0) { need_pwm = 1; }
    const auto exclusive_timers = open.exclusive_count.find(Peripheral::Timer);
    const size_t rem_timer_excl = exclusive_timers != open.exclusive_count.end() ? exclusive_timers->second : 0;
    return rem_timer_excl + need_pwm <= open.timers.free.size();
}
} // namespace drivelink::detail::allocation
