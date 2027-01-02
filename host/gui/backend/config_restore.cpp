#include "config_restore.hpp"

#include "connection.hpp"
#include "drivelink/update/cache.hpp"
#include "drivelink/update/error.hpp"
#include "firmware_view.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <drivelink/config_yaml.hpp>
#include <expected>

namespace drivelink::gui {
namespace {
constexpr qint64 kMaxBytes = 1 << 20;
// A backup leaves out every setting at its default, so those go back to it. The device's ID is checked here, with a question of its own.
constexpr ConfigOptions kOptions{.patch = false, .reset_defaults = true, .force_device = true};

QString tr(const char *text) { return QCoreApplication::translate("Restore", text); }
QString text(const std::string &value) { return QString::fromStdString(value); }

QStringList lines(const ConfigIssues &issues)
{
    QStringList all;
    for (const auto &issue : issues) {
        all << (issue.path.empty() || issue.path == "$" ? sentence(text(issue.message)) : text(issue.path) + QStringLiteral(": ") + text(issue.message));
    }
    return all;
}

// What a refusal of the library itself says; it has no result of the device.
QString problemOf(const Error &error)
{
    return sentence(error.kind == ErrorKind::Rejected && error.result == 0 ? QString::fromUtf8(error.what()) : errorText(error));
}

QString scalarText(const std::optional<ConfigScalar> &value)
{
    if (!value) {
        return tr("not set");
    }
    return std::visit([](const auto &scalar) -> QString {
        using T = std::decay_t<decltype(scalar)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
            return tr("none");
        } else if constexpr (std::is_same_v<T, bool>) {
            return scalar ? tr("on") : tr("off");
        } else if constexpr (std::is_same_v<T, std::string>) {
            return text(scalar);
        } else if constexpr (std::is_same_v<T, double>) {
            return QString::number(scalar, 'g', 7); // the device has 32 bits
        } else {
            return QString::number(scalar);
        }
    }, *value);
}

QString nameText(const std::string &name) { return name.empty() ? tr("none") : text(name); }

QVariantList paramRows(const std::vector<ConfigParamChange> &params)
{
    QVariantList rows;
    for (const auto &param : params) {
        rows.append(QVariantMap{{"name", text(param.name)}, {"from", scalarText(param.before)}, {"to", scalarText(param.after)}});
    }
    return rows;
}

QVariantMap layoutRow(const ConfigLayoutChange &change, bool loop)
{
    static const QString actions[] = {QStringLiteral("add"), QStringLiteral("remove"), QStringLiteral("replace"), QString()};
    // "imu.i2c in control": what it is now, or what it becomes.
    const auto place = [&](const std::optional<std::string> &type, const std::optional<std::string> &owner) {
        return loop || !type ? QString() : owner ? tr("%1 in %2").arg(text(*type), text(*owner)) : text(*type);
    };
    const auto before = place(change.before_type, change.before_loop);
    const auto after = place(change.after_type, change.after_loop);
    const auto detail = before.isEmpty() || after.isEmpty() || before == after ? (after.isEmpty() ? before : after)
                                                                              : tr("%1 → %2").arg(before, after);
    return {{"title", loop ? tr("Loop %1").arg(text(change.label)) : text(change.label)}, {"action", actions[size_t(change.action)]},
            {"detail", detail},
            // What goes away needs no values.
            {"params", change.action == ConfigLayoutAction::Remove ? QVariantList() : paramRows(change.params)}};
}
} // namespace

QVariantList differenceRows(const ConfigDiff &diff)
{
    QVariantList rows;
    if (diff.name) {
        rows.append(QVariantMap{{"title", tr("Device name")}, {"action", QString()}, {"detail", QString()},
                                {"params", QVariantList{QVariantMap{{"name", tr("name")}, {"from", nameText(diff.name->first)}, {"to", nameText(diff.name->second)}}}}});
    }
    if (!diff.system.empty()) {
        rows.append(QVariantMap{{"title", tr("Device settings")}, {"action", QString()}, {"detail", QString()}, {"params", paramRows(diff.system)}});
    }
    for (const auto &change : diff.loops) {
        rows.append(layoutRow(change, true));
    }
    for (const auto &change : diff.instances) {
        rows.append(layoutRow(change, false));
    }
    return rows;
}

