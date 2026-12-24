#pragma once
// The Aux page's detail of one aux controller: its live status, the board it
// reports and the instances on its channels. The status decodes link.aux
// signals by their generated ids: the one module type the backend knows
// (aux_controller/D-52). Pure and tested.
#include "layout_hardware.hpp"
#include "live_model.hpp"
#include <drivelink/planning.hpp>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

namespace drivelink::gui {
// What link.aux's last_refusal (kind << 8 | reason) means; empty for 0.
QString auxRefusalText(uint32_t refusal);

// The board of the aux's last HELLO, from the live sample: none before a
// HELLO or without a fresh sample.
std::optional<PlanningBoardIdentity> auxReportedBoard(InstanceKey node, const LivePlan *, const LiveValues *);
// The entry of `choices` (auxBoardChoices) for the reported board; 0 when the
// GUI's table has no such board, its hash differs or it doesn't fit the bus.
int auxBoardChoice(const std::optional<PlanningBoardIdentity> &reported, const QVariantList &choices);

// The Status card: {state, tone ("ok", "pending", "fault" or "neutral"),
// rows[{key, label, value}], reported (auxBoardChoice), reportedName}. A
// value is empty until its sample arrives; what only a HELLO tells stays
// empty before one.
QVariantMap auxStatusView(const DeviceSnapshot &, InstanceKey node, const LivePlan *, const LiveValues *,
                          const QVariantList &boardChoices);

// The names of an instance's active conditions, comma separated.
QString activeConditions(const DeviceSnapshot &, InstanceKey);
// Why the aux runs at default drive levels, while its warning is active; else empty.
QString auxDriveNote(const DeviceSnapshot &, InstanceKey);
// The instances wired to the node, running and staged: {key, label, typeName,
// health, healthText, pending, conditions}. A staged wiring counts, not the
// running one it replaces.
QVariantList auxChannels(const DeviceSnapshot &, InstanceKey node);
} // namespace drivelink::gui
