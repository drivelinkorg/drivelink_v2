#pragma once
// What the Firmware page and its dialog show, as maps for QML. Pure: everything it knows is passed in.
#include "hand_over.hpp"

#include "drivelink/update/updater.hpp"
#include <QVariantList>
#include <QVariantMap>
#include <memory>
#include <string>
#include <vector>

namespace drivelink::gui {

// The text of an error of host/update as a sentence of its own.
QString sentence(QString value);

// {version, published, changelog, withdrawn, installed, label, tone}. `plan` is none without a device, or when the
// version has no firmware for it.
QVariantMap versionRow(const update::IndexVersion &entry, const update::Device *device, const update::Plan *plan);

// The version that a plan installs. One of files alone has none of its own, so it is that of its first file.
QString planVersion(const update::Plan &plan);

// {version, verdict, badge, badgeTone, headline, tone, findings: [{text, tone}], steps: [{text, erases, command, byUser, kind}], size,
// canLeaveAuxes, needsApp, files, needsTrust, items: [{label, from, to}]}.
QVariantMap planView(const update::Plan &plan, const update::Device &device);

// Rows of the card Boards: {title, detail, version, tone}.
QVariantList boardRows(const update::Device &device);

// A file of this computer for one controller.
inline constexpr int kMainFile = -1;
struct ChosenFile {
    QString name;
    uint64_t serial = 0; // of its reading; the result of an earlier one is dropped
    bool reading = false;
    UpdateFailure failure;
    std::shared_ptr<const update::FirmwarePackage> package;
};
// {controller, title, installed, name, version, state: "", "reading", "failed" or "ready", error}.
QVariantMap fileRow(const update::Device &device, int controller, const ChosenFile *file);

// One installation, from its confirmation to its result.
struct FirmwareJob {
    enum class State { Downloading, Leaving, Running, Done, HeldBack, Kept, WentBack, Cancelled, Failed };
    State state = State::Downloading;
    update::Plan plan;
    QString before;     // the version that the main had
    std::string before_build;
    std::string new_build; // once the device showed it unconfirmed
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
