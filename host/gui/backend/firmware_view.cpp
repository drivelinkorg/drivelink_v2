#include "firmware_view.hpp"

#include "drivelink/update/version.hpp"
#include <QCoreApplication>
#include <algorithm>
#include <filesystem>
#include <optional>
#include <tuple>
#include <utility>

namespace drivelink::gui {
namespace {
namespace up = update;
using State = FirmwareJob::State;

const QString kOk = QStringLiteral("ok"), kInfo = QStringLiteral("info"), kPending = QStringLiteral("pending"),
              kFault = QStringLiteral("fault");

QString tr(const char *text) { return QCoreApplication::translate("Firmware", text); }
QString text(const std::string &value) { return QString::fromStdString(value); }
// The rules know an aux only by its number.
QString withLabel(const up::Device &device, const std::optional<uint8_t> &aux, const std::string &value)
{
    const auto *const node = aux ? device.aux(*aux) : nullptr;
    return !node || node->label.empty() ? sentence(text(value)) : text(node->label) + QStringLiteral(": ") + text(value);
}

std::pair<QString, QString> badgeOf(const up::Plan &plan)
{
    switch (plan.assessment.verdict) {
    case up::Verdict::Fits: return {tr("Fits"), kOk};
    case up::Verdict::FitsWithNote: return {tr("Fits, with a note"), kOk};
    case up::Verdict::NeedsFirst: return {tr("Needs a step first"), kPending};
    case up::Verdict::Refused: break;
    }
    return {tr("Doesn't fit"), kFault};
}

bool offersLeavingAuxes(const up::Plan &plan)
{
    return std::ranges::any_of(plan.steps, [](const up::Step &step) { return step.byUser() && step.aux; });
}

// Files of the user alone, without a version of a list.
bool ofFiles(const up::Plan &plan) { return plan.version.empty(); }

QString headlineOf(const up::Plan &plan)
{
    if (plan.refused()) {
        return ofFiles(plan) ? tr("These files can't be installed on this device.") : tr("This version can't be installed on this device.");
    }
    if (plan.upToDate()) {
        return tr("The device has this version.");
    }
    if (plan.usersStep()) {
        return tr("Something has to be done first.");
    }
    if (ofFiles(plan)) {
        return plan.assessment.verdict == up::Verdict::FitsWithNote ? tr("The files fit. Read the notes first.") : tr("The files fit this device.");
    }
    return plan.assessment.verdict == up::Verdict::FitsWithNote ? tr("This version fits. Read the notes first.")
                                                                : tr("This version fits this device.");
}
QString toneOf(const up::Plan &plan)
{
    return plan.refused() ? kFault : plan.usersStep() ? kPending : plan.upToDate() ? kInfo : kOk;
}

QString stepLabel(const up::Plan &plan, const up::Step &step)
{
    switch (step.kind) {
    case up::StepKind::Download: return tr("Download and check");
    case up::StepKind::Backup: return tr("Save the configuration");
    case up::StepKind::Install: break;
    default: return text(step.text);
    }
    return step.item && step.aux ? tr("Install on aux %1").arg(text(plan.items.at(*step.item).label))
                                 : tr("Install on the main controller");
}

// The fixed words of host/update's methods.
QString phaseLabel(const std::string &phase)
{
    if (phase == "download") {
        return tr("Downloading");
    }
    if (phase == "write" || phase == "receiving") {
        return tr("Writing");
    }
    if (phase == "erasing" || phase == "entering") {
        return tr("Erasing");
    }
    if (phase == "restart" || phase == "starting") {
        return tr("Waiting for the restart");
    }
    return phase == "verifying" ? tr("Checking") : tr("Working");
}

QString pathText(const std::filesystem::path &path)
{
    return QString::fromStdU16String(std::filesystem::path(path).make_preferred().u16string());
}

struct Outcome {
    QString title, headline, tone, explanation;
};
Outcome outcomeOf(const FirmwareJob &job)
{
    const auto version = planVersion(job.plan);
    switch (job.state) {
    case State::Downloading:
    case State::Leaving:
    case State::Running: return {tr("Installing %1").arg(version), {}, {}, {}};
    case State::Done: return {tr("Installed %1").arg(version), tr("Everything is installed and was checked."), kOk, {}};
    case State::HeldBack:
        return {tr("Keep %1?").arg(version), tr("The new firmware runs, but something of the configuration was lost."), kPending,
                sentence(job.failure.text) + QStringLiteral(". ") +
                    (job.before.isEmpty() ? tr("Keep the new firmware and complete the configuration, or go back. Until you keep it, a restart goes back too.")
                                          : tr("Keep the new firmware and complete the configuration, or go back to %1. Until you keep it, a restart goes back too.")
                                                .arg(job.before))};
    case State::Kept:
        return {tr("Installed %1").arg(version), tr("The new firmware stays. Its configuration isn't complete yet."), kPending,
                job.older ? tr("Motors, encoders and servos need their hardware units: open Layout and use Auto-assign all. A BNO055 "
                               "needs its bus, which you set by hand there. Then save and reboot.")
                          : tr("Look at the configuration in Layout, then save and reboot.")};
    case State::WentBack:
        return {tr("The device went back"), tr("It runs its firmware from before."), kInfo, {}};
    case State::Cancelled:
        return {tr("Cancelled"), job.changed ? tr("The installation was stopped.") : tr("Nothing was installed."), kInfo, job.failure.next};
    case State::Failed: break;
    }
    return {tr("Installation failed"), job.changed ? tr("The installation stopped before its end.") : tr("Nothing was installed."), kFault,
            sentence(job.failure.text) + (job.failure.next.isEmpty() ? QString() : QStringLiteral("\n") + job.failure.next)};
}

// The steps of the program, with what was verified.
QVariantList stepRows(const FirmwareJob &job)
{
    QVariantList rows;
    for (size_t i = 0; i < job.plan.steps.size(); ++i) {
        const auto &step = job.plan.steps[i];
        if (step.byUser()) {
            continue;
        }
        QString state = QStringLiteral("pending");
        QString detail;
        const auto done = std::ranges::find(job.result.done, i, &up::StepResult::step);
        if (done != job.result.done.end()) {
            state = QStringLiteral("pass");
            detail = text(done->verified);
        } else if (step.kind == up::StepKind::Download && job.state != State::Downloading && (job.state <= State::Kept || job.changed)) {
            state = QStringLiteral("pass");
        } else if (job.active() && i <= job.step) { // the results come with the last step
            state = i == job.step ? QStringLiteral("active") : QStringLiteral("pass");
        } else if (i == job.step && job.state == State::Failed) {
            state = QStringLiteral("fail");
        } else if (i == job.step && job.state == State::HeldBack) {
            detail = tr("Not confirmed yet");
        } else if (i == job.step && job.state == State::Kept) {
            state = QStringLiteral("pass");
        }
        rows.append(QVariantMap{{"label", stepLabel(job.plan, step)}, {"detail", detail}, {"state", state}});
    }
    return rows;
}
} // namespace

// The library's messages begin like the rest of a line in a terminal.
QString sentence(QString value)
{
    if (!value.isEmpty()) {
        value[0] = value[0].toUpper();
    }
    return value;
}

QVariantMap versionRow(const up::IndexVersion &entry, const up::Device *device, const up::Plan *plan)
{
    const bool installed = device && device->info.firmware_version == entry.version;
    QString label;
    QString tone = kInfo;
    if (entry.withdrawn) {
        label = installed ? tr("Installed, withdrawn") : tr("Withdrawn");
        tone = kFault;
    } else if (installed) {
        label = tr("Installed");
    } else if (device && !plan) {
        label = tr("No firmware for this board");
    } else if (plan) {
        std::tie(label, tone) = badgeOf(*plan);
    }
    return {{"version", text(entry.version)}, {"published", text(entry.published).left(10)}, {"changelog", text(entry.changelog).trimmed()},
            {"withdrawn", entry.withdrawn.has_value()}, {"installed", installed}, {"label", label}, {"tone", tone}};
}

QString planVersion(const up::Plan &plan)
{
    return text(plan.version.empty() && !plan.items.empty() ? plan.items.front().firmware.record.version : plan.version);
}

QVariantMap fileRow(const up::Device &device, int controller, const ChosenFile *file)
{
    const auto *const node = controller == kMainFile ? nullptr : device.aux(uint8_t(controller));
    const auto installed = node ? node->installed.version : device.info.firmware_version;
    QVariantMap row{{"controller", controller}, {"title", node ? text(node->label) : tr("Main controller")},
                    {"installed", text(installed)}, {"state", QString()}};
    if (file) {
        row["name"] = file->name;
        row["state"] = file->reading ? QStringLiteral("reading") : file->package ? QStringLiteral("ready") : QStringLiteral("failed");
        row["error"] = QString(sentence(file->failure.text) + QLatin1Char('\n') + file->failure.next).trimmed();
        row["version"] = file->package ? text(file->package->record.version) : QString();
    }
    return row;
}

QVariantMap planView(const up::Plan &plan, const up::Device &device)
{
    QVariantList findings;
    for (const auto &finding : plan.assessment.findings) {
        // The user's steps have the same text.
        if (finding.level == up::Verdict::NeedsFirst && !plan.refused()) {
            continue;
        }
        findings.append(QVariantMap{{"text", withLabel(device, finding.aux, finding.text)}, {"tone", finding.level == up::Verdict::Refused ? kFault : kInfo}});
    }
    for (const auto &note : plan.notes) {
        findings.append(QVariantMap{{"text", text(note)}, {"tone", kInfo}});
    }
    QVariantList steps;
    for (const auto &step : plan.steps) {
        steps.append(QVariantMap{{"text", withLabel(device, step.byUser() ? step.aux : std::nullopt, step.text)},
                                 {"erases", text(step.erases)}, {"command", text(step.command)},
                                 {"byUser", step.byUser()}, {"kind", QString::fromLatin1(up::stepName(step.kind))}});
    }
    qulonglong size = 0;
    QVariantList items;
    for (const auto &item : plan.items) {
        size += item.download ? item.download->size : 0;
        const auto *const node = item.aux ? device.aux(*item.aux) : nullptr;
        items.append(QVariantMap{{"label", item.aux ? text(item.label) : tr("Main controller")},
                                 {"from", text(node ? node->installed.version : device.info.firmware_version)},
                                 {"to", text(item.firmware.record.version)}});
    }
    const auto *const first = plan.usersStep();
    const auto [badge, badge_tone] = badgeOf(plan);
    return {{"version", planVersion(plan)}, {"files", ofFiles(plan)}, {"needsTrust", plan.usesFiles()}, {"items", items}, {"verdict", QString::fromLatin1(up::verdictName(plan.assessment.verdict))},
            {"badge", badge}, {"badgeTone", badge_tone}, {"headline", headlineOf(plan)}, {"tone", toneOf(plan)}, {"findings", findings}, {"steps", steps}, {"size", size},
            {"from", text(device.info.firmware_version)}, {"canBackUp", !device.info.update_only},
            {"canLeaveAuxes", offersLeavingAuxes(plan)}, {"needsApp", first && first->kind == up::StepKind::UpdateApp}};
}

QVariantList boardRows(const up::Device &device)
{
    const auto &info = device.info;
    QVariantList rows{QVariantMap{{"title", info.name.empty() ? tr("Main controller") : text(info.name)},
                                  {"detail", info.image.empty() ? tr("Main controller") : tr("Main controller · %1").arg(text(info.image))},
                                  {"version", text(info.firmware_version)}, {"tone", info.update_only ? kPending : kInfo}}};
    for (const auto &node : device.auxes) {
        const auto &version = node.installed.version;
        const bool fits = !version.empty() && up::sameNumbers(version, info.firmware_version);
        rows.append(QVariantMap{{"title", text(node.label)},
                                {"detail", version.empty() ? tr("Aux · doesn't answer")
                                           : node.bootloader ? tr("Aux · in its bootloader") : fits ? tr("Aux") : tr("Aux · another version, which blocks ARM")},
                                {"version", text(version)}, {"tone", fits && !node.bootloader ? kInfo : kPending}});
    }
    return rows;
}

QVariantMap jobView(const FirmwareJob &job, const QString &confirm)
{
    const auto outcome = outcomeOf(job);
    const auto &progress = job.progress;
    const bool measured = job.active() && progress.size != 0;
    const double part = measured ? double(progress.done) / double(progress.size) : 0;
    const bool waits = progress.phase == "restart"; // the image is complete: stopping now would only leave it unconfirmed
    const bool held = job.state == State::HeldBack;
    QString note;
    if (!job.result.backup.empty()) {
        note = tr("The configuration from before is in %1").arg(pathText(job.result.backup));
    } else if (job.state == State::Running) {
        note = tr("Keep the device connected and powered. DISARM has no link until the installation ends; the device refuses ARM meanwhile.");
    }
    return {{"visible", true}, {"active", job.active()}, {"title", outcome.title}, {"headline", outcome.headline}, {"tone", outcome.tone},
            {"explanation", outcome.explanation}, {"steps", stepRows(job)},
            {"phase", measured ? QStringLiteral("measured") : QString()}, {"progress", job.active() ? part : -1.0}, {"percent", int(part * 100)},
            {"progressLabel", job.stopping ? tr("Stopping") : job.state == State::Leaving ? tr("Handing over the link") : phaseLabel(progress.phase)},
            {"note", note}, {"canAbort", job.active() && job.state != State::Leaving && !job.stopping && !waits},
            {"canCopy", job.state == State::Failed || !job.result.backup.empty()},
            {"details", QStringList{outcome.title, outcome.headline, outcome.explanation, note}.join('\n').trimmed()},
            {"heldBack", held}, {"confirmBlocked", held ? confirm : QString()}, {"canComplete", job.state == State::Kept}};
}

} // namespace drivelink::gui
