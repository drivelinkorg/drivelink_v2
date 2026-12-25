#pragma once

#include <QDateTime>
#include <QList>
#include <QStringList>
#include <QUrl>
#include <functional>

namespace drivelink::gui::picker {

enum class Kind { Missing, Directory, File, BrokenLink, Other };

struct Entry {
    QString name;
    Kind kind;
    qint64 size;
    QDateTime modified;
    bool hidden;
};

struct Listing {
    QString folder;
    QList<Entry> rows;
    QString error;
};

struct Place {
    QString label;
    QString path;
};

struct Destination {
    QString path;
    QString canonical;
    QString linkTarget;
    qint64 size = 0;
    QDateTime modified;
    QDateTime metadataChanged;
    QDateTime created;
    bool exists = false;
    friend bool operator==(const Destination &, const Destination &) = default;
};

struct SaveCheck {
    Destination destination;
    QString error;
};

using Stopped = std::function<bool()>;

// These path functions are lexical: in particular, do not clean out `..`
// while following it may go through a symlink.
QString localPath(const QUrl &url);
QString enteredPath(const QString &folder, const QString &text);
QString childPath(const QString &folder, const QString &leaf);
QString parentPath(const QString &path);
QString displayPath(const QString &path);
QString leafName(const QString &path);
QString withSuffix(QString leaf, const QString &suffix, const QStringList &acceptedSuffixes);
bool validLeaf(const QString &leaf);
Qt::CaseSensitivity nameCase();
QList<Place> standardPlaces();

// Filesystem operations run on picker workers only.
QList<Place> mountedPlaces();
Listing listFolder(const QString &path, const Stopped &stopped);
Kind pathKind(const QString &path);
QString checkOpen(const QString &path);
QString checkDirectory(const QString &path);
SaveCheck checkSave(const QString &folder, const QString &leaf);
QString createFolder(const QString &folder, const QString &leaf);

} // namespace drivelink::gui::picker
