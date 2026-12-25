#include "picker_filesystem.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStorageInfo>
#ifdef Q_OS_WIN
#include <QRegularExpression>
#endif

#include <algorithm>
#include <filesystem>

namespace drivelink::gui::picker {
namespace {

namespace fs = std::filesystem;

QString text(const char *value)
{
    return QCoreApplication::translate("FilePicker", value);
}

fs::path nativePath(const QString &path)
{
#ifdef Q_OS_WIN
    return QDir::toNativeSeparators(path).toStdWString();
#else
    return QFile::encodeName(path).toStdString();
#endif
}

QString qtName(const fs::path &name)
{
#ifdef Q_OS_WIN
    return QString::fromStdWString(name.native());
#else
    return QFile::decodeName(name.c_str());
#endif
}

qsizetype rootLength(const QString &path)
{
#ifdef Q_OS_WIN
    if (path.startsWith(QLatin1String("//"))) {
        const qsizetype share = path.indexOf(u'/', 2);
        if (share <= 2 || path.at(2) == u'.' || path.at(2) == u'?') {
            return 0;
        }
        const qsizetype end = path.indexOf(u'/', share + 1);
        if (share + 1 == path.size() || end == share + 1) {
            return 0;
        }
        return end < 0 ? path.size() : end + 1;
    }
    return path.size() >= 3 && path.at(0).isLetter() && path.at(1) == u':' && path.at(2) == u'/' ? 3 : 0;
#else
    return path.startsWith(u'/') ? 1 : 0;
#endif
}

QString withoutTrailingSeparators(QString path)
{
    const auto root = rootLength(path);
    while (path.size() > root && path.endsWith(u'/')) {
        path.chop(1);
    }
    return path;
}

QString notBrowsable()
{
    return text("This folder is missing, disconnected or not readable.");
}

Kind kind(const QFileInfo &info)
{
    if (info.isDir()) {
        return Kind::Directory;
    }
    if (info.isFile()) {
        return Kind::File;
    }
    if (!info.exists()) {
        return info.isSymbolicLink() ? Kind::BrokenLink : Kind::Missing;
    }
    return Kind::Other;
}

} // namespace

QString localPath(const QUrl &url)
{
    if (!url.isValid() || !url.isLocalFile() || url.hasQuery() || url.hasFragment() ||
        url.port() != -1 || !url.userInfo().isEmpty()) {
        return {};
    }
#ifndef Q_OS_WIN
    // Remote file hosts on Linux are not local mounts. The local host's
    // file URL may nevertheless carry the conventional localhost authority.
    if (!url.host().isEmpty()) {
        if (url.host() != QLatin1String("localhost")) {
            return {};
        }
        QUrl local = url;
        local.setHost({});
        return localPath(local);
    }
#endif
    const QString path = QDir::fromNativeSeparators(url.toLocalFile());
    return rootLength(path) && !path.contains(QChar::Null) ? path : QString{};
}

QString childPath(const QString &folder, const QString &leaf)
{
    if (folder.isEmpty() || leaf.isEmpty()) {
        return {};
    }
    return folder.endsWith(u'/') ? folder + leaf : folder + u'/' + leaf;
}

QString enteredPath(const QString &folder, const QString &text)
{
    if (text.isEmpty() || text.contains(QChar::Null)) {
        return {};
    }
    if (text.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        return localPath(QUrl(text, QUrl::StrictMode));
    }
    if (text.contains(QLatin1String("://"))) {
        return {};
    }
    const QString path = QDir::fromNativeSeparators(text);
    if (rootLength(path)) {
        return path;
    }
#ifdef Q_OS_WIN
    // A drive-relative name or an incomplete UNC path is not anchored to
    // the current picker folder.
    if (path.startsWith(u'/') || path.indexOf(u':') == 1) {
        return {};
    }
#endif
    return childPath(folder, path);
}

QString parentPath(const QString &path)
{
    const QString trimmed = withoutTrailingSeparators(path);
    const auto root = rootLength(trimmed);
    if (!root || trimmed.size() <= root) {
        return {};
    }
    return trimmed.left(std::max(root, trimmed.lastIndexOf(u'/')));
}

QString displayPath(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

QString leafName(const QString &path)
{
    const QString trimmed = withoutTrailingSeparators(path);
    return trimmed.mid(trimmed.lastIndexOf(u'/') + 1);
}

Qt::CaseSensitivity nameCase()
{
#ifdef Q_OS_WIN
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

QString withSuffix(QString leaf, const QString &suffix, const QStringList &acceptedSuffixes)
{
    if (!suffix.isEmpty() && !leaf.endsWith(suffix, Qt::CaseInsensitive) &&
        std::none_of(acceptedSuffixes.cbegin(), acceptedSuffixes.cend(),
                     [&](const QString &ending) { return !ending.isEmpty() && leaf.endsWith(ending, Qt::CaseInsensitive); })) {
        leaf += suffix;
    }
    return leaf;
}

bool validLeaf(const QString &leaf)
{
    if (leaf.isEmpty() || leaf == QLatin1String(".") || leaf == QLatin1String("..") ||
        leaf.contains(u'/') || leaf.contains(QChar::Null)) {
        return false;
    }
#ifdef Q_OS_WIN
    static const QRegularExpression invalid(
        QStringLiteral(R"([<>:"\\|?*\x00-\x1f]|[. ]$|^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]) *(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    return !invalid.match(leaf).hasMatch();
#else
    return true;
#endif
}

QList<Place> standardPlaces()
{
    return {{text("Home"), QDir::homePath()},
            {text("Documents"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)},
            {text("Downloads"), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)}};
}

QList<Place> mountedPlaces()
{
    QList<Place> out;
    for (const auto &volume : QStorageInfo::mountedVolumes()) {
        if (!volume.rootPath().isEmpty()) {
            out.append({volume.displayName(), volume.rootPath()});
        }
    }
    return out;
}

Listing listFolder(const QString &path, const Stopped &stopped)
{
    Listing out{withoutTrailingSeparators(path), {}, {}};
    std::error_code error;
    for (fs::directory_iterator it(nativePath(out.folder), error), end;
         !error && it != end && !stopped(); it.increment(error)) {
        const QString name = qtName(it->path().filename());
        const QFileInfo file(childPath(out.folder, name));
        const auto type = kind(file);
        out.rows.append({name, type, type == Kind::File ? file.size() : 0,
                         file.lastModified(), file.isHidden()});
    }
    if (error) {
        out.rows.clear();
        out.error = notBrowsable();
    }
    return out;
}

Kind pathKind(const QString &path)
{
    return kind(QFileInfo(path));
}

QString checkOpen(const QString &path)
{
    if (pathKind(path) != Kind::File) {
        return text("Choose an existing regular file.");
    }
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString{} : text("This file cannot be opened for reading.");
}

QString checkDirectory(const QString &path)
{
    std::error_code error;
    fs::directory_iterator listing(nativePath(path), error);
    return error ? notBrowsable() : QString{};
}

SaveCheck checkSave(const QString &folder, const QString &leaf)
{
    if (!validLeaf(leaf)) {
        return {{}, text("Enter a valid file name.")};
    }
    const QFileInfo parent(folder);
    if (!parent.isDir() || !parent.isWritable()) {
        return {{}, text("This destination folder is unavailable or not writable.")};
    }
    Destination result;
    result.path = childPath(folder, leaf);
    std::error_code error;
    const auto status = fs::symlink_status(nativePath(result.path), error);
    if (status.type() == fs::file_type::not_found) {
        return {result, {}};
    }
    if (error) {
        return {{}, text("Cannot check the destination file.")};
    }
    const QFileInfo file(result.path);
    if (!file.isFile() || !file.isWritable()) {
        return {{}, text("The destination is not a writable regular file.")};
    }
    result.exists = true;
    result.canonical = file.canonicalFilePath();
    result.linkTarget = file.isSymbolicLink() ? file.symLinkTarget() : QString{};
    result.size = file.size();
    result.modified = file.lastModified();
    result.metadataChanged = file.metadataChangeTime();
    result.created = file.birthTime();
    return {result, {}};
}

QString createFolder(const QString &folder, const QString &leaf)
{
    if (!validLeaf(leaf)) {
        return text("Enter a valid folder name.");
    }
    std::error_code error;
    const bool created = fs::create_directory(nativePath(childPath(folder, leaf)), error);
    return created && !error ? QString{} : text("Could not create this folder. It may already exist.");
}

} // namespace drivelink::gui::picker
