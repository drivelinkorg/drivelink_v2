#include "layout_hardware.hpp"
#include <drivelink/planning_data.hpp>
#include <drivelink/protocol/gen/type_system.hpp>
#include <QCoreApplication>
#include <QFile>
#include <algorithm>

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

const hw::Board *declaredBoard(const ModelInstance &entry, const AuxDeclarations &declarations) {
    const auto it = declarations.find(entry.instance.label);
    return it == declarations.end() ? nullptr : hw::findBoard(it->second);
}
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
    if (!out.entry || !out.type || (out.type->pins.empty() && !out.type->spi_attachment)) { return out; }
    const auto main = verifyPlanningDevice(catalogue, snapshot);
    if (!main) { out.blocked = describeIssue(main.error()); return out; }
    const auto node = auxKey(*out.type, *out.entry, key);
    if (node) { out.aux = pendingEntry(snapshot, *node); }
    const bool remote = out.type->remote_node_param_id != hw::kNoParamId;
    out.remote = remote;
    if (remote && !out.aux) { out.blocked = tr("Choose an auxiliary node in Wiring first."); return out; }
    if (out.aux) { out.affected_aux.push_back(out.aux->instance.label); }
    for (const auto &[peer_key, peer] : snapshot.pending) {
        const auto *type = typeFor(catalogue, peer_key.first);
        if (type && type->spi_attachment && wiredTo(peer, type->spi_attachment->bus_param_id) == key) {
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
    out.board = remote ? declaredBoard(*out.aux, declarations) : *main;
    if (!out.board) { out.blocked = tr("Declare the auxiliary board to use its pin and unit choices."); }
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
    if (!editor.remote && hw::usesUartLink(board) && !snapshot.info.usbLink()) {
        for (const auto *params : {&snapshot.system_params, &snapshot.pending_system_params}) {
            for (const auto id : {defs::system::kLinkTxPin, defs::system::kLinkRxPin}) {
                if (const auto it = params->find(id); it != params->end()) { options.extra_reserved_pins.insert(uint8_t(valueBits(it->second))); }
            }
        }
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
    if (!aux || !aux_type || !aux_type->spi_attachment) { return {}; }
    const auto bus = wiredTo(*aux, aux_type->spi_attachment->bus_param_id);
    const auto *bus_type = bus && pendingEntry(snapshot, *bus) ? typeFor(catalogue, bus->first) : nullptr;
    if (!bus_type) { return {}; }
    const bool bus_spi = std::ranges::find(bus_type->pins, hw::PinFunction::SpiSclk,
                                          &PlanningPinNeed::function) != bus_type->pins.end();
    const bool bus_i2c = std::ranges::find(bus_type->pins, hw::PinFunction::I2cSda,
                                          &PlanningPinNeed::function) != bus_type->pins.end();
    QVariantList options{QVariantMap{{"value", 0}, {"name", tr("Choose board")}}};
    for (const auto *board : hw::kAllBoards) {
        const bool spi = board->link_transport == hw::LinkTransport::SpiSlave;
        const bool i2c = board->link_transport == hw::LinkTransport::I2cSlave;
        // A virtual bus has no hardware pin metadata for its transport.
        if ((spi && (bus_spi || !bus_i2c)) || (i2c && (bus_i2c || !bus_spi))) {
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

HardwareProposal proposeHardware(const PlanningCatalogue &catalogue, std::shared_ptr<const DeviceSnapshot> snapshot,
                                 InstanceKey key, const QStringList &selected, const AuxDeclarations &declarations) {
    HardwareProposal out{};
    out.snapshot = std::move(snapshot);
    out.key = key;
    const auto editor = hardwareEditor(catalogue, *out.snapshot, key, declarations);
    if (!editor.type || !editor.entry || !editor.blocked.isEmpty() || selected.isEmpty()) {
        out.problem = editor.blocked.isEmpty() ? tr("Choose one or more fields to assign.") : editor.blocked;
        return out;
    }
    const auto exported = exportConfig(*out.snapshot, {.pending = true, .all_params = true});
    if (!exported) { out.problem = describeIssue(exported.error().front()); return out; }
    const auto &label = editor.entry->instance.label;
    const auto &instance = exported->instances->at(label);
    DeviceConfig patch;
    patch.version = 1;
    auto &params = patch.instances.emplace().emplace(label, InstanceConfig{instance.type, instance.loop, {}}).first->second.params;
    const auto fields = hardwareFields(*editor.type);
    for (const auto &key_text : selected) {
        const auto ref = parseItemKey(key_text);
        const auto field = ref ? std::ranges::find(fields, ref->item, &HardwareField::id) : fields.end();
        if (!ref || InstanceKey{ref->type, ref->instance} != key || field == fields.end()) {
            out.problem = tr("An Auto field is no longer available on the selected instance.");
            return out;
        }
        params.try_emplace(editor.type->config.items.at(ref->item).descriptor.name, ConfigValue{std::string("auto"), {}});
    }
    AllocationOptions options{.snapshot = out.snapshot.get(), .patch = true, .target_instance = label};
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
    out.affected_aux = editor.affected_aux;
    const auto &resolved = result->layouts->resolved.instances->at(label).params;
    for (const auto &field : fields) {
        const auto &name = editor.type->config.items.at(field.id).descriptor.name;
        const auto it = resolved.find(name);
        if (it == resolved.end()) { continue; }
        const auto *integer = std::get_if<uint64_t>(&it->second.value);
        const auto next = integer ? uint32_t(*integer) : uint32_t(hw::kNoPin);
        const auto before = bitsOf(*editor.entry, field.id);
        if (next == before) { continue; }
        out.refs.push_back({key.first, key.second, field.id});
        out.values.push_back(next);
        out.changes << QVariantMap{{"name", qs(name)}, {"from", hardwareValue(editor, field, before)},
                                   {"to", hardwareValue(editor, field, next)}};
    }
    return out;
}
}
