#include "app_updater.hpp"

#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include <QSettings>
#include <chrono>

namespace drivelink::gui {
namespace {
using namespace std::chrono_literals;
namespace up = update;

const QString kJob = QStringLiteral("app-update"); // the jobs' name: one at a time
const QString kChannel = QStringLiteral("update/channel");
const QString kCheckDaily = QStringLiteral("update/checkDaily");
const QString kAutoDownload = QStringLiteral("update/autoDownload");
const QString kSkipped = QStringLiteral("update/skipped");
const QString kTold = QStringLiteral("update/told");
const QString kCheckedAt = QStringLiteral("update/checkedAt");
constexpr qint64 kDaySeconds = 86400;
constexpr int kInfo = 0, kOk = 1, kFault = 2; // DLToast.Tone

QString text(std::string_view value)
{
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
QString nameOf(up::Channel channel)
{
    return text(up::channelName(channel));
}

class LibraryUpdates : public AppUpdates {
public:
    LibraryUpdates(const QString &version, bool window) : m_version(version.toStdString())
    {
        if (window) {
            m_mark = std::make_unique<up::AppWindowMark>();
        }
    }
    bool supported() const override { return up::appSystem().has_value(); }
    bool ubuntu() const override { const auto system = up::appSystem(); return system && system->os == "ubuntu"; }
    std::optional<up::AppCopy> copy() const override { return up::ownAppCopy(); }
    std::optional<up::AppOffer> known(up::Channel channel) const override
    {
        const auto index = up::ChannelStore(up::userFolders().state).last(channel);
        return index ? newest(*index) : std::nullopt;
    }
    std::optional<up::AppOffer> find(up::Channel channel, const up::CancelCheck &cancelled) const override
    {
        return newest(up::ChannelStore(up::userFolders().state).refresh(channel, cancelled));
    }
    bool downloaded(const up::AppOffer &offer, const up::CancelCheck &cancelled) const override
    {
        const auto own = copy();
        return own && up::AppInstaller(*own).fetched(offer, cancelled);
    }
    void download(const up::AppOffer &offer, const up::DownloadProgress &progress, const up::CancelCheck &cancelled) const override
    {
        installer().fetch(offer, progress, cancelled);
    }
    up::AppRun install(const up::AppOffer &offer) const override
    {
        const auto own = installer();
        return own.install(offer, own.fetch(offer), true);
    }
    up::AppRun goBack() const override { return installer().goBack(true); }
    std::optional<up::AptSource> aptSource() const override { return up::aptSource(); }
    void setAptSource(up::Channel channel, const up::CancelCheck &cancelled) const override { up::setAptSource(channel, {}, cancelled); }
    bool othersOpen() override { return m_mark && m_mark->othersOpen(); }
    std::optional<up::AppUpdateResult> takeResult() override
    {
        return copy() ? up::AppInstaller::takeResult(up::userFolders().state, m_version) : std::nullopt;
    }

private:
    std::optional<up::AppOffer> newest(const up::Index &index) const
    {
        const auto system = up::appSystem();
        const auto own = copy();
        return system ? up::newestApp(index, {{m_version, up::ownSpeaks(), *system}, {}, {}, {}}, own ? own->packages : std::vector<std::string>())
                      : std::nullopt;
    }
    up::AppInstaller installer() const
    {
        auto own = copy();
        if (!own) {
            throw up::UpdateError(up::Code::Setup, "this copy of DriveLink can't update itself");
        }
        return up::AppInstaller(std::move(*own));
    }

    const std::string m_version;
    std::unique_ptr<up::AppWindowMark> m_mark;
};
} // namespace

std::shared_ptr<AppUpdates> libraryUpdates(const QString &version, bool window)
{
    return std::make_shared<LibraryUpdates>(version, window);
}

up::Channel updateChannel(const QString &settingsPath, const QString &version)
{
    const auto saved = up::channelFromName(QSettings(settingsPath, QSettings::IniFormat).value(kChannel).toString().toStdString());
    if (saved && *saved != up::Channel::Dev) {
        return *saved;
    }
    const auto own = up::channelOf(version.toStdString());
    return own == up::Channel::Dev ? up::Channel::Main : own;
}

AppUpdater::AppUpdater(QString settingsPath, QString version, std::shared_ptr<AppUpdates> updates, QObject *parent)
    : QObject(parent), m_path(std::move(settingsPath)), m_version(std::move(version)), m_updates(std::move(updates)),
      m_supported(m_updates->supported())
{
    if (!m_supported) {
        return;
    }
    try {
        m_copy = m_updates->copy();
        m_apt = m_updates->aptSource();
    } catch (const up::UpdateError &error) {
        qWarning("The installed copy can't be read: %s", error.what());
    }
    const QSettings file(m_path, QSettings::IniFormat);
    m_channel = updateChannel(m_path, m_version);
    m_checkDaily = file.value(kCheckDaily, true).toBool();
    m_autoDownload = file.value(kAutoDownload, false).toBool();
    m_skipped = file.value(kSkipped).toString();
    m_told = file.value(kTold).toString();
    m_checkedAt = file.value(kCheckedAt).toDateTime();
    connect(&m_timer, &QTimer::timeout, this, &AppUpdater::checkIfDue);
    connect(&m_progressTimer, &QTimer::timeout, this, &AppUpdater::changed);
}

AppUpdater::~AppUpdater()
{
    // Both calls of the library end within about a second. A setup that was started has ended its job.
    m_jobs.stop(kJob);
}

void AppUpdater::start()
{
    if (!m_supported) {
        return;
    }
    try {
        if (const auto result = m_updates->takeResult()) {
            const auto from = text(result->from), to = text(result->to);
            if (result->done) {
                addNews(tr("DriveLink was changed from %1 to %2.").arg(from, to), kOk);
                if (result->restart_agent) {
                    addNews(tr("The agent on this PC still runs the version before, because a restart disarms its devices. "
                               "When that is safe: sudo systemctl restart drivelink-agent"), kInfo);
                }
            } else {
                addNews(tr("DriveLink %1 was not installed: its setup stopped. This is still %2.").arg(to, m_version), kFault);
            }
        }
    } catch (const up::UpdateError &error) {
        qWarning("The result of the last update can't be read: %s", error.what());
    }
    // Hourly: a PC that slept would stretch a daily timer, and a check without a network is made up for.
    m_timer.start(1h);
    checkIfDue();
}

bool AppUpdater::automatic() const
{
    return m_supported && up::channelOf(m_version.toStdString()) != up::Channel::Dev;
}

void AppUpdater::checkIfDue()
{
    if (automatic() && m_checkDaily && m_phase == Phase::Idle &&
        (!m_lastCheck.isValid() || m_lastCheck.secsTo(m_now()) >= kDaySeconds)) {
        check(false);
    }
}

QString AppUpdater::channel() const
{
    return nameOf(m_channel);
}

void AppUpdater::setChannel(const QString &channel)
{
    const auto wanted = up::channelFromName(channel.toStdString());
    if (!wanted || *wanted == up::Channel::Dev || *wanted == m_channel || m_phase == Phase::Starting || m_phase == Phase::Source) {
        return;
    }
    m_channel = *wanted;
    store(kChannel, channel);
    m_found = {};
    m_checkedAt = {};
    store(kCheckedAt, {});
    m_error.clear();
    emit settingsChanged();
    emit changed();
    check(true);
}

void AppUpdater::setCheckDaily(bool on)
{
    if (on == m_checkDaily) {
        return;
    }
    m_checkDaily = on;
    store(kCheckDaily, on);
    emit settingsChanged();
    checkIfDue();
}

void AppUpdater::setAutoDownload(bool on)
{
    if (on == m_autoDownload) {
        return;
    }
    m_autoDownload = on;
    store(kAutoDownload, on);
    emit settingsChanged();
    if (on && m_phase == Phase::Idle && marked() && installable() && !m_found.downloaded) {
        download();
    }
}

QString AppUpdater::phase() const
{
    switch (m_phase) {
    case Phase::Checking: return QStringLiteral("checking");
    case Phase::Downloading: return QStringLiteral("downloading");
    case Phase::Starting: return QStringLiteral("starting");
    case Phase::Source: return QStringLiteral("source");
    case Phase::Idle: break;
    }
    return {};
}

bool AppUpdater::declined(const QString &version) const
{
    return version == m_skipped || (m_copy && version.toStdString() == m_copy->left);
}

QVariantMap AppUpdater::offer() const
{
    if (!m_found.offer || (!m_asked && declined(offered()))) {
        return {};
    }
    QStringList notes;
    for (const auto &finding : m_found.offer->assessment.findings) {
        notes.append(text(finding.text));
    }
    return {{"version", offered()},
            {"published", text(m_found.offer->published)},
            {"changelog", text(m_found.offer->changelog)},
            {"size", QVariant::fromValue(qulonglong(m_found.offer->size()))},
            {"older", m_found.offer->older},
            {"downloaded", m_found.downloaded},
            {"notes", notes}};
}

QString AppUpdater::hidden() const
{
    return m_found.offer && !m_asked && declined(offered()) ? offered() : QString();
}

bool AppUpdater::marked() const
{
    return m_found.offer && !m_found.offer->older && !declined(offered());
}

template <class Work, class Done> void AppUpdater::run(Phase phase, Work work, Done done)
{
    using T = std::invoke_result_t<Work &, const picker::Stopped &>;
    m_phase = phase;
    *m_progress = 0;
    m_error.clear();
    emit changed();
    m_jobs.start(FileJobs::Write, kJob, [work = std::move(work)](const picker::Stopped &stopped) mutable {
        Outcome<T> outcome;
        try {
            outcome.value = work(stopped);
        } catch (const up::UpdateError &error) {
            outcome.cancelled = error.code == up::Code::Cancelled;
            outcome.error = QString::fromUtf8(error.what());
        } catch (const std::exception &error) {
            outcome.error = QString::fromUtf8(error.what());
        }
        return outcome;
    }, [this, done = std::move(done)](const Outcome<T> &outcome) mutable {
        if (m_again) {
            check(*std::exchange(m_again, std::nullopt));
        } else {
            done(outcome);
        }
    });
}

void AppUpdater::finish(const QString &error)
{
    m_phase = Phase::Idle;
    m_error = error;
    emit changed();
}

void AppUpdater::checkNow()
{
    check(true);
}

void AppUpdater::check(bool asked)
{
    if (!m_supported || m_phase == Phase::Starting || m_phase == Phase::Source) {
        return;
    }
    m_progressTimer.stop();
    if (m_jobs.holds(kJob)) { // for another channel, or a download
        m_jobs.stop(kJob);
        m_again = asked;
        m_phase = Phase::Checking;
        emit changed();
        return;
    }
    const auto channel = m_channel;
    // Without a network the last good index still tells what is known.
    run(Phase::Checking, [updates = m_updates, channel](const picker::Stopped &stopped) {
        struct Result { Found found; QString error; };
        Result result;
        try {
            result.found.offer = updates->find(channel, stopped);
        } catch (const up::UpdateError &error) {
            if (error.code == up::Code::Cancelled) {
                throw;
            }
            result.error = QString::fromUtf8(error.what());
            result.found.offer = updates->known(channel);
        }
        result.found.downloaded = result.found.offer && updates->downloaded(*result.found.offer, stopped);
        return result;
    }, [this, asked](auto outcome) {
        if (outcome.cancelled) {
            finish();
            return;
        }
        m_asked = asked;
        const auto error = outcome.error.isEmpty() ? outcome.value.error : outcome.error;
        if (error.isEmpty()) {
            m_lastCheck = m_checkedAt = m_now();
            store(kCheckedAt, m_checkedAt);
        }
        setOffer(std::move(outcome.value.found));
        finish(error.isEmpty() ? QString() : tr("The check failed: %1").arg(error));
        if (m_autoDownload && marked() && installable() && !m_found.downloaded) {
            download();
        }
    });
}

void AppUpdater::setOffer(Found found)
{
    m_found = std::move(found);
    if (marked() && m_told != offered()) {
        m_told = offered();
        store(kTold, m_told);
        addNews(tr("DriveLink %1 is available. See Settings.").arg(m_told), kInfo);
    }
}

void AppUpdater::download()
{
    if (!m_found.offer || m_found.downloaded || m_phase != Phase::Idle || m_jobs.holds(kJob)) {
        return;
    }
    run(Phase::Downloading, [updates = m_updates, offer = *m_found.offer, progress = m_progress](const picker::Stopped &stopped) {
        updates->download(offer, [&](uint64_t done, uint64_t size) { *progress = size == 0 ? 0 : double(done) / double(size); }, stopped);
        return true;
    }, [this](const auto &outcome) {
        m_progressTimer.stop();
        m_found.downloaded = outcome.error.isEmpty();
        finish(outcome.error.isEmpty() || outcome.cancelled ? QString() : tr("The download failed: %1").arg(outcome.error));
    });
    m_progressTimer.start(100ms);
}

void AppUpdater::cancel()
{
    if (m_phase == Phase::Checking || m_phase == Phase::Downloading) {
        m_jobs.stop(kJob);
    }
}

void AppUpdater::skip()
{
    if (!m_found.offer) {
        return;
    }
    m_skipped = offered();
    store(kSkipped, m_skipped);
    m_asked = false;
    emit changed();
}

QString AppUpdater::installBlocked(bool back) const
{
    if (m_phase != Phase::Idle || m_jobs.holds(kJob)) {
        return tr("DriveLink is still looking for a version or loading one. Try again when it is done.");
    }
    if (!installable() || (back ? previous().isEmpty() : !m_found.downloaded)) {
        return tr("This version isn't ready to be installed. Look at Updates in Settings.");
    }
    return m_updates->othersOpen() ? tr("Another DriveLink window is open. Disarm its device and close it first.") : QString();
}

void AppUpdater::install(bool back)
{
    // Asked again: disconnecting the device took time. A refusal is shown, because the device is disconnected by now.
    if (const auto reason = installBlocked(back); !reason.isEmpty()) {
        if (m_phase != Phase::Starting) {
            addNews(reason, kFault);
        }
        return;
    }
    run(Phase::Starting, [updates = m_updates, back, offer = m_found.offer](const picker::Stopped & /*stopped*/) {
        return back ? updates->goBack() : updates->install(*offer);
    }, [this](const auto &outcome) {
        if (outcome.error.isEmpty()) {
            if (outcome.value.done) {
                m_restart = QString::fromStdString((m_copy->folder / "drivelink-gui").generic_string());
            }
            emit quitRequested(); // stays Starting until the process ends
            return;
        }
        finish(tr("The installation failed: %1").arg(outcome.error));
    });
}

QString AppUpdater::aptChannel() const
{
    return m_apt && m_apt->channel ? nameOf(*m_apt->channel) : QString();
}

QString AppUpdater::channelOf(const QString &version)
{
    return nameOf(up::channelOf(version.toStdString()));
}

void AppUpdater::setAptSource()
{
    if (!m_apt || m_phase != Phase::Idle || m_jobs.holds(kJob)) {
        return;
    }
    run(Phase::Source, [updates = m_updates, channel = m_channel](const picker::Stopped &stopped) {
        updates->setAptSource(channel, stopped);
        return updates->aptSource();
    }, [this](const auto &outcome) {
        if (outcome.error.isEmpty()) {
            m_apt = outcome.value;
        }
        finish(outcome.error.isEmpty() ? QString() : tr("apt's source is as before: %1").arg(outcome.error));
    });
}

void AppUpdater::addNews(const QString &text, int tone)
{
    m_news.append({{"text", text}, {"tone", tone}});
    emit newsChanged();
}

QVariantMap AppUpdater::tell()
{
    if (m_news.isEmpty()) {
        return {};
    }
    const auto first = m_news.takeFirst();
    emit newsChanged();
    return first;
}

void AppUpdater::store(const QString &key, const QVariant &value) const
{
    QSettings(m_path, QSettings::IniFormat).setValue(key, value);
}

} // namespace drivelink::gui
