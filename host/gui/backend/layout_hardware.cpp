#include "layout_hardware.hpp"
#include <drivelink/planning_data.hpp>
#include <drivelink/protocol/gen/type_system.hpp>
#include <QCoreApplication>
#include <QFile>
#include <algorithm>
#include <set>

namespace drivelink::gui {
namespace {
namespace hw = hwcaps;
namespace defs = protocol::defs;

QString tr(const char *text) { return QCoreApplication::translate("LayoutHardware", text); }
QString qs(const std::string &text) { return QString::fromStdString(text); }

const PlanningType *typeFor(const PlanningCatalogue &catalogue, uint8_t id) {
    const auto type = catalogue.types.find(id);
    return type == catalogue.types.end() ? nullptr : &type->second;
}

uint32_t bitsOf(const ModelInstance &entry, uint16_t id, uint32_t fallback = hw::kNoPin) {
    const auto it = entry.params.find(id);
    return it == entry.params.end() ? fallback : valueBits(it->second);
}

std::optional<InstanceKey> wiredTo(const ModelInstance &entry, uint16_t id) {
    const auto bits = bitsOf(entry, id, 0);
    if (!bits) { return {}; }
    return InstanceKey{defs::wiringRefType(bits), defs::wiringRefInstance(bits)};
}

std::optional<InstanceKey> auxKey(const PlanningType &type, const ModelInstance &entry, InstanceKey key) {
    if (type.spi_attachment) { return key; }
    return wiredTo(entry, type.remote_node_param_id);
}

bool containsAuxIssue(const ConfigValidationIssue &issue, const std::vector<std::string> &nodes) {
    return std::ranges::any_of(nodes, [&](const auto &node) { return issue.path == "planning.aux_boards." + node; });
}

QString describeIssue(const ConfigValidationIssue &issue) {
    return tr("%1 (%2)").arg(qs(issue.message), qs(issue.path));
}

bool subUnit(HardwareField f) { return f.id == f.need->sub_unit_param_id; }
bool pinField(HardwareField f) { return f.id == f.need->param_id; }

QString unitName(hw::PeripheralKind kind, bool sub, uint32_t bits) {
    switch (kind) {
    case hw::PeripheralKind::Timer: return QStringLiteral("TIM%1").arg(bits);
    case hw::PeripheralKind::Mcpwm: return QStringLiteral("MCPWM %1").arg(bits);
    case hw::PeripheralKind::Pcnt: return QStringLiteral("PCNT %1").arg(bits);
    case hw::PeripheralKind::Ledc: return (sub ? tr("LEDC timer %1") : QStringLiteral("LEDC %1")).arg(bits);
    case hw::PeripheralKind::I2c: return QStringLiteral("I2C%1").arg(bits);
    case hw::PeripheralKind::Spi: return QStringLiteral("SPI%1").arg(bits);
    case hw::PeripheralKind::Uart: return QStringLiteral("UART%1").arg(bits);
    default: return QString::number(bits);
    }
}
}

const hw::Board *declaredBoard(const ModelInstance &aux, const AuxDeclarations &declarations) {
    const auto it = declarations.find(aux.instance.label);
    return it == declarations.end() ? nullptr : hw::findBoard(it->second);
}

std::optional<InstanceKey> attachedBus(const PlanningType &type, const ModelInstance &aux) {
    return type.spi_attachment ? wiredTo(aux, type.spi_attachment->bus_param_id) : std::nullopt;
}

const std::expected<PlanningCatalogue, ConfigValidationIssue> &hardwareCatalogue() {
    static const auto catalogue = []() -> std::expected<PlanningCatalogue, ConfigValidationIssue> {
        QFile file(QStringLiteral(":/drivelink/planning.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            return std::unexpected(ConfigValidationIssue{"planning.json", "Cannot load the planning catalogue"});
        }
        const auto text = file.readAll();
        return parsePlanningCatalogue({text.constData(), static_cast<size_t>(text.size())});
    }();
    return catalogue;
}

HardwareEditor hardwareEditor(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot,
                              InstanceKey key, const AuxDeclarations &declarations) {
    HardwareEditor out;
    out.entry = pendingEntry(snapshot, key);
    out.type = typeFor(catalogue, key.first);
    if (!out.type || (out.type->pins.empty() && !out.type->spi_attachment)) { return out; }
    const auto main = verifyPlanningDevice(catalogue, snapshot);
    if (main) { out.main = *main; }
    if (!out.entry) { return out; }
    if (!main) { out.blocked = describeIssue(main.error()); return out; }
    const auto node = auxKey(*out.type, *out.entry, key);
    if (node) { out.aux = pendingEntry(snapshot, *node); }
    const bool remote = out.type->remote_node_param_id != hw::kNoParamId;
    out.remote = remote;
    if (remote && !out.aux) { out.blocked = tr("Choose an auxiliary node in Wiring first."); return out; }
    if (out.aux) { out.affected_aux.push_back(out.aux->instance.label); }
    for (const auto &[peer_key, peer] : snapshot.pending) {
        const auto *type = typeFor(catalogue, peer_key.first);
        if (type && type->spi_attachment && attachedBus(*type, peer) == key) {
            out.affected_aux.push_back(peer.instance.label);
        }
    }
    if (!out.affected_aux.empty()) {
        if (const auto pending = exportConfig(snapshot, {.pending = true, .all_params = true})) {
            for (const auto &issue : knownPlanningAuxMismatches(snapshot, *pending)) {
                if (containsAuxIssue(issue, out.affected_aux)) {
                    out.blocked = describeIssue(issue);
                    out.known_mismatch = true;
                    return out;
                }
            }
        }
    }
    out.board = remote ? declaredBoard(*out.aux, declarations) : out.main;
    if (!out.board) { out.blocked = tr("Choose the aux's board to get its pin and unit choices."); }
    return out;
}

std::vector<HardwareField> hardwareFields(const PlanningType &type) {
    std::vector<HardwareField> result;
    for (const auto &need : type.pins) {
        for (const auto id : {need.param_id, need.unit_param_id, need.sub_unit_param_id}) {
            const auto it = type.config.items.find(id);
            if (it == type.config.items.end()) { continue; }
            const auto flags = it->second.descriptor.flags;
            if (!(flags & uint16_t(defs::ItemFlag::RebootRequired)) || (flags & uint16_t(defs::ItemFlag::ReadOnly))) { continue; }
            if (std::ranges::find(result, id, &HardwareField::id) == result.end()) { result.push_back({id, &need}); }
        }
    }
    return result;
}

QString hardwareValue(const HardwareEditor &editor, HardwareField field, uint32_t bits) {
    if (bits == hw::kNoPin) { return pinField(field) ? tr("No pin") : tr("No unit"); }
    if (!editor.board || bits > UINT8_MAX) { return QString::number(bits); }
    if (pinField(field)) {
        const auto *pin = hw::findPin(*editor.board->mcu, static_cast<uint8_t>(bits));
        if (!pin) { return QString::number(bits); }
        const auto *label = hw::pinLabel(*editor.board, pin->code);
        return QString::fromUtf8(label && *label ? label : pin->name);
    }
    return unitName(hw::defaultPeripheralFor(*editor.board->mcu, field.need->function), subUnit(field), bits);
}

QVariantList hardwareChoices(const DeviceSnapshot &snapshot, const HardwareEditor &editor, HardwareField field) {
    if (!editor.board) { return {}; }
    const auto &board = *editor.board;
    const auto &mcu = *board.mcu;
    const auto &d = editor.type->config.items.at(field.id).descriptor;
    const auto kind = hw::defaultPeripheralFor(mcu, field.need->function);
    hw::CheckOptions options;
    if (!editor.remote) { options.closed_groups = snapshot.info.closed_groups; }
    if (!editor.remote && hw::offersUartLink(board)) {
        for (const auto pin : uartLinkPins(snapshot)) { options.extra_reserved_pins.insert(pin); }
    }
    QVariantList result;
    const auto add = [&](uint8_t value) {
        if (value != hw::kNoPin && ((d.has_min && value < d.min_bits) || (d.has_max && value > d.max_bits))) { return; }
        std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance> claims{};
        const auto n = hw::claimsFor(std::span{editor.type->pins}, editor.type->frequency_param_id, [&](uint16_t id) {
            return id == field.id ? uint32_t(value) : bitsOf(*editor.entry, id, editor.type->config.items.at(id).descriptor.default_bits);
        }, claims);
        if (value == hw::kNoPin || hw::checkInstance(board, {0, std::span{claims}.first(n)}, options).ok()) {
            result << QVariantMap{{"value", int(value)}, {"name", hardwareValue(editor, field, value)}};
        }
    };
    add(hw::kNoPin);
    if (pinField(field)) {
        for (const auto &pin : mcu.pins) {
            if (hw::isModulePinAllowed(board, pin.code, options.closed_groups) &&
                hw::pinSupportsFunction(mcu, pin, field.need->function)) { add(pin.code); }
        }
    } else {
        std::set<uint8_t> units;
        if (const auto *pool = mcu.gpio_matrix ? hw::findPool(mcu, kind) : nullptr) {
            const int first = subUnit(field) ? pool->freq_first_unit : pool->first_unit;
            const int count = subUnit(field) ? pool->freq_unit_count : pool->unit_count;
            for (int i = first; i < first + count; ++i) { units.insert(uint8_t(i)); }
        } else if (!subUnit(field)) {
            for (const auto &pin : mcu.pins) {
                if (!hw::isModulePinAllowed(board, pin.code, options.closed_groups)) { continue; }
                for (const auto &af : pin.alt_funcs) {
                    if (af.fn == field.need->function && af.peripheral == kind && af.unit != hw::kNoUnit) { units.insert(af.unit); }
                }
            }
        }
        for (const auto unit : units) {
            if (subUnit(field) || std::ranges::none_of(board.reserved_units, [&](const auto &r) {
                return r.peripheral == kind && r.unit == unit;
            })) { add(unit); }
        }
    }
    return result;
}

QVariantList auxBoardChoices(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, InstanceKey key) {
    const auto *entry = pendingEntry(snapshot, key);
    const auto *type = typeFor(catalogue, key.first);
    const auto node = entry && type ? auxKey(*type, *entry, key) : std::nullopt;
    if (!node) { return {}; }
    const auto *aux = pendingEntry(snapshot, *node);
    const auto *aux_type = typeFor(catalogue, node->first);
    const auto bus = aux && aux_type ? attachedBus(*aux_type, *aux) : std::nullopt;
    const auto *bus_type = bus && pendingEntry(snapshot, *bus) ? typeFor(catalogue, bus->first) : nullptr;
    if (!bus_type) { return {}; }
    const auto expected = busLinkTransport(*bus_type);
    QVariantList options{QVariantMap{{"value", 0}, {"name", tr("Choose board")}}};
    for (const auto *board : hw::kAllBoards) {
        const bool aux_board = board->link_transport == hw::LinkTransport::SpiSlave ||
                               board->link_transport == hw::LinkTransport::I2cSlave;
        // Without `expected` (a virtual bus) the bus takes either transport.
        if (aux_board && (!expected || board->link_transport == *expected)) {
            options << QVariantMap{{"value", int(board->id)}, {"name", QString::fromUtf8(board->name)}};
        }
    }
    return options;
}

size_t pruneAuxDeclarations(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot,
                            AuxDeclarations &declarations) {
    return std::erase_if(declarations, [&](const auto &declaration) {
        const auto node = std::ranges::find_if(snapshot.pending, [&](const auto &entry) {
            return entry.second.instance.label == declaration.first;
        });
        if (node == snapshot.pending.end()) { return true; }
        return std::ranges::none_of(auxBoardChoices(catalogue, snapshot, node->first), [&](const QVariant &choice) {
            return choice.toMap().value("value").toInt() == int(declaration.second);
        });
    });
}

std::vector<uint16_t> fieldsToAssign(const DeviceSnapshot &snapshot, const HardwareEditor &editor, InstanceKey key,
                                     bool reassign) {
    std::vector<uint16_t> result;
    if (!editor.type || !editor.entry || !editor.board) { return result; }
    std::set<uint32_t> used_slots;
    for (const auto &[peer_key, peer] : snapshot.pending) {
        const auto &catalogue = hardwareCatalogue();
        const auto *type = catalogue ? typeFor(*catalogue, peer_key.first) : nullptr;
        if (type && type->spi_attachment && wiredTo(peer, type->spi_attachment->bus_param_id) == key) {
            used_slots.insert(bitsOf(peer, type->spi_attachment->slot_param_id, 0));
        }
    }
    const auto editable = hardwareFields(*editor.type);
    const auto pick = [&](uint16_t id) {
        if (std::ranges::find(editable, id, &HardwareField::id) != editable.end() &&
            std::ranges::find(result, id) == result.end() && (reassign || bitsOf(*editor.entry, id) == hw::kNoPin)) {
            result.push_back(id);
        }
    };
    const auto &mcu = *editor.board->mcu;
    for (const auto &need : editor.type->pins) {
        const bool required = need.required || (need.spi_slot && used_slots.contains(*need.spi_slot));
        if (!required && bitsOf(*editor.entry, need.param_id) == hw::kNoPin) { continue; }
        pick(need.param_id);
        pick(need.unit_param_id);
        const auto *pool = hw::findPool(mcu, hw::defaultPeripheralFor(mcu, need.function));
        if (pool && pool->freq_unit_count) { pick(need.sub_unit_param_id); }
    }
    return result;
}

namespace {
// Chip selects of the aux nodes wired to this bus, checked as the planner does.
QString chipSelectProblem(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, InstanceKey bus) {
    const auto *entry = pendingEntry(snapshot, bus);
    const auto *type = typeFor(catalogue, bus.first);
    if (!entry || !type || std::ranges::none_of(type->pins, [](const auto &pin) { return pin.spi_slot.has_value(); })) { return {}; }
    std::map<uint32_t, QString> nodes;
    for (const auto &[key, peer] : snapshot.pending) {
        const auto *peer_type = typeFor(catalogue, key.first);
        if (!peer_type || !peer_type->spi_attachment || wiredTo(peer, peer_type->spi_attachment->bus_param_id) != bus) { continue; }
        const auto slot = bitsOf(peer, peer_type->spi_attachment->slot_param_id, 0);
        const auto label = qs(peer.instance.label);
        if (std::ranges::none_of(type->pins, [slot](const auto &pin) { return pin.spi_slot == slot; })) {
            return tr("%1 has no chip select on %2 for its number (%3).").arg(label, qs(entry->instance.label)).arg(slot);
        }
        if (const auto [it, added] = nodes.emplace(slot, label); !added) {
            return tr("%1 and %2 have the same number on %3 (%4).").arg(it->second, label, qs(entry->instance.label)).arg(slot);
        }
    }
    return {};
}
}

QString assignAllBlocked(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, const HardwareEditor &editor,
                         InstanceKey key, const AuxDeclarations &declarations) {
    if (!editor.blocked.isEmpty() || !editor.entry || !editor.type) { return editor.blocked; }
    if (!editor.remote) { return chipSelectProblem(catalogue, snapshot, key); }
    const auto node = wiredTo(*editor.entry, editor.type->remote_node_param_id);
    const auto *node_type = node ? typeFor(catalogue, node->first) : nullptr;
    if (!editor.aux || !node_type || !node_type->spi_attachment) { return {}; }
    const auto bus = wiredTo(*editor.aux, node_type->spi_attachment->bus_param_id);
    if (!bus) { return {}; }
    if (const auto problem = chipSelectProblem(catalogue, snapshot, *bus); !problem.isEmpty()) { return problem; }
    // The planner needs a complete bus. A blocked one can't get its missing pins.
    auto bus_editor = hardwareEditor(catalogue, snapshot, *bus, declarations);
    if (bus_editor.blocked.isEmpty()) { return {}; }
    if (const auto main = verifyPlanningDevice(catalogue, snapshot)) { bus_editor.board = *main; }
    return fieldsToAssign(snapshot, bus_editor, *bus, false).empty() ? QString() : bus_editor.blocked;
}

std::optional<std::vector<AllocationBatch>> batchBoards(std::vector<AllocationBatch> boards) {
    size_t total = 0;
    for (const auto &board : boards) {
        if (board.refs.size() > kMaxAllocationBatch) { return {}; }
        total += board.refs.size();
    }
    if (total > kMaxAllocationBatch || boards.size() < 2) { return boards; }
    auto &first = boards.front();
    for (size_t i = 1; i < boards.size(); ++i) {
        const auto &board = boards[i];
        first.refs.insert(first.refs.end(), board.refs.begin(), board.refs.end());
        first.values.insert(first.values.end(), board.values.begin(), board.values.end());
    }
    boards.resize(1);
    return boards;
}

HardwareProposal proposeHardware(const PlanningCatalogue &catalogue, std::shared_ptr<const DeviceSnapshot> snapshot,
                                 const HardwareRequest &request, const AuxDeclarations &declarations) {
    HardwareProposal out{};
    out.snapshot = std::move(snapshot);
    const auto exported = exportConfig(*out.snapshot, {.pending = true, .all_params = true});
    if (!exported) { out.problem = describeIssue(exported.error().front()); return out; }

    DeviceConfig patch;
    patch.version = 1;
    auto &instances = patch.instances.emplace();
    AllocationOptions options{.snapshot = out.snapshot.get(), .patch = true, .reassign = request.reassign};
    std::map<InstanceKey, HardwareEditor> editors;
    for (const auto &[key, ids] : request.fields) {
        auto editor = hardwareEditor(catalogue, *out.snapshot, key, declarations);
        if (!editor.type || !editor.entry) {
            out.problem = tr("A selected instance is no longer available.");
            return out;
        }
        const auto &label = editor.entry->instance.label;
        if (!editor.blocked.isEmpty()) {
            out.problem = request.fields.size() > 1 ? QStringLiteral("%1: %2").arg(qs(label), editor.blocked) : editor.blocked;
            return out;
        }
        if (ids.empty()) { continue; }
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): exportConfig() always fills the instances
        const auto &instance = exported->instances->at(label);
        auto &params = instances.emplace(label, InstanceConfig{instance.type, instance.loop, {}}).first->second.params;
        const auto fields = hardwareFields(*editor.type);
        for (const auto id : ids) {
            if (std::ranges::find(fields, id, &HardwareField::id) == fields.end()) {
                out.problem = tr("An Auto field is no longer available on the selected instance.");
                return out;
            }
            params.try_emplace(editor.type->config.items.at(id).descriptor.name, ConfigValue{std::string("auto"), {}});
        }
        options.target_instances.insert(label);
        for (const auto &node : editor.affected_aux) {
            if (std::ranges::find(out.affected_aux, node) == out.affected_aux.end()) { out.affected_aux.push_back(node); }
        }
        editors.emplace(key, std::move(editor));
    }
    if (instances.empty()) {
        out.problem = tr("Choose one or more fields to assign.");
        return out;
    }
    for (const auto &[node, id] : declarations) {
        if (const auto board = resolvePlanningAuxBoard(node, {}, id)) { options.aux_boards.emplace(node, *board); }
    }
    const auto result = allocateConfig(catalogue, patch, options);
    if (!result) { out.problem = describeIssue(result.error().front()); return out; }
    for (const auto &diag : result->diagnostics) {
        auto message = describeIssue({diag.path, diag.message});
        if (!diag.competing_path.empty()) { message += tr(" Conflicts with %1.").arg(qs(diag.competing_path)); }
        if (diag.severity == AllocationDiagnosticSeverity::Warning) { out.warnings << message; }
        else if (out.problem.isEmpty()) { out.problem = message; }
    }
    if (!result->layouts) {
        if (out.problem.isEmpty()) {
            out.problem = result->status == AllocationStatus::Exhausted ? tr("The search limit was reached.") : tr("No assignment fits.");
        }
        return out;
    }
    if (result->status == AllocationStatus::Feasible) { out.warnings << tr("The search found a valid assignment before reaching its limit."); }

    // The main board (no node) comes first: an aux node needs its bus.
    std::map<std::string, AllocationBatch> boards;
    int moved = 0;
    for (const auto &[key, editor] : editors) {
        const auto &label = editor.entry->instance.label;
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the resolved layout has the sections of `patch`, instances included
        const auto &resolved = result->layouts->resolved.instances->at(label).params;
        const auto board = editor.remote ? editor.aux->instance.label : std::string();
        for (const auto &field : hardwareFields(*editor.type)) {
            const auto &name = editor.type->config.items.at(field.id).descriptor.name;
            const auto it = resolved.find(name);
            if (it == resolved.end()) { continue; }
            const auto *integer = std::get_if<uint64_t>(&it->second.value);
            const auto next = integer ? uint32_t(*integer) : uint32_t(hw::kNoPin);
            const auto before = bitsOf(*editor.entry, field.id);
            if (next == before) { continue; }
            auto &batch = boards[board];
            batch.refs.push_back({key.first, key.second, field.id});
            batch.values.push_back(next);
            if (pinField(field) && before != hw::kNoPin) { ++moved; }
            out.changes << QVariantMap{{"instance", qs(label)}, {"aux", qs(board)}, {"name", qs(name)},
                                       {"from", hardwareValue(editor, field, before)}, {"to", hardwareValue(editor, field, next)}};
        }
    }
    if (moved) {
        out.warnings.prepend(QCoreApplication::translate(
            "LayoutHardware", "%n pin(s) already set will move. Rewire them before you arm.", nullptr, moved));
    }
    // The boards don't share pins, so each can be staged alone.
    std::vector<AllocationBatch> changes;
    for (auto &[_, batch] : boards) { changes.push_back(std::move(batch)); }
    if (auto batches = batchBoards(std::move(changes))) { out.batches = std::move(*batches); }
    else { out.problem = tr("One board has more than %1 changes. Select fewer instances.").arg(kMaxAllocationBatch); }
    return out;
}
}
