#pragma once

#include <drivelink/model.hpp>
#include <drivelink/ports.hpp>
#include "rows.hpp"
#include <QDateTime>
#include <QSettings>
#include <QVariantList>
#include <functional>
#include <optional>

namespace drivelink::gui {

// Readable text for device refusals and codes. Only core/system ids are
// named here; module text comes from the device's descriptors.
QString refusalText(uint8_t result, uint8_t detail);
QString errorText(const Error &);
QString resetReasonText(uint8_t reason);
QString disarmReasonText(uint8_t reason);
QString diagSourceName(const DeviceSnapshot &, uint8_t source);

// Loop statistics read from the GUI's subscription groups.
struct LoopRunTime { uint32_t last_us=0, max_us=0; uint64_t counter=0; };

// The Device page's loop table: one row per loop instance, keyed by loop id
// (ids can have gaps). Budget is computed on the host: run time over period.
struct LoopTableRow {
    uint8_t id=0, state=0; QString name, core; uint32_t rate=0; bool realtime=false, running=false;
    std::optional<uint32_t> overruns; std::optional<LoopRunTime> run; QString note;
};
class LoopTable final : public ListRows<LoopTableRow> {
public:
    using ListRows::ListRows;
    enum Role { LoopId=Qt::UserRole+1, Name, RateHz, Realtime, Core, Running, State, LastRunUs,
                MaxRunUs, Budget, Overruns, HasRunTime, RunTimeNote };
    QVariant data(const QModelIndex &,int) const override;
    QHash<int,QByteArray> roleNames() const override;
    void reset(const std::shared_ptr<const DeviceSnapshot> &);
    void setStatus(const StatusFrame *);
    void setRunTime(uint8_t loop, std::optional<LoopRunTime>, const QString &note={});
    // Pure helper, tested: fraction of the period spent running (0 when unknown).
    static double budget(uint32_t run_us, uint32_t rate_hz);
private:
    static void setStatusRows(std::vector<Row> &, const StatusFrame *);
};

// Diagnostic entries with the device's own code names, severities and flags.
struct FaultListRow { DiagEntry entry; QString source, name, label; uint8_t severity=0, kind=0, flags=0; };
class FaultList final : public ListRows<FaultListRow> {
public:
    using ListRows::ListRows;
    enum Role { Source=Qt::UserRole+1, SourceName, InstanceId, Code, Name, Severity, Kind, Disarms,
                BlocksArm, Active, Occurred, Count, InstanceLabel };
    QVariant data(const QModelIndex &,int) const override;
    QHash<int,QByteArray> roleNames() const override;
    void reset(const std::shared_ptr<const DeviceSnapshot> &);
    int activeCount() const;
};

// A newest-first list kept as an array in the GUI's settings file, one row per
// value of its key field, at most `limit` rows. Every write reads it back.
class RecentList {
public:
    QVariantList list() const { return m_cache; }
    QString path() const { return m_path; }
protected:
    using ReadRow=std::function<QVariantMap(const QSettings &)>;
    using WriteRow=std::function<void(QSettings &, const QVariantMap &)>;
    // An empty path uses the application's configuration directory. A stored
    // row whose key field is empty is skipped.
    RecentList(QString path, QString array, const char *key, int limit, ReadRow, WriteRow);
    // Drops the row with this key, puts `row` first when given, and writes.
    void put(const QString &key, const QVariantMap &row={});
    QString m_path;
private:
    QString m_array;
    const char *m_key;
    int m_limit;
    ReadRow m_readRow;
    WriteRow m_writeRow;
    QVariantList m_cache; // read once; every write refreshes it
    QVariantList read() const;
};

// Recently connected devices keyed by device id (QSettings, newest first).
class RecentDevices final : public RecentList {
public:
    static constexpr int kLimit=8;
    // An empty path uses the application's configuration directory.
    explicit RecentDevices(QString path={});
    void remember(const QString &id, const QString &name, const QString &endpoint, int baud,
                  const QString &firmware, const QDateTime &when=QDateTime::currentDateTimeUtc());
    void forget(const QString &id);
    // The most recent device seen on an endpoint, for the port list.
    QVariantMap onEndpoint(const QString &endpoint) const;
    // The last firmware update this GUI ran on a device (Firmware card).
    void recordUpdate(const QString &id, const QString &text);
    QString lastUpdate(const QString &id) const;
};

// Ports from libdrivelink plus the device last seen on each one.
QVariantList portRows(const std::vector<SerialPortInfo> &, const RecentDevices &, const QString &activeEndpoint);
} // namespace drivelink::gui
