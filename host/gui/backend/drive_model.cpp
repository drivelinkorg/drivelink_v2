#include "drive_model.hpp"
#include <QCoreApplication>
#include <algorithm>

namespace drivelink::gui {
namespace {
namespace hw = hwcaps;

QString tr(const char *text) { return QCoreApplication::translate("DriveModel", text); }

QString valueText(const hw::DriveLevelDesc &level) {
    return level.rated_mhz ? tr("%1 MHz").arg(level.rated_mhz) : tr("~%1 mA").arg(level.current_ma);
}
QString clockText(uint32_t hz) { return tr("%1 MHz").arg(QString::number(hz / 1e6, 'g', 6)); }

// The words and values of one drive setting on the pins it can apply to.
struct Setting {
    const ModelItem &item;
    // The chip that has the pin; nullptr while its board isn't known.
    const hw::Mcu *mcu = nullptr;
    QString unknown;                  // why it isn't, for the note
    hw::PinFunction function = hw::PinFunction::None;
    uint8_t shown_pin = hw::kNoPin;   // the pin the row shows
    uint8_t running_pin = hw::kNoPin;
    uint32_t clock_hz = 0;

    QString name(uint32_t level) const { return formatValue(item, level); }
    QString name(const hw::DriveLevelDesc &level) const { return name(uint32_t(level.level)); }

