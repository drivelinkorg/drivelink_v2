#include "firmware_updater.hpp"

#include "app_updater.hpp"
#include "connection.hpp"
#include "drivelink/update/error.hpp"
#include <QFileInfo>
#include <algorithm>
#include <chrono>
#include <exception>
#include <thread>

namespace drivelink::gui {
namespace {
using namespace std::chrono_literals;
namespace up = update;
using State = FirmwareJob::State;

// Names of the jobs.
const QString kInstall = QStringLiteral("firmware-install"), kRead = QStringLiteral("firmware-read"), kCache = QStringLiteral("firmware-cache");
const QString kFiles = QStringLiteral("files"); // the channel that isn't one
constexpr qint64 kFreshSeconds = 3600;

QString listJob(up::Channel channel) { return QStringLiteral("firmware-list-") + QLatin1String(up::channelName(channel)); }

// What a job brings back.
template <class T> struct Outcome {
    std::optional<T> value;
    UpdateFailure failure;
};
template <class Work> auto attempt(const Work &work) -> Outcome<std::invoke_result_t<Work>>
{
    try {
        return {work(), {}};
    } catch (const std::exception &) {
        return {{}, updateFailure(std::current_exception())};
    }
}

class LibraryFirmware : public FirmwareSource {
public:
    explicit LibraryFirmware(const QString &version) : m_app(up::ownApp(version.toStdString())) {}
    up::Listing list(up::Channel channel, const up::CancelCheck &cancelled) const override { return updater().list(channel, cancelled); }
    up::Plan plan(const up::Device &device, const up::Request &request, const up::Index *index) const override
    {
        return up::makePlan(m_app, device, request, index, up::methods());
    }
    up::FirmwarePackage open(const QString &path, const std::vector<up::Index> &lists) const override
    {
        up::KnownBuilds known{{}, m_app.version, m_app.speaks};
        for (const auto &list : lists) {
            known.indexes.push_back(&list);
        }
        return up::openFile(std::filesystem::path(path.toStdU16String()), known);
    }
    bool downloaded(const up::Plan &plan, const up::CancelCheck &cancelled) const override
    {
        const auto made = updater();
        return std::ranges::all_of(plan.items, [&](const up::Item &item) {
            return !item.download || made.cache().find(*item.download, cancelled).has_value();
        });
    }
    std::vector<up::FirmwarePackage> load(const up::Plan &plan, const up::RunOptions &options) const override
    {
        return updater().load(plan, options);
    }
    up::RunResult run(const up::Plan &plan, const std::vector<up::FirmwarePackage> &firmware, const up::Link &link,
                      const up::RunOptions &options) const override
    {
        return updater().run(plan, firmware, link, options);
    }

private:
    // Made for each call: a folder that can't be found is a failure like the others.
    up::Updater updater() const { return up::Updater(m_app); }
    const up::InstalledApp m_app;
};
} // namespace

struct FirmwareUpdater::Progress {
    std::mutex mutex;
    size_t step = 0;
    up::MethodProgress now;
    std::atomic<bool> cancelled = false;
};

std::shared_ptr<FirmwareSource> libraryFirmware(const QString &version)
{
    return std::make_shared<LibraryFirmware>(version);
}

FirmwareUpdater::FirmwareUpdater(LocalConnection &connection, QString settingsPath, QString version, std::shared_ptr<FirmwareSource> source,
                                 bool network, QObject *parent)
    : QObject(parent), m_connection(connection), m_path(std::move(settingsPath)), m_version(std::move(version)),
      m_source(std::move(source)), m_network(network), m_channel(updateChannel(m_path, m_version)), m_settingsChannel(m_channel)
{
    connect(&m_connection, &Connection::changed, this, &FirmwareUpdater::follow);
    connect(&m_connection, &LocalConnection::handedOver, this, &FirmwareUpdater::linkFree);
    connect(&m_progressTimer, &QTimer::timeout, this, [this] {
        if (m_job && m_progress) {
            const std::lock_guard lock(m_progress->mutex);
            m_job->step = m_progress->step;
            m_job->progress = m_progress->now;
        }
        emit jobChanged();
    });
}

FirmwareUpdater::~FirmwareUpdater()
{
    if (m_progress) {
        m_progress->cancelled = true;
    }
    for (const auto channel : {up::Channel::Release, up::Channel::Main}) {
        m_jobs.stop(listJob(channel));
    }
    m_jobs.stop(kCache);
}

// --- The list

QString FirmwareUpdater::channel() const
{
    return m_showsFiles ? kFiles : QString::fromLatin1(up::channelName(m_channel));
}

void FirmwareUpdater::setChannel(const QString &channel)
{
    if (channel == this->channel() || installing()) {
        return;
    }
    if (channel == kFiles) {
        m_showsFiles = true;
        m_mainOnly = false;
        showPlan();
        return;
    }
    const auto wanted = up::channelFromName(channel.toStdString());
    if (!wanted || *wanted == up::Channel::Dev) {
        return;
    }
    m_showsFiles = m_mainOnly = false;
    m_channel = *wanted;
    m_selected.clear();
    rebuild();
    fetch(false);
}

const up::Index *FirmwareUpdater::index() const
{
    const auto found = m_lists.find(m_channel);
    return found == m_lists.end() || !found->second.listing ? nullptr : &found->second.listing->index;
}

QVariantMap FirmwareUpdater::list() const
{
    const auto found = m_lists.find(m_channel);
    if (found == m_lists.end()) {
        return {{"state", QString()}};
    }
    const auto &kept = found->second;
    const QString state = kept.loading ? QStringLiteral("loading") : kept.none ? QStringLiteral("none")
                          : !kept.failure.text.isEmpty() ? QStringLiteral("failed") : kept.listing ? QStringLiteral("ready") : QString();
    QVariantMap map{{"state", state}, {"error", sentence(kept.failure.text)}, {"next", kept.failure.next}};
    if (kept.listing) {
        map["offline"] = QString::fromStdString(kept.listing->offline);
        map["published"] = QString::fromStdString(kept.listing->index.published).left(10);
    }
    return map;
}

void FirmwareUpdater::refresh()
{
    fetch(true);
}

void FirmwareUpdater::fetch(bool now)
{
    auto &kept = m_lists[m_channel];
    const bool fresh = kept.at.isValid() && kept.at.secsTo(m_now()) < kFreshSeconds && kept.failure.text.isEmpty();
    if (!m_network || kept.loading || (fresh && !now)) {
        emit changed();
        return;
    }
    kept.loading = true;
    emit changed();
    m_jobs.start(FileJobs::Read, listJob(m_channel), [source = m_source, channel = m_channel](const picker::Stopped &stopped) {
        return attempt([&] { return source->list(channel, stopped); });
    }, [this, channel = m_channel](Outcome<up::Listing> outcome) {
        auto &answered = m_lists[channel];
        answered.loading = false;
        answered.none = outcome.failure.code == up::Code::NoVersion;
        answered.failure = answered.none ? UpdateFailure{} : outcome.failure;
        if (outcome.value || answered.none) {
            answered.listing = std::move(outcome.value);
            // The kept list of before is no answer: asked again as soon as the page opens.
            answered.at = answered.listing && !answered.listing->offline.empty() ? QDateTime() : m_now();
        }
        rebuild();
    });
}

// --- The device

QVariantMap FirmwareUpdater::device() const
{
    const QString state = !m_target ? QStringLiteral("none") : m_reading ? QStringLiteral("reading")
                          : !m_deviceFailure.text.isEmpty() ? QStringLiteral("failed") : m_device ? QStringLiteral("ready")
                                                                                                  : QStringLiteral("waiting");
    return {{"state", state}, {"older", m_target && std::get<2>(*m_target)}, {"boards", m_device ? boardRows(*m_device) : QVariantList()},
            {"error", sentence(m_deviceFailure.text)}, {"next", m_deviceFailure.next}};
}

std::optional<FirmwareUpdater::Target> FirmwareUpdater::target() const
{
    if (m_connection.ready()) {
        return Target{m_connection.connectionSerial(), m_connection.snapshot()->generation, false};
    }
    return m_connection.olderDevice() ? std::optional(Target{m_connection.connectionSerial(), 0, true}) : std::nullopt;
}

void FirmwareUpdater::setShown(bool shown)
{
    if (shown == m_shown) {
        return;
    }
    m_shown = shown;
    if (!shown) {
        return;
    }
    // Chosen in Settings since the last time.
    if (const auto chosen = updateChannel(m_path, m_version); chosen != m_settingsChannel && !installing()) {
        m_settingsChannel = m_channel = chosen;
        m_showsFiles = false;
        m_selected.clear();
    }
    m_readWanted = true; // an aux can have changed without a restart of the main
    follow();
    rebuild();
    fetch(false);
}

void FirmwareUpdater::readAgain()
{
    m_readWanted = true;
    follow();
}

// Called for every change of the connection, so it does nothing without a reason.
void FirmwareUpdater::follow()
{
    if (m_job) {
        followJob();
    }
    // The link is given away: what the page shows stays.
    if (installing() || m_readingOlder) {
        return;
    }
    const auto now = target();
    const bool other = now != m_target;
    if (other) {
        m_target = now;
        m_device.reset();
        m_deviceFailure = {};
        m_reading = false;
        m_readWanted = now.has_value();
    }
    if (m_shown && m_target && m_readWanted && !m_reading) {
        readDevice();
    }
    const bool fault = m_connection.ready() && m_connection.armState() == 2;
    if (other) {
        rebuild();
    } else if (m_device && m_connection.ready() && m_device->fault != fault) {
        m_device->fault = fault; // it latched, or was acknowledged, after the device was read
        rebuild();
    } else if (const auto why = whyBlocked(); why != m_blocked) {
        m_blocked = why;
        emit changed();
    }
}

void FirmwareUpdater::readDevice()
{
    if (!m_target) {
        return;
    }
    const auto from = *m_target;
    if (std::get<2>(from)) {
        // Only host/update can talk to it, so nothing else may open the port meanwhile.
        if (m_connection.prepareHandOver()) {
            m_readWanted = false;
            m_reading = m_readingOlder = true;
            m_connection.handOver();
            emit changed();
        }
        return;
    }
    m_reading = m_connection.readForUpdate([self = QPointer(this), from](DeviceRead read) {
        if (self) {
            self->deviceRead(from, std::move(read));
        }
    });
    if (m_reading) {
        m_readWanted = false;
        emit changed();
    } // else it is armed or busy: follow() asks again
}

void FirmwareUpdater::readOlder()
{
    const auto from = m_target.value_or(Target{});
    m_jobs.start(FileJobs::Read, kRead, [link = m_connection.handOverLink()](const picker::Stopped & /*stopped*/) mutable {
        link.options.update_mode = true;
        auto read = attempt([&] {
            Session session(link.endpoint, link.options);
            Client client(session);
            return up::readDevice(client);
        });
        return DeviceRead{std::move(read.value), std::move(read.failure)};
    }, [this, from](DeviceRead read) {
        m_readingOlder = false;
        m_connection.takeBack(false);
        deviceRead(from, std::move(read));
    });
}

void FirmwareUpdater::deviceRead(const Target &from, DeviceRead read)
{
    if (m_target != from) {
        return; // of a device that is gone
    }
    m_reading = false;
    m_device = std::move(read.device);
    m_deviceFailure = std::move(read.failure);
    if (m_device) {
        keepFilesOf(*m_device);
    }
    rebuild();
}

// --- Files of this computer

QVariantList FirmwareUpdater::files() const
{
    QVariantList rows;
    if (!m_device) {
        return rows;
    }
    const auto add = [&](int controller) {
        const auto chosen = m_files.find(controller);
        rows.append(fileRow(*m_device, controller, chosen == m_files.end() ? nullptr : &chosen->second));
    };
    add(kMainFile);
    for (const auto &node : m_device->auxes) {
        add(node.installed.instance);
    }
    return rows;
}

// What was chosen for a device that restarted stays, and for another device nothing.
void FirmwareUpdater::keepFilesOf(const up::Device &device)
{
    const auto before = m_files.size();
    std::erase_if(m_files, [&](const auto &chosen) {
        return m_filesOf != device.info.device_id || (chosen.first != kMainFile && !device.aux(uint8_t(chosen.first)));
    });
    m_trusted = m_trusted && m_files.size() == before;
    m_filesOf = device.info.device_id;
}

void FirmwareUpdater::chooseFile(int controller, const QString &fileOrUrl)
{
    if (!m_device || installing() || (controller != kMainFile && !m_device->aux(uint8_t(controller)))) {
        return;
    }
    const auto path = chosenPath(fileOrUrl);
    // Named after this reading: another file can be chosen while a drive that hangs still holds the one before.
    const auto serial = ++m_fileSerial;
    const auto job = QStringLiteral("firmware-file-%1").arg(serial);
    ChosenFile file;
    file.name = QFileInfo(path).fileName();
    file.serial = serial;
    file.failure.text = path.isEmpty() ? tr("This isn't a file of this computer") : m_jobs.blocked(job);
    file.reading = file.failure.text.isEmpty();
    m_files[controller] = file;
    m_trusted = m_mainOnly = false; // both were about the files of before
    showPlan();
    if (!file.reading) {
        return;
    }
    std::vector<up::Index> lists;
    for (const auto &[channel, kept] : m_lists) {
        if (kept.listing) {
            lists.push_back(kept.listing->index);
        }
    }
    m_jobs.start(FileJobs::Read, job, [source = m_source, path, lists = std::move(lists)](const picker::Stopped & /*stopped*/) {
        return attempt([&] { return source->open(path, lists); });
    }, [this, controller, serial](Outcome<up::FirmwarePackage> outcome) {
        const auto chosen = m_files.find(controller);
        if (chosen == m_files.end() || chosen->second.serial != serial) {
            return; // removed, replaced, or of another device
        }
        chosen->second.reading = false;
        chosen->second.failure = std::move(outcome.failure);
        if (outcome.value) {
            chosen->second.package = std::make_shared<const up::FirmwarePackage>(std::move(*outcome.value));
        }
        showPlan();
    });
}

void FirmwareUpdater::removeFile(int controller)
{
    if (!installing() && m_files.erase(controller)) {
        m_trusted = m_mainOnly = false;
        showPlan();
    }
}

void FirmwareUpdater::setTrusted(bool on)
{
    if (on != m_trusted && !installing()) {
        m_trusted = on;
        m_blocked = whyBlocked();
        emit changed();
    }
}

QString FirmwareUpdater::filesBlocked() const
{
    if (!m_device) {
        return tr("Connect a device first.");
    }
    if (m_files.empty()) {
        return tr("Choose a file for a controller.");
    }
    if (std::ranges::any_of(m_files, [](const auto &chosen) { return chosen.second.reading; })) {
        return tr("Wait until the file is read.");
    }
    if (std::ranges::any_of(m_files, [](const auto &chosen) { return !chosen.second.package; })) {
        return tr("Choose another file in place of the one that can't be used, or remove it.");
    }
    return {};
}

// --- The plans

void FirmwareUpdater::rebuild()
{
    if (installing()) {
        return; // the plan that runs stays
    }
    m_rows.clear();
    m_plans.clear();
    ++m_rowsSerial;
    if (const auto *const versions = index()) {
        for (const auto &entry : versions->versions) {
            const up::Plan *plan = nullptr;
            if (m_device) {
                try {
                    plan = &m_plans.emplace(entry.version, m_source->plan(*m_device, {.version = entry.version}, versions)).first->second;
                } catch (const up::UpdateError &) { // NOLINT(bugprone-empty-catch): no firmware for this board, as the row says
                }
            }
            auto row = versionRow(entry, m_device ? &*m_device : nullptr, plan);
            const auto known = m_downloaded.find(entry.version);
            row["downloaded"] = plan && known != m_downloaded.end() && known->second;
            m_rows.append(row);
        }
        if (!versions->version(m_selected.toStdString())) {
            m_selected.clear();
        }
        if (m_selected.isEmpty() && m_device) {
            try { // the newest that fits
                m_selected = QString::fromStdString(m_source->plan(*m_device, {}, versions).version);
            } catch (const up::UpdateError &) { // NOLINT(bugprone-empty-catch): then the first one tells why
            }
        }
        if (m_selected.isEmpty() && !versions->versions.empty()) {
            m_selected = QString::fromStdString(versions->versions.front().version);
        }
    } else {
        m_selected.clear();
    }
    showPlan();
    lookInCache();
}

void FirmwareUpdater::lookInCache()
{
    if (m_plans.empty() || m_jobs.holds(kCache)) {
        return; // a job that runs looks again when it finds other rows
    }
    m_jobs.start(FileJobs::Read, kCache, [source = m_source, plans = m_plans](const picker::Stopped &stopped) {
        std::map<std::string, bool> found;
        for (const auto &[version, plan] : plans) {
            const auto here = attempt([&] { return !plan.items.empty() && source->downloaded(plan, stopped); });
            found[version] = here.value.value_or(false);
        }
        return found;
    }, [this, serial = m_rowsSerial](std::map<std::string, bool> found) {
        if (serial != m_rowsSerial) {
            lookInCache();
            return;
        }
        m_downloaded = std::move(found);
        for (auto &entry : m_rows) {
            auto row = entry.toMap();
            row["downloaded"] = m_downloaded[row["version"].toString().toStdString()];
            entry = row;
        }
        emit changed();
    });
}

void FirmwareUpdater::select(const QString &version)
{
    if (version == m_selected || installing()) {
        return;
    }
    m_selected = version;
    m_mainOnly = false; // it was about the other version
    showPlan();
}

void FirmwareUpdater::setBackup(bool on)
{
    if (on != m_backup && !installing()) {
        m_backup = on;
        showPlan();
    }
}

void FirmwareUpdater::setMainOnly(bool on)
{
    if (on != m_mainOnly && !installing()) {
        m_mainOnly = on;
        showPlan();
    }
}

void FirmwareUpdater::showPlan()
{
    m_plan.reset();
    m_planView = {};
    const auto *const versions = index();
    if (m_device && (m_showsFiles ? filesBlocked().isEmpty() : versions && !m_selected.isEmpty())) {
        up::Request request;
        if (m_showsFiles) {
            request.files_only = true;
            for (const auto &[controller, chosen] : m_files) {
                (controller == kMainFile ? request.main_file : request.aux_files[uint8_t(controller)]) = chosen.package;
            }
        } else {
            request.version = m_selected.toStdString();
        }
        request.main_only = m_mainOnly;
        request.backup = m_backup;
        try {
            m_plan = m_source->plan(*m_device, request, versions);
            m_planView = planView(*m_plan, *m_device);
        } catch (const up::UpdateError &error) {
            m_planView = {{"error", sentence(QString::fromUtf8(error.what()))}};
        }
    }
    m_blocked = whyBlocked();
    emit changed();
}

QString FirmwareUpdater::whyBlocked() const
{
    if (!m_plan) {
        if (const auto error = m_planView["error"].toString(); !error.isEmpty()) {
            return error;
        }
        return m_showsFiles ? filesBlocked() : tr("Choose a version for a connected device.");
    }
    if (m_plan->refused()) {
        return m_planView["headline"].toString();
    }
    if (const auto *const step = m_plan->usersStep()) {
        return QString::fromStdString(step->text);
    }
    if (m_plan->upToDate()) {
        return tr("The device has this version.");
    }
    if (m_plan->usesFiles() && !m_trusted) {
        return tr("Confirm first that you trust the source of these files.");
    }
    return m_reading ? tr("Wait until the device is read.") : m_connection.handOverBlocked();
}

// --- The installation

QVariantMap FirmwareUpdater::job() const
{
    return m_job ? jobView(*m_job, m_confirmBlocked) : QVariantMap();
}

up::RunOptions FirmwareUpdater::runOptions() const
{
    up::RunOptions options;
    options.progress = [progress = m_progress, pause = m_pause](size_t step, const up::MethodProgress &now) {
        {
            const std::lock_guard lock(progress->mutex);
            progress->step = step;
            progress->now = now;
        }
        const auto held = [&] { return *pause >= 0 && now.phase != "download" && now.size && now.done * 100 >= now.size * uint64_t(*pause); };
        while (held() && !progress->cancelled) {
            std::this_thread::sleep_for(20ms);
        }
    };
    options.cancelled = [progress = m_progress] { return progress->cancelled.load(); };
    return options;
}

void FirmwareUpdater::install()
{
    if (m_job || !m_plan || !m_device || !whyBlocked().isEmpty() || !m_connection.prepareHandOver()) {
        return;
    }
    FirmwareJob job;
    job.plan = *m_plan;
    job.before = QString::fromStdString(m_device->info.firmware_version);
    job.before_build = m_device->info.build_id;
    job.older = m_device->info.update_only;
    job.progress.phase = "download";
    m_job = std::make_unique<FirmwareJob>(std::move(job));
    m_progress = std::make_shared<Progress>();
    m_progress->now.phase = "download";
    m_stopped.clear();
    m_progressTimer.start(100ms);
    emit changed();
    emit jobChanged();
    // The link stays with this window until everything is here.
    m_jobs.start(FileJobs::Write, kInstall, [source = m_source, plan = m_job->plan, options = runOptions()](const picker::Stopped & /*stopped*/) {
        return attempt([&] { return source->load(plan, options); });
    }, [this](Outcome<std::vector<up::FirmwarePackage>> outcome) {
        if (!outcome.value) {
            const bool old = outcome.failure.listIsOld;
            if (old) {
                outcome.failure.next = tr("This version is no longer offered. The list was loaded again: choose another one.");
            }
            failJob(std::move(outcome.failure));
            if (old) {
                fetch(true);
            }
            return;
        }
        if (m_progress->cancelled) {
            failJob({tr("cancelled"), {}, up::Code::Cancelled, false});
            return;
        }
        m_firmware = std::make_shared<const std::vector<up::FirmwarePackage>>(std::move(*outcome.value));
        m_job->state = State::Leaving;
        if (!m_connection.handOver()) {
            failJob({m_connection.handOverBlocked(), {}, {}, false});
        }
    });
}

void FirmwareUpdater::linkFree()
{
    if (m_readingOlder) {
        readOlder();
    } else if (m_job && m_job->state == State::Leaving) {
        startRun();
    }
}

void FirmwareUpdater::startRun()
{
    m_job->state = State::Running;
    {
        const std::lock_guard lock(m_progress->mutex);
        m_progress->now = {};
        // The backup has no progress of its own.
        while (m_progress->step + 1 < m_job->plan.steps.size() && m_job->plan.steps[m_progress->step].kind <= up::StepKind::Download) {
            ++m_progress->step;
        }
    }
    m_jobs.start(FileJobs::Write, kInstall, [source = m_source, plan = m_job->plan, firmware = m_firmware, link = m_connection.handOverLink(),
                                            options = runOptions()](const picker::Stopped & /*stopped*/) mutable {
        return attempt([&] {
            if (link.options.agent) {
                link.endpoint = resolveTcpEndpoint(link.endpoint); // a typed host name
            }
            return source->run(plan, *firmware, link, options);
        });
    }, [this](Outcome<up::RunResult> outcome) {
        if (!outcome.value) { // nothing was changed
            failJob(std::move(outcome.failure));
            return;
        }
        m_job->result = std::move(*outcome.value);
        const auto &steps = m_job->plan.steps;
        // An aux that failed afterwards changes nothing about the main.
        const bool updated = std::ranges::any_of(m_job->result.done, [&](const up::StepResult &done) {
            return steps.at(done.step).kind == up::StepKind::Install && !steps.at(done.step).aux;
        });
        if (updated) {
            noteUpdate(false);
        }
        if (!m_job->result.failure) {
            if (m_job->plan.version.empty()) { // installed, so they are no choice any more
                m_files.clear();
                m_trusted = false;
            }
            endJob(State::Done);
            return;
        }
        auto failure = updateFailure(m_job->result.failure->error);
        failure.next = QString::fromStdString(m_job->result.failure->next);
        m_job->changed = true;
        m_job->step = m_job->result.failure->step;
        if (failure.code == up::Code::HeldBack) {
            m_job->failure = std::move(failure);
            noteUpdate(false);
            endJob(State::HeldBack);
        } else {
            failJob(std::move(failure));
        }
    });
}

void FirmwareUpdater::failJob(UpdateFailure failure)
{
    const bool cancelled = failure.code == up::Code::Cancelled && m_stopped.isEmpty();
    if (!m_stopped.isEmpty()) {
        failure = {m_stopped, {}, {}, false};
    }
    m_job->failure = std::move(failure);
    endJob(cancelled ? State::Cancelled : State::Failed);
}

void FirmwareUpdater::noteUpdate(bool wentBack)
{
    const auto id = QString::fromStdString(hex(m_job->plan.device));
    m_connection.noteUpdate(id, m_job->before, planVersion(m_job->plan), wentBack);
}

void FirmwareUpdater::endJob(State state)
{
    m_progressTimer.stop();
    if (!m_job->result.failure) {
        const std::lock_guard lock(m_progress->mutex);
        m_job->step = m_progress->step;
    }
    m_job->state = state;
    m_job->stopping = false;
    m_firmware.reset();
    m_confirmBlocked = tr("Wait until the device is connected again.");
    m_readWanted = true;
    m_connection.takeBack(true); // nothing to open when the link was never given away
    follow();
    rebuild();
    emit jobChanged();
}

void FirmwareUpdater::abort()
{
    if (!installing()) {
        return;
    }
    m_job->stopping = true;
    m_progress->cancelled = true;
    emit jobChanged();
}

void FirmwareUpdater::closeJob()
{
    if (m_job && !m_job->active()) {
        m_job.reset();
        emit jobChanged();
    }
}

// Before the link is given away the device can go, and after a confirmation that was held back the user decides.
void FirmwareUpdater::followJob()
{
    if (m_job->state == State::Downloading && m_stopped.isEmpty() && !target()) {
        m_stopped = tr("the device was disconnected");
        m_progress->cancelled = true;
        return;
    }
    if (m_job->state != State::HeldBack) {
        return;
    }
    const auto snapshot = m_connection.ready() ? m_connection.snapshot() : nullptr;
    const auto status = m_connection.otaStatus();
    auto why = m_connection.linkLost() ? tr("The connection was lost. Close this, then connect again.") : tr("Wait until the device is connected again.");
    if (snapshot && status && snapshot->info.device_id == m_job->plan.device) {
        why = m_connection.firmware()["confirmBlocked"].toString();
        if (status->pending_confirm) {
            m_job->new_build = snapshot->info.build_id;
        } else {
            // A restart meanwhile went back by itself. A file can have the version of before, or even be the same build.
            const bool back = snapshot->info.build_id == m_job->before_build && m_job->new_build != m_job->before_build;
            m_job->state = back ? State::WentBack : State::Kept;
            if (back) {
                noteUpdate(true);
            }
        }
    }
    if (m_job->state == State::HeldBack && why == m_confirmBlocked) {
        return;
    }
    m_confirmBlocked = why;
    emit jobChanged();
}

void FirmwareUpdater::keep()
{
    if (m_job && m_job->state == State::HeldBack && m_confirmBlocked.isEmpty()) {
        m_connection.confirmFirmware();
    }
}

void FirmwareUpdater::goBack()
{
    if (m_job && m_job->state == State::HeldBack && m_confirmBlocked.isEmpty()) {
        m_connection.rollBackFirmware();
        closeJob(); // the shell shows the restart
    }
}

} // namespace drivelink::gui
