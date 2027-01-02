#pragma once
// Updates of DriveLink itself, for Settings and the shell (distribution/design.md, section 14). host/update decides,
// downloads and installs; this runs it off the GUI thread, remembers the user's choices and tells QML.
#include "file_jobs.hpp"

#include "drivelink/update/app_update.hpp"
#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <atomic>
#include <functional>
#include <memory>

namespace drivelink::gui {

// What the updater needs from host/update. Every call may block, except copy(), othersOpen() and takeResult().
class AppUpdates {
public:
    virtual ~AppUpdates() = default;
    // Whether DriveLink updates itself on this system at all.
    virtual bool supported() const = 0;
    virtual std::optional<update::AppCopy> copy() const = 0;
    // From the last good index, without a network.
    virtual std::optional<update::AppOffer> known(update::Channel channel) const = 0;
    virtual std::optional<update::AppOffer> find(update::Channel channel, const update::CancelCheck &cancelled) const = 0;
    virtual bool downloaded(const update::AppOffer &offer, const update::CancelCheck &cancelled) const = 0;
    virtual void download(const update::AppOffer &offer, const update::DownloadProgress &progress,
                          const update::CancelCheck &cancelled) const = 0;
    virtual void install(const update::AppOffer &offer) const = 0;
    virtual void goBack() const = 0;
    virtual bool othersOpen() = 0; // other windows of the app
    virtual std::optional<update::AppUpdateResult> takeResult() = 0;
};
// `version` is the running one. A window holds the mark that keeps setups away; a render run is no window.
std::shared_ptr<AppUpdates> libraryUpdates(const QString &version, bool window);
// The channel that the user chose in Settings, or the one of `version`; Main for a development build.
update::Channel updateChannel(const QString &settingsPath, const QString &version);

class AppUpdater : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool supported READ supported CONSTANT)
    // This copy came from the setup, so it can replace itself.
    Q_PROPERTY(bool installable READ installable CONSTANT)
    // Checks by itself: not a development build.
    Q_PROPERTY(bool automatic READ automatic CONSTANT)
    Q_PROPERTY(QString channel READ channel WRITE setChannel NOTIFY settingsChanged) // "release" or "main"
    Q_PROPERTY(bool checkDaily READ checkDaily WRITE setCheckDaily NOTIFY settingsChanged)
    Q_PROPERTY(bool autoDownload READ autoDownload WRITE setAutoDownload NOTIFY settingsChanged)
    Q_PROPERTY(QString phase READ phase NOTIFY changed) // "", "checking", "downloading" or "starting"
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QDateTime checkedAt READ checkedAt NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // version, published, changelog, size, older, downloaded, notes; empty when nothing is offered.
    Q_PROPERTY(QVariantMap offer READ offer NOTIFY changed)
    // A version that isn't offered because the user skipped it or went back from it.
    Q_PROPERTY(QString hidden READ hidden NOTIFY changed)
    // The offer is newer than this version and the user has not declined it: the rail shows a dot.
    Q_PROPERTY(bool marked READ marked NOTIFY changed)
    Q_PROPERTY(QString previous READ previous CONSTANT) // what goBack() installs
    // What is waiting to be told once: a new version, or what the last update did. tell() takes it.
    Q_PROPERTY(bool news READ news NOTIFY newsChanged)
public:
    AppUpdater(QString settingsPath, QString version, std::shared_ptr<AppUpdates> updates, QObject *parent = nullptr);
    ~AppUpdater() override;

    // Checks now and once a day, unless the user turned it off or this is a development build. Only a real window calls it.
    void start();

    bool supported() const { return m_supported; }
    bool installable() const { return m_copy.has_value(); }
    bool automatic() const;
    QString channel() const;
    void setChannel(const QString &channel);
    bool checkDaily() const { return m_checkDaily; }
    void setCheckDaily(bool on);
    bool autoDownload() const { return m_autoDownload; }
    void setAutoDownload(bool on);
    QString phase() const;
    double progress() const { return *m_progress; }
    QDateTime checkedAt() const { return m_checkedAt; }
    QString error() const { return m_error; }
    QVariantMap offer() const;
    QString hidden() const;
    bool marked() const;
    QString previous() const { return m_copy ? QString::fromStdString(m_copy->previous) : QString(); }
    bool news() const { return !m_news.isEmpty(); }

    Q_INVOKABLE void checkNow();
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel(); // a check or a download
    Q_INVOKABLE void skip();   // doesn't offer this version again
    // Why nothing can be installed now because of this app's own windows; "" when it can.
    // Why install(back) would do nothing; empty when it can start. Ask before the device is disconnected for it.
    Q_INVOKABLE QString installBlocked(bool back) const;
    // Starts the setup of the downloaded offer, or the kept one of the version before. Emits `quitRequested` once it
    // runs; on a failure nothing has changed, and `error` says why. The caller has disconnected the device.
    Q_INVOKABLE void install(bool back);
    // {text, tone} as the shell's toasts take them.
    Q_INVOKABLE QVariantMap tell();

    void setNowForTest(std::function<QDateTime()> now) { m_now = std::move(now); }
    void checkIfDue();
signals:
    void changed();
    void settingsChanged();
    void newsChanged();
    void quitRequested();
private:
    enum class Phase { Idle, Checking, Downloading, Starting };
    // What a job brings back: its value, or the text of its failure.
    template <class T> struct Outcome { T value{}; QString error; bool cancelled = false; };
    struct Found { std::optional<update::AppOffer> offer; bool downloaded = false; };

    void check(bool asked);
    void setOffer(Found found);
    void addNews(const QString &text, int tone);
    void finish(const QString &error = {});
    bool declined(const QString &version) const;
    QString offered() const { return m_found.offer ? QString::fromStdString(m_found.offer->version) : QString(); }
    void store(const QString &key, const QVariant &value) const;
    template <class Work, class Done> void run(Phase phase, Work work, Done done);

    const QString m_path, m_version;
    const std::shared_ptr<AppUpdates> m_updates;
    const bool m_supported;
    std::optional<update::AppCopy> m_copy;
    update::Channel m_channel = update::Channel::Main; // also for a development build
    bool m_checkDaily = true, m_autoDownload = false;
    bool m_asked = false; // show the offer even if it was declined
    QString m_skipped, m_told, m_error;
    QDateTime m_checkedAt;
    QDateTime m_lastCheck; // a successful one of this start
    std::optional<bool> m_again; // check (asked or not) when the stopped job has ended
    Phase m_phase = Phase::Idle;
    std::shared_ptr<std::atomic<double>> m_progress = std::make_shared<std::atomic<double>>(0);
    Found m_found;
    QList<QVariantMap> m_news;
    std::function<QDateTime()> m_now = [] { return QDateTime::currentDateTime(); };
    QTimer m_timer, m_progressTimer;
    FileJobs m_jobs;
};

} // namespace drivelink::gui