QVariantMap restoreOutcome(const ConfigApplyResult &result)
{
    const bool restart = result.pending_reboot.value_or(false);
    if (result.ok()) {
        return {{"headline", tr("The configuration is restored and saved.")}, {"tone", restart ? "pending" : "ok"}, {"restart", restart},
                {"explanation", restart ? tr("The device uses all of it after a restart.") : QString()}};
    }
    QStringList why = lines(result.issues);
    if (result.error) {
        why << problemOf(*result.error);
    }
    if (result.verification) {
        why << lines(result.verification->issues);
        for (const auto &instance : result.verification->non_running) {
            why << tr("%1 doesn't run").arg(text(instance.label));
        }
    }
    const bool unknown = result.error && (result.error->outcome_unknown || result.error->boot_changed);
    if (!unknown) { // it has words of its own below
        for (const auto &warning : result.warnings) {
            why << sentence(text(warning));
        }
    }
    const bool untouched = result.completed_operations == 0 && !result.saved && !unknown;
    QString headline;
    if (result.saved) {
        headline = tr("The configuration is saved, but the check after it failed.");
    } else if (unknown) {
        headline = tr("It isn't known how much was restored.");
        why << tr("Nothing is sent again by itself. Choose the backup again to see what still differs.");
    } else if (untouched || result.rollback == ConfigRollbackState::Restored) {
        headline = tr("Nothing was restored. The device has its configuration from before.");
    } else {
        headline = tr("The restoring stopped, and its changes couldn't be taken back.");
        if (result.rollback_error) {
            why << problemOf(*result.rollback_error);
        }
        why << tr("They aren't saved: a restart of the device drops them.");
    }
    return {{"headline", headline}, {"tone", "fault"}, {"restart", result.saved && restart}, {"explanation", why.join('\n')}};
}

ConfigRestore::ConfigRestore(LocalConnection &connection, QObject *parent) : QObject(parent), m_connection(connection)
{
    connect(&m_connection, &Connection::changed, this, &ConfigRestore::follow);
    m_blocked = m_connection.restoreBlocked();
}

QUrl ConfigRestore::folder()
{
    try {
        return QUrl::fromLocalFile(QString::fromStdU16String(update::userFolders().backups.u16string()));
    } catch (const update::UpdateError &) {
        return {};
    }
}

void ConfigRestore::choose(const QString &fileOrUrl)
{
    if (m_state == State::Restoring || !m_connection.restoreBlocked().isEmpty()) {
        return;
    }
    const auto path = chosenPath(fileOrUrl);
    const auto serial = ++m_serial;
    const auto job = QStringLiteral("backup-%1").arg(serial);
    m_fileName = QFileInfo(path).fileName();
    m_device = m_connection.deviceId();
    m_config.reset();
    m_snapshot.reset();
    m_plan.reset();
    m_problems.clear();
    m_outcome.clear();
    if (const auto why = path.isEmpty() ? tr("This isn't a file of this computer") : m_jobs.blocked(job); !why.isEmpty()) {
        m_problems << why;
        m_state = State::Review;
        show();
        return;
    }
    m_state = State::Reading;
    show();
    using Read = std::expected<DeviceConfig, QStringList>;
    m_jobs.start(FileJobs::Read, job, [path](const picker::Stopped & /*stopped*/) -> Read {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return std::unexpected(QStringList{tr("The file can't be read: %1").arg(file.errorString())});
        }
        const auto bytes = file.read(kMaxBytes + 1);
        if (file.error() != QFileDevice::NoError) {
            return std::unexpected(QStringList{tr("The file can't be read: %1").arg(file.errorString())});
        }
        if (bytes.size() > kMaxBytes) {
            return std::unexpected(QStringList{tr("The file is too large for a configuration")});
        }
        auto config = parseConfigYaml(std::string_view(bytes.constData(), size_t(bytes.size())));
        return config ? Read(std::move(*config)) : std::unexpected(lines(config.error()));
    }, [this, serial](Read read) {
        if (m_serial != serial || m_state != State::Reading) {
            return; // closed, or another file was chosen
        }
        m_state = State::Review;
        if (read) {
            m_config = std::make_shared<const DeviceConfig>(std::move(*read));
            compare();
        } else {
            m_problems = read.error();
        }
        show();
    });
}

