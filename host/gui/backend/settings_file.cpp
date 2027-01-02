#include "settings_file.hpp"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>

namespace drivelink::gui {
namespace {
const QString kFormat = QStringLiteral("file/format");
const QString kVersion = QStringLiteral("file/version");

// Everything but the agent tokens, so that a token that the user forgets is gone.
bool copySettings(const QSettings &from, QSettings &to)
{
    to.clear();
    for (const auto &key : from.allKeys()) {
        if (key != QLatin1String("token") && !key.endsWith(QLatin1String("/token"))) {
            to.setValue(key, from.value(key));
        }
    }
    to.sync();
    return to.status() == QSettings::NoError;
}
} // namespace

QString defaultSettingsPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath(QStringLiteral("drivelink-gui.ini"));
}

QString settingsCopyPath(const QString &path)
{
    return path + QStringLiteral(".before");
}

void prepareSettings(const QString &path, const QString &version, int format)
{
    QSettings file(path, QSettings::IniFormat);
    if (file.value(kVersion).toString() == version) {
        return;
    }
    // Files of 0.3.2 and before have neither key; they are format 1.
    const int found = file.value(kFormat, 1).toInt();
    const auto copy_path = settingsCopyPath(path);
    if (found > format) {
        const QSettings copy(copy_path, QSettings::IniFormat);
        if (QFile::exists(copy_path) && copy.status() == QSettings::NoError && !copy.allKeys().isEmpty() &&
            copy.value(kFormat, 1).toInt() <= format) {
            copySettings(copy, file);
            file.setValue(kFormat, format);
        }
    } else {
        if (!file.allKeys().isEmpty()) {
            QSettings copy(copy_path, QSettings::IniFormat);
            if (!copySettings(file, copy)) {
                qWarning("The settings could not be copied to %s", qPrintable(copy_path));
            }
        }
        file.setValue(kFormat, format);
    }
    file.setValue(kVersion, version);
}

} // namespace drivelink::gui
