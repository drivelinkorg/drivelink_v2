#pragma once
#include "layout_hardware.hpp"
#include <drivelink/aux_update.hpp>
#include <QString>
#include <QVariantMap>
#include <memory>
#include <optional>

namespace drivelink::gui {
using AuxUpdateState=protocol::defs::AuxUpdateState;

// One aux update run by this GUI. The library's auxUpdate() runs it on the
// service executor and the backend copies each status here; auxUpdateView()
// turns it into what the dialog draws. Pure and tested.
struct AuxUpdateJob {
    enum class Phase {
        Running,  // `status` says how far it is
        Done,     // the new app answered
        Aborted,  // the user cancelled it
        Failed    // anything else; `message` says why
    };
    Phase phase=Phase::Running;
    std::shared_ptr<const AuxImage> image;
    QString fileName, label;              // the image file, the aux node's label
    protocol::aux_update::NodeRef node;
    QString deviceId,mainVersion;         // the main controller's
    bool mismatch=false;                  // installed although the versions differ
    AuxUpdateStatus status;               // the last one of this update (Idle before the first)
    AuxUpdateState reached=AuxUpdateState::Entering; // the last active state: where it stopped
    bool erased=false;                    // the aux has no app: this update, or the one it goes on with, erased it
    bool cancelRequested=false;
    bool interrupted=false;               // the connection closed under it: nothing was aborted
    bool unconfirmed=false;               // it ended, but the device may still hold it: ABORT got no answer
    QString message;
    bool active() const { return phase==Phase::Running; }
    // Takes a status of this update.
    void note(const AuxUpdateStatus &);
};
// What QML draws, with the keys the firmware update's otaView() uses:
// {visible, phase, active, title, headline, tone, fileName, size, versions,
//  target, sha, steps[{label,state,detail}], progress (0..1 or -1), percent,
//  progressLabel, note, details, canAbort, canClose, canCopy, canRetry}. The
// note of an ended update says what became of the aux and what to do next.
// phase is the device's state name while it runs (auxUpdateStateName; `stage`
// is the same in words), then done, aborted or failed.
QVariantMap auxUpdateView(const AuxUpdateJob &);

// "STM32F411 · WeAct Black Pill · I2C 400 kHz": what the image is built for.
QString auxTargetText(const protocol::aux_update::Target &);
// Why an update ended in an exception. `status` is its last one: an update
// that ended in the device's Error state says why there.
QString auxFailureText(const Error &, const AuxUpdateStatus &status);
// The device runs a ROM recovery of an aux (aux-recover), or stopped in one.
// The GUI doesn't start or continue those: an unfinished one is only aborted.
bool auxIsRecovery(const AuxUpdateStatus &);
// The chosen image before the update starts: {ok, problem, label, fileName,
// size, version, versions, target, sha, mismatch, resume}. `unfinished` is an
// active update on the device: only its own image goes on with it, and none
// with a recovery.
QVariantMap auxImageView(const AuxImage &, const QString &fileName, const QString &label, const DeviceInfo &main,
                         const std::optional<AuxUpdateStatus> &unfinished);

// The running aux nodes: instances whose type attaches an aux to a bus in the
// planning catalogue, as the device describes it. With `staged`, also those
// only in the pending layout.
std::vector<InstanceKey> auxNodes(const PlanningCatalogue &, const DeviceSnapshot &, bool staged=false);

// The Aux page's list and update card.
struct AuxCardFacts {
    std::shared_ptr<const DeviceSnapshot> snapshot;
    std::vector<InstanceKey> nodes;        // running and staged
    std::optional<AuxUpdateStatus> status; // the device's last update; none until read
    bool own=false;                        // this window runs it
    bool aborting=false;                   // an ABORT was accepted and the loop has not let go yet
    QString updateBlocked;                 // why Update… is off
    QString actionBlocked;                 // why Continue… and Abort are off
};
// {rows[{key, label, conditions, staged, pending}], updateBlocked, actionBlocked, unfinished
//  ({} or {key, label, recovery, state, text, progress}), lastProblem}
QVariantMap auxCardView(const AuxCardFacts &);
} // namespace drivelink::gui
