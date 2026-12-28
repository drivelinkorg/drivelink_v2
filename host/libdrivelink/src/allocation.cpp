#include "allocation_solver.hpp"
#include "config_internal.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_system.hpp"

#include <algorithm>
#include <set>

namespace drivelink
{
namespace
{
namespace hw = hwcaps;
namespace defs = protocol::defs;
using namespace detail;

template<class Map, class Key>
const typename Map::mapped_type *lookup(const Map &map, const Key &key)
{
    const auto it = map.find(key);
    return it == map.end() ? nullptr : &it->second;
}

bool automatic(const ConfigValue *value)
{
    const auto *text = value ? std::get_if<std::string>(&value->value) : nullptr;
    return text && *text == "auto";
}

std::string paramPath(std::string_view label, std::string_view param)
{
    return "instances." + std::string(label) + ".params." + std::string(param);
}

const PlanningType *planningType(const PlanningCatalogue &catalogue, std::string_view name)
{
    const auto it = std::ranges::find_if(catalogue.types, [name](const auto &entry) {
        return entry.second.config.descriptor.name == name;
    });
    return it == catalogue.types.end() ? nullptr : &it->second;
}

std::expected<DeviceConfig, ConfigIssues> factoryBaseline(const hw::Board &board, DeviceSnapshot metadata)
{
    for (const auto &entry : board.default_layout)
    {
        const auto *type = lookup(metadata.types, entry.type_id);
        if (!type)
        {
            return std::unexpected(ConfigIssues{{"planning.board", "catalogue is missing a factory layout type"}});
        }
        ModelInstance instance;
        instance.instance = {entry.type_id, entry.instance, entry.loop, 0, entry.label};
        for (const auto &[id, item] : type->items)
        {
            if (item.descriptor.kind != ItemKind::Param) { continue; }
            const auto param = std::ranges::find(entry.params, id, &hw::DefaultParam::id);
            const auto bits = param == entry.params.end() ? item.descriptor.default_bits : param->value;
            instance.params.emplace(id, decodeValue(item.descriptor.value_type, bits));
        }
        metadata.pending.try_emplace(InstanceKey{entry.type_id, entry.instance}, std::move(instance));
    }
    if (const auto *system = lookup(metadata.types, defs::kSystemTypeId))
    {
        for (const auto &[id, item] : system->items)
        {
            if (item.descriptor.kind != ItemKind::Param) { continue; }
            const auto value = decodeValue(item.descriptor.value_type, item.descriptor.default_bits);
            metadata.system_params.emplace(id, value);
            metadata.pending_system_params.emplace(id, value);
        }
    }
    return exportConfig(metadata, {.pending = true});
}

DeviceConfig effectiveLayout(const DeviceConfig &desired, const DeviceConfig &base, bool patch, bool reset_defaults)
{
    DeviceConfig effective = desired;
    if (!effective.name) { effective.name = base.name; }
    if (!effective.id) { effective.id = base.id; }
    if (!effective.system) { effective.system.emplace(); }
    if (!effective.loops) { effective.loops.emplace(); }
    if (!effective.instances) { effective.instances.emplace(); }
    if (base.system && !(reset_defaults && desired.system))
    {
        effective.system->insert(base.system->begin(), base.system->end());
    }
    if (base.loops)
    {
        for (const auto &[label, loop] : *base.loops)
        {
            auto it = effective.loops->find(label);
            if (it != effective.loops->end())
            {
                if (!reset_defaults) { it->second.params.insert(loop.params.begin(), loop.params.end()); }
            }
            else if (patch) { effective.loops->emplace(label, loop); }
        }
    }
    if (base.instances)
    {
        for (const auto &[label, instance] : *base.instances)
        {
            auto it = effective.instances->find(label);
            if (it == effective.instances->end())
            {
                if (patch) { effective.instances->emplace(label, instance); }
                continue;
            }
            if (!reset_defaults && it->second.type == instance.type)
            {
                it->second.params.insert(instance.params.begin(), instance.params.end());
            }
        }
    }
    return effective;
}

// Ordinary configuration validation can check the other fields, including
// literal enum names and refs called "auto", after removing allocation tokens.
DeviceConfig withoutAllocationTokens(const PlanningCatalogue &catalogue, DeviceConfig config)
{
    if (config.instances)
    {
        for (auto &[_, instance] : *config.instances)
        {
            const auto *type = planningType(catalogue, instance.type);
            if (!type) { continue; }
            for (const auto &need : type->pins)
            {
                for (const auto id : {need.param_id, need.unit_param_id, need.sub_unit_param_id})
                {
                    const auto *item = lookup(type->config.items, id);
                    if (item && automatic(lookup(instance.params, item->descriptor.name)))
                    {
                        instance.params.erase(item->descriptor.name);
                    }
                }
            }
        }
    }
    return config;
}

const std::string *reference(const InstanceConfig &instance, const ModelType &type, uint16_t id)
{
    const auto *item = lookup(type.items, id);
    const auto *value = item ? lookup(instance.params, item->descriptor.name) : nullptr;
    return value ? std::get_if<std::string>(&value->value) : nullptr;
}

uint32_t bits(const ModelItem &item, const ConfigValue *value, const std::string &path, ConfigIssues &issues)
{
    if (!value) { return item.descriptor.default_bits; }
    const auto encoded = encodeConfigScalar(item, value->value);
    if (encoded) { return *encoded; }
    issues.push_back({path, encoded.error()});
    return 0;
}

using SlotsByBus = std::map<std::string, std::set<uint8_t>>;

SlotsByBus spiSlots(const PlanningCatalogue &catalogue, const DeviceConfig &config,
                    const AllocationOptions &options, const std::set<std::string> &target_buses, ConfigIssues &issues)
{
    SlotsByBus used;
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
    const auto &nodes = *config.instances;
    for (const auto &[label, node] : nodes)
    {
        const auto *type = planningType(catalogue, node.type);
        if (!type || !type->spi_attachment) { continue; }
        const auto &attachment = *type->spi_attachment;
        const auto &bus_item = type->config.items.at(attachment.bus_param_id).descriptor;
        const auto *bus = reference(node, type->config, attachment.bus_param_id);
        const auto *target = bus ? lookup(nodes, *bus) : nullptr;
        ConfigIssues unrelated;
        auto &bus_issues = target_buses.empty() || (bus && target_buses.contains(*bus)) ? issues : unrelated;
        if (!target || !target->type.starts_with("bus."))
        {
            bus_issues.push_back({paramPath(label, bus_item.name), "expected a bus instance in the effective layout"});
            continue;
        }
        const auto *bus_type = planningType(catalogue, target->type);
        if (!bus_type) { continue; }
        if (const auto *aux = lookup(options.aux_boards, label); aux && aux->board)
        {
            const auto expected = busLinkTransport(*bus_type);
            if (expected && aux->board->link_transport != *expected)
            {
                bus_issues.push_back({"planning.aux_boards." + label, "auxiliary board transport differs from its bus"});
            }
        }
        if (std::ranges::none_of(bus_type->pins, [](const auto &pin) { return pin.spi_slot.has_value(); }))
        {
            continue;
        }
        const auto &slot = type->config.items.at(attachment.slot_param_id);
        const auto path = paramPath(label, slot.descriptor.name);
        const auto number = static_cast<uint8_t>(bits(slot, lookup(node.params, slot.descriptor.name), path, bus_issues));
        if (std::ranges::none_of(bus_type->pins, [number](const auto &pin) { return pin.spi_slot == number; }))
        {
            bus_issues.push_back({path, "SPI bus has no chip select for this slot"});
        }
        else if (!used[*bus].insert(number).second)
        {
            bus_issues.push_back({path, "SPI slot is already used by another node on " + *bus});
        }
    }
    return used;
}

AllocationInstance makeInstance(const PlanningType &type, const std::string &label,
                                const InstanceConfig &config, const InstanceConfig *prior,
                                const hw::Board &board, const std::set<uint8_t> *slots,
                                bool require_complete, ConfigIssues &issues)
{
    AllocationInstance result;
    result.label = label;
    result.pins = type.pins;
    result.frequency_param = type.frequency_param_id;
    if (const auto *frequency = lookup(type.config.items, type.frequency_param_id))
    {
        const auto &name = frequency->descriptor.name;
        result.frequency_hz = bits(*frequency, lookup(config.params, name), paramPath(label, name), issues);
    }
    const auto field = [&](uint16_t id) -> AllocationField & {
        const auto [it, inserted] = result.fields.try_emplace(id);
        auto &out = it->second;
        if (!inserted) { return out; }
        const auto &item = type.config.items.at(id);
        const auto &desc = item.descriptor;
        const auto *value = lookup(config.params, desc.name);
        out.path = value && !value->path.empty() ? value->path : paramPath(label, desc.name);
        out.min = desc.has_min ? static_cast<uint8_t>(desc.min_bits) : 0;
        out.max = desc.has_max ? static_cast<uint8_t>(desc.max_bits) : hw::kNoPin;
        out.automatic = automatic(value);
        if (!out.automatic) { out.value = static_cast<uint8_t>(bits(item, value, out.path, issues)); }
        if (out.automatic && prior)
        {
            const auto *before = lookup(prior->params, desc.name);
            const auto previous = bits(item, before, out.path, issues);
            if (previous < hw::kNoPin) { out.preferred = static_cast<uint8_t>(previous); }
        }
        return out;
    };

    // A peer of the selected instance may be unfinished. Its fixed pins and
    // units still claim resources, so the solver places the missing half of
    // each claim. Assignments are written only for auto values in the patch.
    const auto fixed_unit = [&](uint16_t id) {
        if (id == hw::kNoParamId) { return false; }
        const auto &unit = field(id);
        return !unit.automatic && unit.value != hw::kNoUnit;
    };
    std::set<uint16_t> used_units;
    for (const auto &need : type.pins)
    {
        auto &pin = field(need.param_id);
        const bool required = need.required || (slots && need.spi_slot && slots->contains(*need.spi_slot));
        bool active = pin.automatic || pin.value != hw::kNoPin;
        const auto *pool = hw::findPool(*board.mcu, hw::defaultPeripheralFor(*board.mcu, need.function));
        const bool frequency_units = pool && pool->freq_unit_count;
        if (!active && required && !require_complete && need.unit_param_id != hw::kNoParamId &&
            (fixed_unit(need.unit_param_id) || (frequency_units && fixed_unit(need.sub_unit_param_id))))
        {
            pin.automatic = true;
            active = true;
        }
        if (!active && required && require_complete) { issues.push_back({pin.path, "required pin needs a value or auto"}); }
        if (!active || need.unit_param_id == hw::kNoParamId) { continue; }
        auto &unit = field(need.unit_param_id);
        if (used_units.insert(need.unit_param_id).second && !unit.automatic && unit.value == hw::kNoUnit)
        {
            if (require_complete) { issues.push_back({unit.path, "required hardware unit needs a value or auto"}); }
            else { unit.automatic = true; }
        }
        if (need.sub_unit_param_id == hw::kNoParamId) { continue; }
        auto &timer = field(need.sub_unit_param_id);
        used_units.insert(need.sub_unit_param_id);
        if (!frequency_units)
        {
            // An explicit auto for a board with no such sub-unit resolves to none.
            timer.automatic = false;
        }
        else if (!timer.automatic && timer.value == hw::kNoUnit)
        {
            if (require_complete) { issues.push_back({timer.path, "required frequency unit needs a value or auto"}); }
            else { timer.automatic = true; }
        }
    }
    for (const auto &need : type.pins)
    {
        for (const auto id : {need.unit_param_id, need.sub_unit_param_id})
        {
            if (id == hw::kNoParamId || used_units.contains(id)) { continue; }
            const auto &unit = field(id);
            if (unit.automatic)
            {
                issues.push_back({unit.path, "cannot allocate a unit without a pin using it"});
                used_units.insert(id);
            }
        }
    }
    return result;
}

void writeAssignments(const PlanningCatalogue &catalogue, const AllocationDomain &domain, AllocationLayouts &layout)
{
    for (const auto &instance : domain.instances)
    {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
        auto &effective = layout.effective.instances->at(instance.label);
        const auto &type = *planningType(catalogue, effective.type);
        for (const auto &[id, field] : instance.fields)
        {
            const auto &name = type.config.items.at(id).descriptor.name;
            auto param = effective.params.find(name);
            if (param == effective.params.end() || !automatic(&param->second)) { continue; }
            param->second.value = field.value == hw::kNoUnit ? ConfigScalar{} : ConfigScalar{uint64_t{field.value}};
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): an automatic value comes from the instances of the input
            layout.resolved.instances->at(instance.label).params.at(name).value = param->second.value;
        }
    }
}

std::unexpected<ConfigIssues> refuse(std::string path, std::string message)
{
    return std::unexpected(ConfigIssues{ConfigValidationIssue{std::move(path), std::move(message)}});
}

// The main board to plan for: the connected device's, or offline the declared one.
std::expected<const hw::Board *, ConfigIssues> planningBoard(const PlanningCatalogue &catalogue, const AllocationOptions &options)
{
    const auto *board = options.board;
    if (options.snapshot)
    {
        const auto verified = verifyPlanningDevice(catalogue, *options.snapshot, board ? std::optional{board->id} : std::nullopt);
        if (!verified) { return std::unexpected(ConfigIssues{verified.error()}); }
        board = *verified;
    }
    if (!board || !board->mcu || board->link_transport == hw::LinkTransport::SpiSlave ||
        board->link_transport == hw::LinkTransport::I2cSlave)
    {
        return refuse("planning.board", "expected a main controller board");
    }
    if (!options.offline_link_pins) { return board; }
    if (options.snapshot)
    {
        return refuse("planning.offline_link_pins", "offline link pins apply only without a live snapshot");
    }
    if (!hw::offersUartLink(*board))
    {
        return refuse("planning.offline_link_pins", "board offers no UART host link");
    }
    if (!hw::isValidUartLink(*board, options.offline_link_pins->tx, options.offline_link_pins->rx))
    {
        return refuse("planning.offline_link_pins", "invalid UART link pins for this board");
    }
    return board;
}

// The layout that a patch and the preferred assignments start from.
std::expected<DeviceConfig, ConfigIssues> baselineLayout(const DeviceSnapshot &metadata, const hw::Board &board,
                                                         const AllocationOptions &options)
{
    if (options.baseline)
    {
        auto issues = validateConfigInput(metadata, *options.baseline, {.force_device = true});
        if (!issues.empty()) { return std::unexpected(std::move(issues)); }
        return *options.baseline;
    }
    return options.snapshot ? exportConfig(metadata, {.pending = true, .all_params = true})
                            : factoryBaseline(board, metadata);
}

// What `target_instances` limits the planning to.
struct Targets
{
    bool all = true;   // no selection
    bool main = false; // a target uses the main board's own pins
    std::set<std::string> nodes;
    std::set<std::string> buses; // the local targets, and the buses of the remote ones
};

std::expected<void, ConfigIssues> addRemoteTarget(const PlanningCatalogue &catalogue, const std::string &label,
                                                  const InstanceConfig &selected, const PlanningType &type,
                                                  const DeviceConfig &effective, Targets &targets)
{
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
    const auto &instances = *effective.instances;
    const auto *target_node = reference(selected, type.config, type.remote_node_param_id);
    const auto *node = target_node ? lookup(instances, *target_node) : nullptr;
    const auto *node_type = node ? planningType(catalogue, node->type) : nullptr;
    if (!node_type || !node_type->spi_attachment)
    {
        const auto &item = type.config.items.at(type.remote_node_param_id).descriptor;
        return refuse(paramPath(label, item.name), "expected an auxiliary node in the effective layout");
    }
    const auto *target_bus = reference(*node, node_type->config, node_type->spi_attachment->bus_param_id);
    if (!target_bus || !lookup(instances, *target_bus))
    {
        return refuse("instances." + *target_node, "expected a bus for the auxiliary node");
    }
    targets.nodes.insert(*target_node);
    targets.buses.insert(*target_bus);
    return {};
}

std::expected<Targets, ConfigIssues> selectTargets(const PlanningCatalogue &catalogue, const DeviceConfig &desired,
                                                   const DeviceConfig &base, const DeviceConfig &effective,
                                                   const AllocationOptions &options)
{
    Targets targets;
    targets.all = options.target_instances.empty();
    for (const auto &label : options.target_instances)
    {
        const auto *previous = base.instances ? lookup(*base.instances, label) : nullptr;
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
        const auto *selected = lookup(*effective.instances, label);
        if (!options.patch || options.reset_defaults || !previous || !selected ||
            previous->type != selected->type || previous->loop != selected->loop ||
            !desired.instances || desired.instances->size() != options.target_instances.size() ||
            !desired.instances->contains(label) ||
            desired.loops || desired.system)
        {
            return refuse("instances." + label, "expected a patch to the selected existing instances");
        }
        const auto &type = *planningType(catalogue, selected->type);
        if (type.remote_node_param_id == hw::kNoParamId)
        {
            targets.main = true;
            targets.buses.insert(label);
            continue;
        }
        if (auto added = addRemoteTarget(catalogue, label, *selected, type, effective, targets); !added)
        {
            return std::unexpected(std::move(added.error()));
        }
    }
    return targets;
}

// The main board's domain, without instances yet.
AllocationDomain mainDomain(const hw::Board &board, const AllocationOptions &options)
{
    AllocationDomain main{board, {}, {}, {}, hw::pin_group::kAll};
    // Online, the device says which of the board's pin groups it closed at boot.
    if (options.snapshot) { main.closed_groups = options.snapshot->info.closed_groups; }
    // The UART link's pins: online those of the running and the next link,
    // each where it is a UART link; offline the board's default link, or the
    // pins `offline_link_pins` names (a UART link). A USB link's stay module
    // pins (multi_controller/D-169).
    if (!hw::offersUartLink(board)) { return main; }
    if (options.snapshot)
    {
        for (const auto pin : uartLinkPins(*options.snapshot)) { main.reserved.insert(pin); }
    }
    else if (options.offline_link_pins || board.link_transport == hw::LinkTransport::Uart)
    {
        const auto tx = options.offline_link_pins ? options.offline_link_pins->tx : board.link_tx_pin;
        const auto rx = options.offline_link_pins ? options.offline_link_pins->rx : board.link_rx_pin;
        main.reserved.insert(tx);
        main.reserved.insert(rx);
    }
    return main;
}

std::vector<AllocationDiagnostic> unverifiedAuxWarnings(const DeviceConfig &effective, const Targets &targets,
                                                        const AllocationOptions &options)
{
    std::vector<AllocationDiagnostic> warnings;
    if (!options.snapshot) { return warnings; }
    for (const auto &[node, aux] : options.aux_boards)
    {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
        if (aux.board && !aux.verified && effective.instances->contains(node) &&
            (targets.all || targets.nodes.contains(node)))
        {
            warnings.push_back({node, "planning.aux_boards." + node,
                                "auxiliary board declaration has no matching live identity", {}, {},
                                AllocationDiagnosticSeverity::Warning});
        }
    }
    return warnings;
}

using Domains = std::map<std::string, AllocationDomain>; // by aux node, "" for the main board

// Sorts the instances of a layout into the domains of their boards.
struct DomainBuilder
{
    const PlanningCatalogue &catalogue;
    const AllocationOptions &options;
    const DeviceConfig &base;
    const DeviceConfig &effective;
    const Targets &targets;
    const SlotsByBus &slots;
    Domains &domains;
    ConfigIssues &issues;

