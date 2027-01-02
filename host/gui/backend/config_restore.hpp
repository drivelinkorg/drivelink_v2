#pragma once
// Restoring a configuration backup on the Firmware page (distribution/D-14, distribution/D-DU9c-3). The library compares and applies it;
// this reads the file off the GUI thread, shows the differences and restores only what was shown.
#include "file_jobs.hpp"

#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <drivelink/config.hpp>
#include <drivelink/model.hpp>
#include <memory>
#include <optional>

namespace drivelink::gui {
class LocalConnection;

// Rows of the dialog: {title, action: "", "add", "remove" or "replace", detail, params: [{name, from, to}]}.
QVariantList differenceRows(const ConfigDiff &diff);
// How it ended: {headline, tone, explanation}.
QVariantMap restoreOutcome(const ConfigApplyResult &result);

class ConfigRestore : public QObject {
    Q_OBJECT
    // {state: "", "reading", "review", "restoring" or "ended"}. From `review` on: fileName, device, other (why it needs the extra yes),
    // problems (texts), rows, restart. Once ended: headline, tone, explanation, restart.
    Q_PROPERTY(QVariantMap view READ view NOTIFY changed)
    // Why none can be restored now; "" when one can.
    Q_PROPERTY(QString blocked READ blocked NOTIFY changed)
    Q_PROPERTY(QUrl folder READ folder CONSTANT) // of the backups; empty when the user has no such folder
public:
    explicit ConfigRestore(LocalConnection &connection, QObject *parent = nullptr);

    QVariantMap view() const { return m_view; }
    QString blocked() const { return m_blocked; }
    static QUrl folder();

    Q_INVOKABLE void choose(const QString &fileOrUrl);
    // The differences that are shown. `other` is the yes to a file of another device.
    Q_INVOKABLE void restore(bool other);
    Q_INVOKABLE void close(); // not while it restores
signals:
    void changed();
private:
    enum class State { None, Reading, Review, Restoring, Ended };
    void follow();
    void compare();
    void end(const QVariantMap &outcome);
    void show();

    LocalConnection &m_connection;
    State m_state = State::None;
    QString m_fileName, m_device; // the device that was connected when the file was chosen
    uint64_t m_serial = 0;        // of the file
    std::shared_ptr<const DeviceConfig> m_config;
    std::shared_ptr<const DeviceSnapshot> m_snapshot; // that `m_plan` is for
    std::optional<ConfigPlan> m_plan;
    QStringList m_problems;
    QVariantMap m_outcome, m_view;
    QString m_blocked;
    FileJobs m_jobs; // last: its results use the members above
};

} // namespace drivelink::gui
