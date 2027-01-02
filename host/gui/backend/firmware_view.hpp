#pragma once
// What the Firmware page and its dialog show, as maps for QML. Pure: everything it knows is passed in.
#include "hand_over.hpp"

#include "drivelink/update/updater.hpp"
#include <QVariantList>
#include <QVariantMap>
#include <string>
#include <vector>

namespace drivelink::gui {

// The text of an error of host/update as a sentence of its own.
QString sentence(QString value);

// {version, published, changelog, withdrawn, installed, label, tone}. `plan` is none without a device, or when the
// version has no firmware for it.
QVariantMap versionRow(const update::IndexVersion &entry, const update::Device *device, const update::Plan *plan);

// {version, verdict, badge, badgeTone, headline, tone, findings: [{text, tone}], steps: [{text, erases, command, byUser, kind}], size,
// canLeaveAuxes, needsApp}.
QVariantMap planView(const update::Plan &plan, const update::Device &device);

// Rows of the card Boards: {title, detail, version, tone}.
QVariantList boardRows(const update::Device &device);

// One installation, from its confirmation to its result.
struct FirmwareJob {
    enum class State { Downloading, Leaving, Running, Done, HeldBack, Kept, WentBack, Cancelled, Failed };
    State state = State::Downloading;
    update::Plan plan;
    QString before;     // the version that the main had
    bool older = false; // a device that could only be updated
    // The step that runs, and how far it is.
    size_t step = 0;
    update::MethodProgress progress;
    bool stopping = false;
    update::RunResult result;
    UpdateFailure failure;
    bool changed = false; // a step had begun to write when it failed

    bool active() const { return state <= State::Running; }
};
// For UpdateDialog (`update`). `confirm` is why the running build can't be kept or left now; empty when it can.
QVariantMap jobView(const FirmwareJob &job, const QString &confirm);

} // namespace drivelink::gui