    void add(const std::string &label, const InstanceConfig &instance);
    AllocationDomain *auxDomain(const std::string &label, const InstanceConfig &instance, const PlanningType &type,
                                const InstanceConfig *&prior);
};

// The domain of a remote instance's node. Null when the instance is left out
// or has no node to run on. A `prior` on another node is dropped.
AllocationDomain *DomainBuilder::auxDomain(const std::string &label, const InstanceConfig &instance,
                                           const PlanningType &type, const InstanceConfig *&prior)
{
    const auto *node = reference(instance, type.config, type.remote_node_param_id);
    if (!targets.all && (!node || !targets.nodes.contains(*node))) { return nullptr; }
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
    const auto *target = node ? lookup(*effective.instances, *node) : nullptr;
    const auto *aux = node ? lookup(options.aux_boards, *node) : nullptr;
    if (!target || !target->type.starts_with("link."))
    {
        const auto &item = type.config.items.at(type.remote_node_param_id).descriptor;
        issues.push_back({paramPath(label, item.name), "expected an auxiliary node in the effective layout"});
        return nullptr;
    }
    if (!aux || !aux->board || !aux->board->mcu ||
        (aux->board->link_transport != hw::LinkTransport::SpiSlave &&
         aux->board->link_transport != hw::LinkTransport::I2cSlave))
    {
        issues.push_back({"planning.aux_boards." + *node, "expected an auxiliary board for " + label});
        return nullptr;
    }
    const auto *previous_node = prior ? reference(*prior, type.config, type.remote_node_param_id) : nullptr;
    if (!previous_node || *previous_node != *node) { prior = nullptr; }
    return &domains.try_emplace(*node, AllocationDomain{*aux->board, *node, {}, {}, hw::pin_group::kAll}).first->second;
}

void DomainBuilder::add(const std::string &label, const InstanceConfig &instance)
{
    const auto &type = *planningType(catalogue, instance.type);
    if (type.pins.empty()) { return; }
    const auto *prior = base.instances ? lookup(*base.instances, label) : nullptr;
    if (options.reassign || (prior && prior->type != instance.type)) { prior = nullptr; }
    auto *domain = &domains.at("");
    if (type.remote_node_param_id != hw::kNoParamId)
    {
        domain = auxDomain(label, instance, type, prior);
        if (!domain) { return; }
    }
    else if (!targets.all && !targets.main && !targets.buses.contains(label)) { return; }
    const bool require_complete =
        targets.all || options.target_instances.contains(label) || targets.buses.contains(label);
    domain->instances.push_back(makeInstance(type, label, instance, prior, domain->board,
                                             lookup(slots, label), require_complete, issues));
}

// Fixed domains first, then the automatic ones within the work limit, the
// quickest first. Stops at the first domain without a solution.
void solveDomains(Domains &domains, size_t limit, AllocationResult &result)
{
    std::vector<AllocationDomain *> fixed_domains;
    std::vector<AllocationDomain *> auto_domains;
    for (auto &[_, domain] : domains)
    {
        if (countAutomaticFields(domain) == 0) { fixed_domains.push_back(&domain); }
        else { auto_domains.push_back(&domain); }
    }
    // Keeps a domain's diagnostic and status; false once a domain is infeasible.
    const auto record = [&](auto &&outcome) {
        if (outcome.diagnostic) { result.diagnostics.push_back(std::move(*outcome.diagnostic)); }
        if (outcome.status == AllocationStatus::Infeasible)
        {
            result.status = outcome.status;
            return false;
        }
        result.status = std::max(result.status, outcome.status);
        return true;
    };
    for (auto *domain : fixed_domains)
    {
        AllocationBudget fixed_budget{0};
        if (!record(solveAllocationDomain(*domain, fixed_budget))) { return; }
    }
    std::ranges::sort(auto_domains, [](const AllocationDomain *lhs, const AllocationDomain *rhs) {
        return std::tuple{!lhs->board.mcu->gpio_matrix, countAutomaticFields(*lhs), lhs->node.empty(), lhs->node} <
               std::tuple{!rhs->board.mcu->gpio_matrix, countAutomaticFields(*rhs), rhs->node.empty(), rhs->node};
    });
    size_t remaining_budget = limit;
    size_t remaining_auto = auto_domains.size();
    for (auto *domain : auto_domains)
    {
        const size_t share = remaining_budget / remaining_auto;
        AllocationBudget budget{share};
        auto outcome = solveAllocationDomain(*domain, budget);
        const size_t spent = share - budget.remaining;
        remaining_budget -= spent;
        result.work_used += spent;
        --remaining_auto;
        if (!record(std::move(outcome))) { return; }
    }
}
} // namespace

