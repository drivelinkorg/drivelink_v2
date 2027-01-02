#pragma once
// The GUI's settings file when the version of the app changes (distribution/D-DU10a-7).
#include <QString>

namespace drivelink::gui {

// Raise it when an older version would misread what this one writes.
constexpr int kSettingsFormat = 1;

QString defaultSettingsPath();
// The one copy, in the format of the version before. It has no agent tokens.
QString settingsCopyPath(const QString &path);

// Call it once, before anything reads the file. The first start of another version makes the copy. A file in a
// newer format than `format` is replaced by the copy if the copy can be read; otherwise it stays in use as it is.
void prepareSettings(const QString &path, const QString &version, int format = kSettingsFormat);

} // namespace drivelink::gui
