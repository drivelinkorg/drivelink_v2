#pragma once
// The Firmware page (distribution/design.md, section 13). host/update lists, decides, downloads and installs; this runs
// it off the GUI thread, gives it the window's link for an installation and tells QML.
#include "file_jobs.hpp"
#include "firmware_view.hpp"

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>

namespace drivelink::gui {
class LocalConnection;

// What the page needs from host/update. Every call may block, except plan().
class FirmwareSource {
public:
    virtual ~FirmwareSource() = default;
    virtual update::Listing list(update::Channel channel, const update::CancelCheck &cancelled) const = 0;
    virtual update::Plan plan(const update::Device &device, const update::Request &request, const update::Index &index) const = 0;
    // Every file of the plan is on this computer.
    virtual bool downloaded(const update::Plan &plan, const update::CancelCheck &cancelled) const = 0;
    virtual std::vector<update::FirmwarePackage> load(const update::Plan &plan, const update::RunOptions &options) const = 0;
    virtual update::RunResult run(const update::Plan &plan, const std::vector<update::FirmwarePackage> &firmware,
                                  const update::Link &link, const update::RunOptions &options) const = 0;
};
std::shared_ptr<FirmwareSource> libraryFirmware(const QString &version);

class FirmwareUpdater : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString channel READ channel WRITE setChannel NOTIFY changed) // "release" or "main"; not remembered
    // {state: "", "loading", "none", "failed" or "ready"; error, next, offline, published}
    Q_PROPERTY(QVariantMap list READ list NOTIFY changed)
    Q_PROPERTY(QVariantList versions READ versions NOTIFY changed) // versionRow() and `downloaded`
    Q_PROPERTY(QString selected READ selected WRITE select NOTIFY changed)
    // {state: "none", "waiting", "reading", "failed" or "ready"; older, boards, error, next}
    Q_PROPERTY(QVariantMap device READ device NOTIFY changed)
    Q_PROPERTY(QVariantMap plan READ plan NOTIFY changed) // planView() of the selected version, or {error}
    // Why the plan can't be installed now; "" when it can.
    Q_PROPERTY(QString blocked READ blocked NOTIFY changed)
    Q_PROPERTY(bool backup READ backup WRITE setBackup NOTIFY changed)
    Q_PROPERTY(bool mainOnly READ mainOnly WRITE setMainOnly NOTIFY changed)
    // From the confirmation until the end: nothing arms, and the window doesn't close.
    Q_PROPERTY(bool installing READ installing NOTIFY changed)
    Q_PROPERTY(QVariantMap job READ job NOTIFY jobChanged) // jobView(); empty without one
public:
    // `network` is false in a render run, which gets no list.
    FirmwareUpdater(LocalConnection &connection, QString settingsPath, QString version, std::shared_ptr<FirmwareSource> source,
                    bool network = true, QObject *parent = nullptr);
    ~FirmwareUpdater() override;

    QString channel() const;
    void setChannel(const QString &channel);
    QVariantMap list() const;
    QVariantList versions() const { return m_rows; }
    QString selected() const { return m_selected; }
    void select(const QString &version);
    QVariantMap device() const;
    QVariantMap plan() const { return m_planView; }
    QString blocked() const { return m_blocked; }
    bool backup() const { return m_backup; }
    void setBackup(bool on);
    bool mainOnly() const { return m_mainOnly; }
    void setMainOnly(bool on);
    bool installing() const { return m_job && m_job->active(); }
    QVariantMap job() const;

    // The page is shown: gets the list when the last one is older than an hour, and reads the device.
    Q_INVOKABLE void setShown(bool shown);
    Q_INVOKABLE void refresh();   // the list, now
    Q_INVOKABLE void readAgain(); // the device
    Q_INVOKABLE void install();   // the plan that is shown
    Q_INVOKABLE void abort();
    Q_INVOKABLE void closeJob();
    // After a confirmation that was held back (distribution/D-42).
    Q_INVOKABLE void keep();
    Q_INVOKABLE void goBack();

    void setNowForTest(std::function<QDateTime()> now) { m_now = std::move(now); }
signals:
    void changed();
    void jobChanged();
private:
    struct Kept { // what is known of one channel
        std::optional<update::Listing> listing;
        bool none = false, loading = false;
        UpdateFailure failure;
        QDateTime at; // of the last answer
    };
    // Which device the window shows: its connection and boot, or the refused older one.
    using Target = std::tuple<uint64_t, uint64_t, bool>;
    struct Progress; // from the job's thread

    void fetch(bool now);
    void follow();
    std::optional<Target> target() const;
    void readDevice();
    void deviceRead(const Target &from, DeviceRead read);
    void rebuild();
    void lookInCache();
    void showPlan();
    QString whyBlocked() const;
    void linkFree();
    void readOlder();
    void startRun();
    void followJob();
    void endJob(FirmwareJob::State state);
    void failJob(UpdateFailure failure);
    void noteUpdate(bool wentBack); // for the Device page
    update::RunOptions runOptions() const;
    const update::Index *index() const;

    LocalConnection &m_connection;
    const QString m_path, m_version;
    const std::shared_ptr<FirmwareSource> m_source;
    const bool m_network;
    bool m_shown = false;

    update::Channel m_channel, m_settingsChannel;
    std::map<update::Channel, Kept> m_lists;

    std::optional<Target> m_target;
    std::optional<update::Device> m_device;
    UpdateFailure m_deviceFailure;
    bool m_reading = false, m_readWanted = false, m_readingOlder = false;

    QVariantList m_rows;
    std::map<std::string, update::Plan> m_plans; // of each version, for what it does to the files
    std::map<std::string, bool> m_downloaded;
    uint64_t m_rowsSerial = 0;
    QString m_selected;
    std::optional<update::Plan> m_plan;
    QVariantMap m_planView;
    QString m_blocked, m_confirmBlocked;
    bool m_backup = true, m_mainOnly = false;

    std::unique_ptr<FirmwareJob> m_job;
    std::shared_ptr<const std::vector<update::FirmwarePackage>> m_firmware;
    std::shared_ptr<Progress> m_progress;
    QString m_stopped; // why the download ended, when it wasn't the user
    QTimer m_progressTimer;
    std::function<QDateTime()> m_now = [] { return QDateTime::currentDateTime(); };
    FileJobs m_jobs; // last: its results use the members above
};

} // namespace drivelink::gui