std::expected<AllocationResult, ConfigIssues> allocateConfig(
    const PlanningCatalogue &catalogue, const DeviceConfig &desired, const AllocationOptions &options)
{
    if (!catalogue.has_pin_requirements)
    {
        return refuse("planning.catalogue", "generate a version 2 catalogue for allocation");
    }
    if ((options.snapshot && options.baseline) || (options.patch && !options.snapshot && !options.baseline))
    {
        return refuse("planning.baseline", "use the pending snapshot online or a resolved baseline for offline patches");
    }
    const auto board = planningBoard(catalogue, options);
    if (!board) { return std::unexpected(board.error()); }
    DeviceSnapshot offline;
    if (!options.snapshot)
    {
        for (const auto &[id, type] : catalogue.types) { offline.types.emplace(id, type.config); }
    }
    const auto &metadata = options.snapshot ? *options.snapshot : offline;
    const auto validation = ConfigOptions{.patch = options.patch, .force_device = true};
    auto issues = validateConfigInput(metadata, withoutAllocationTokens(catalogue, desired), validation);
    if (!issues.empty()) { return std::unexpected(std::move(issues)); }

    const auto base = baselineLayout(metadata, **board, options);
    if (!base) { return std::unexpected(base.error()); }
    AllocationLayouts layout{desired, effectiveLayout(desired, *base, options.patch, options.reset_defaults)};
    issues = validateConfigInput(metadata, withoutAllocationTokens(catalogue, layout.effective), {.force_device = true});
    if (!issues.empty()) { return std::unexpected(std::move(issues)); }
    const auto targets = selectTargets(catalogue, desired, *base, layout.effective, options);
    if (!targets) { return std::unexpected(targets.error()); }

    const auto slots = spiSlots(catalogue, layout.effective, options, targets->buses, issues);
    Domains domains;
    domains.emplace("", mainDomain(**board, options));
    DomainBuilder builder{catalogue, options, *base, layout.effective, *targets, slots, domains, issues};
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): effectiveLayout() always fills the instances
    for (const auto &[label, instance] : *layout.effective.instances) { builder.add(label, instance); }
    if (!issues.empty()) { return std::unexpected(std::move(issues)); }

    AllocationResult result{AllocationStatus::Optimal, {}, {}, 0};
    solveDomains(domains, options.work_limit.value_or(kDefaultAllocationWorkLimit), result);
    for (auto &warning : unverifiedAuxWarnings(layout.effective, *targets, options))
    {
        result.diagnostics.push_back(std::move(warning));
    }
    std::ranges::stable_sort(result.diagnostics, {}, [](const AllocationDiagnostic &diag) {
        return diag.severity == AllocationDiagnosticSeverity::Warning;
    });
    if (result.status == AllocationStatus::Optimal || result.status == AllocationStatus::Feasible)
    {
        for (const auto &[_, domain] : domains) { writeAssignments(catalogue, domain, layout); }
        result.layouts = std::move(layout);
    }
    return result;
}
} // namespace drivelink