// Again for every change of the device, so that what is shown is what would be restored.
void ConfigRestore::compare()
{
    m_snapshot = m_connection.snapshot();
    m_plan.reset();
    m_problems.clear();
    auto plan = planConfig(*m_snapshot, *m_config, kOptions);
    if (plan) {
        m_plan = std::move(*plan);
    } else {
        m_problems = lines(plan.error());
    }
}

void ConfigRestore::follow()
{
    if (m_state == State::Reading || m_state == State::Review) {
        if (!m_connection.ready() || m_connection.deviceId() != m_device) {
            end({{"headline", tr("The device was disconnected or restarted. Nothing was restored.")}, {"tone", "info"}});
            return;
        }
        if (m_config && m_snapshot != m_connection.snapshot()) {
            compare();
        }
    }
    show();
}

void ConfigRestore::restore(bool other)
{
    if (m_state != State::Review || !m_plan || !m_plan->hasChanges() || !m_connection.restoreBlocked().isEmpty() ||
        (!other && !m_view["other"].toString().isEmpty())) {
        return;
    }
    m_state = State::Restoring;
    const bool started = m_connection.restoreConfiguration(m_snapshot, m_config, kOptions, [self = QPointer(this)](const ConfigApplyResult &result) {
        if (self) {
            self->end(restoreOutcome(result));
        }
    });
    if (!started) {
        m_state = State::Review;
    }
    show();
}

void ConfigRestore::end(const QVariantMap &outcome)
{
    m_state = State::Ended;
    m_outcome = outcome;
    m_config.reset();
    m_snapshot.reset();
    m_plan.reset();
    show();
}

void ConfigRestore::close()
{
    if (m_state == State::None || m_state == State::Restoring) {
        return;
    }
    m_state = State::None;
    m_config.reset();
    m_snapshot.reset();
    m_plan.reset();
    m_problems.clear();
    m_outcome.clear();
    show();
}

void ConfigRestore::show()
{
    static const char *const names[] = {"", "reading", "review", "restoring", "ended"};
    QVariantMap view{{"state", QLatin1String(names[int(m_state)])}, {"fileName", m_fileName}};
    if (m_state == State::Ended) {
        view.insert(m_outcome);
    } else if (m_state != State::None) {
        view["problems"] = m_problems;
    }
    if (m_config) {
        const auto id = m_config->id ? text(*m_config->id) : QString();
        const auto name = m_config->name ? text(*m_config->name) : QString();
        view["device"] = name.isEmpty() ? id : id.isEmpty() ? name : tr("%1 (%2)").arg(name, id);
        view["other"] = id.isEmpty() ? tr("The file doesn't say which device it is of.")
                        : id != m_device ? tr("This is the backup of another device.") : QString();
    }
    if (m_plan) {
        view["rows"] = differenceRows(m_plan->diff);
        view["restart"] = m_plan->reboot_required;
    }
    // Every status of the device comes here, and QML gets only news.
    const auto blocked = m_connection.restoreBlocked();
    if (view != m_view || blocked != m_blocked) {
        m_view = view;
        m_blocked = blocked;
        emit changed();
    }
}

} // namespace drivelink::gui