    QVariantMap describe(uint32_t bits) const {
        if (!mcu) { return {{"note", unknown}}; }
        const auto drive = pinDrive(*mcu, shown_pin, function, clock_hz);
        QVariantList choices{QVariantMap{{"value", 0}, {"name", drive.automatic
            ? tr("%1 · %2").arg(name(0), name(*drive.automatic)) : name(0)}}};
        // The firmware accepts a level only if the running and the staged pin have it.
        const auto running = pinDrive(*mcu, running_pin, function).levels;
        for (const auto *level : drive.levels) {
            if (std::ranges::find(running, level) == running.end()) { continue; }
            choices << QVariantMap{{"value", int(level->level)}, {"name", tr("%1 · %2").arg(name(*level), valueText(*level))}};
        }
        if (shown_pin == hw::kNoPin) { return {{"choices", choices}}; }

        const auto chosen = std::ranges::find_if(drive.levels, [&](const auto *level) { return uint32_t(level->level) == bits; });
        QString note, warning;
        if (bits && chosen == drive.levels.end()) {
            warning = tr("The pin has no level %1").arg(name(bits));
        }
        const auto *level = bits ? (chosen == drive.levels.end() ? nullptr : *chosen) : drive.automatic;
        if (level && ratedBelowClock(drive, *level, clock_hz)) {
            warning = tr("%1 is rated %2, below the running %3 clock").arg(name(*level), valueText(*level), clockText(clock_hz));
        }
        if (drive.automatic) {
            const auto automatic = tr("auto: %1 (%2)").arg(name(*drive.automatic), valueText(*drive.automatic));
            note = bits && level ? tr("%1: %2 · %3").arg(name(*level), valueText(*level), automatic) : automatic;
            if (drive.follows_clock) {
                note += clock_hz ? tr(" at the running %1 clock").arg(clockText(clock_hz)) : tr(" · bus clock not known yet");
            }
        }
        return {{"choices", choices}, {"note", note}, {"warning", warning}};
    }
};

// Any pin of the aux: the new session makes it drop its configuration.
QString restartNotice() {
    return tr("Changing a drive level of this aux's pins restarts its link. A servo held by hold_park gets no pulses "
              "until the link is back, so its load can move.");
}

uint8_t pinOf(const ModelInstance *entry, uint16_t id) {
    if (!entry) { return hw::kNoPin; }
    const auto it = entry->params.find(id);
    return it == entry->params.end() ? hw::kNoPin : uint8_t(valueBits(it->second));
}

// What an aux on this bus drives there: SPI's MISO, or I2C's two lines.
bool servesLink(hw::PinFunction role, hw::LinkTransport transport) {
    return (role == hw::PinFunction::SpiMiso) == (transport == hw::LinkTransport::SpiSlave);
}
}

std::optional<InstanceKey> driveBus(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, InstanceKey node) {
    const auto type = catalogue.types.find(node.first);
    if (type == catalogue.types.end()) { return {}; }
    if (type->second.clock_signal_id != hw::kNoParamId) { return node; }
    const auto *entry = pendingEntry(snapshot, node);
    return entry && !type->second.link_drives.empty() ? attachedBus(type->second, *entry) : std::nullopt;
}

bool storeClocks(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, const LivePlan &plan, const LiveValues &live, BusClocks &clocks) {
    bool changed = false;
    for (const auto &ref : plan.refs) {
        const auto type = catalogue.types.find(ref.type);
        if (type == catalogue.types.end() || type->second.clock_signal_id != ref.item ||
            !snapshot.pending.contains({ref.type, ref.instance})) { continue; }
        const auto hz = sampledValue(&plan, &live, ref);
        if (!hz) { continue; }
        auto &clock = clocks[{ref.type, ref.instance}];
        changed = changed || clock != *hz;
        clock = *hz;
    }
    return changed;
}

void pruneClocks(const DeviceSnapshot &snapshot, BusClocks &clocks) {
    std::erase_if(clocks, [&](const auto &clock) { return !snapshot.pending.contains(clock.first); });
}

DriveView driveView(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot, const HardwareEditor &editor,
                    InstanceKey key, const AuxDeclarations &declarations, const BusClocks &clocks) {
    DriveView out;
    const auto *running = configuredEntry(snapshot, key);
    const auto *entry = editor.entry ? editor.entry : running;
    if (!editor.main || !entry) { return out; }
    const auto &type = *editor.type;
    const auto bus = driveBus(catalogue, snapshot, key);
    const auto bus_type = bus ? catalogue.types.find(bus->first) : catalogue.types.end();
    if (bus && bus_type != catalogue.types.end() && bus_type->second.clock_signal_id != hw::kNoParamId &&
        notRunning(snapshot, *bus).isEmpty()) {
        out.clock = Ref{bus->first, bus->second, bus_type->second.clock_signal_id};
    }
    const auto clock = bus ? clocks.find(*bus) : clocks.end();
    const uint32_t clock_hz = clock == clocks.end() ? 0 : clock->second;
    // A mismatch is about the aux's own pins only; the bus and nrst are on the main.
    const auto unknown = editor.known_mismatch ? tr("The aux reports another board than it should have, so its levels aren't described")
        : editor.remote && !editor.aux ? editor.blocked : tr("Choose the aux's board to see what the levels mean");
    const auto describe = [&](uint16_t id, const hw::Board *board, hw::PinFunction function, uint8_t shown, uint8_t running_pin) {
        const auto bits = entry->params.find(id);
        if (!editor.entry || bits == entry->params.end()) { return; }
        const Setting setting{type.config.items.at(id), board ? board->mcu : nullptr, unknown, function, shown, running_pin, clock_hz};
        out.details[itemKey(key.first, key.second, id)] = setting.describe(valueBits(bits->second));
    };
    for (const auto &pin : type.pins) {
        if (pin.drive_param_id == hw::kNoParamId) { continue; }
        out.rows.beside[pin.param_id] = pin.drive_param_id;
        if (editor.remote) { out.notice = restartNotice(); }
        describe(pin.drive_param_id, editor.remote ? editor.board : editor.main, pin.function, pinOf(entry, pin.param_id), pinOf(running, pin.param_id));
    }
    if (type.link_drives.empty()) { return out; }
    out.notice = restartNotice();
    // The bus's transport, else the board's on a bus that takes either (pin_drive/D-32).
    const auto *board = declaredBoard(*entry, declarations);
    const auto wired = attachedBus(type, *entry);
    const auto wired_type = wired ? catalogue.types.find(wired->first) : catalogue.types.end();
    auto transport = wired_type == catalogue.types.end() ? std::nullopt : busLinkTransport(wired_type->second);
    if (!transport && board) { transport = board->link_transport; }
    for (const auto &role : type.link_drives) {
        if (transport && !servesLink(role.function, *transport)) { out.rows.hidden.insert(role.param_id); continue; }
        out.rows.roles.insert(role.param_id);
        const auto pin = board ? hw::linkPin(*board, role.function) : hw::kNoPin;
        describe(role.param_id, editor.known_mismatch ? nullptr : board, role.function, pin, pin);
    }
    return out;
}
}
