#pragma once
// The drive settings of an instance's output pins and link roles: which rows
// show them, what their levels mean on the board, and the bus clock `auto` and
// the ratings follow. Every rule comes from the planning catalogue and the
// board tables, never from a type name. Pure and tested.
#include "layout_hardware.hpp"
#include "live_model.hpp"

namespace drivelink::gui {

// The real clock each bus reported (`clock_signal_id`). It is fixed once the
// bus runs, so a value holds until the next boot (pin_drive/D-33).
using BusClocks = std::map<InstanceKey, uint32_t>;

// The bus whose clock the node's drive levels follow: itself, or for an aux the
// bus it is wired to in the pending layout.
std::optional<InstanceKey> driveBus(const PlanningCatalogue &, const DeviceSnapshot &, InstanceKey node);
// Keep the clocks of a sample, but not of a bus that left the pending layout and
// still runs. True when one changed.
bool storeClocks(const PlanningCatalogue &, const DeviceSnapshot &, const LivePlan &, const LiveValues &, BusClocks &);
// Drop the clocks of buses that left the pending layout.
void pruneClocks(const DeviceSnapshot &, BusClocks &);

struct DriveView {
    DriveRows rows;
    // Per item key of a drive setting: {choices, note, warning}.
    QVariantMap details;
    // What a change here does to the aux the pins are on; empty for the main's pins.
    QString notice;
    // The signal with the real clock the levels follow, while its bus runs.
    std::optional<Ref> clock;
};
// Empty on a device the catalogue doesn't describe: its settings stay plain rows
// (pin_drive/D-34). An instance staged for removal keeps its rows, without details.
DriveView driveView(const PlanningCatalogue &, const DeviceSnapshot &, const HardwareEditor &, InstanceKey,
                    const AuxDeclarations &, const BusClocks &);

}
