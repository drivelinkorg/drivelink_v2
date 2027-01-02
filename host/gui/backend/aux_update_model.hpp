#pragma once
#include "layout_hardware.hpp"
#include <drivelink/aux_update.hpp>
#include <QString>
#include <QVariantMap>
#include <memory>
#include <optional>

namespace drivelink::gui {
using AuxUpdateState=protocol::defs::AuxUpdateState;

// The device runs a ROM recovery of an aux (aux-recover), or stopped in one.
bool auxIsRecovery(const AuxUpdateStatus &);
// The running aux nodes: instances whose type attaches an aux to a bus in the
// planning catalogue, as the device describes it. With `staged`, also those
// only in the pending layout.
std::vector<InstanceKey> auxNodes(const PlanningCatalogue &, const DeviceSnapshot &, bool staged=false);

// The Aux page's list and update card.
struct AuxCardFacts {
    std::shared_ptr<const DeviceSnapshot> snapshot;
    std::vector<InstanceKey> nodes;        // running and staged
    std::optional<AuxUpdateStatus> status; // the device's last update; none until read
    bool aborting=false;                   // an ABORT was accepted and the loop has not let go yet
    QString actionBlocked;                 // why Abort is off
};
// {rows[{key, label, conditions, staged, pending}], actionBlocked, unfinished
//  ({} or {key, label, recovery, state, text, progress}), lastProblem}
QVariantMap auxCardView(const AuxCardFacts &);
} // namespace drivelink::gui
