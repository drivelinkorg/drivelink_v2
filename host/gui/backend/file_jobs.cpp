#include "file_jobs.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QSaveFile>
#include <algorithm>
#include <utility>

namespace drivelink::gui {
namespace {

QString text(const char *value)
{
    return QCoreApplication::translate("FileJobs", value);
}

} // namespace

QString chosenPath(const QString &fileOrUrl)
{
    // "C:/x" is a path, not a URL with the scheme "C".
    if (fileOrUrl.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        return picker::localPath(QUrl(fileOrUrl));
    }
    return fileOrUrl.contains(QLatin1String("://")) ? QString{} : fileOrUrl;
}

std::optional<picker::Destination> checkedTarget(const QVariant &target)
{
    return target.canConvert<picker::Destination>() ? std::optional(target.value<picker::Destination>()) : std::nullopt;
}

QString writeAtomically(const QString &path, const QByteArray &bytes,
                        const std::optional<picker::Destination> &expected, const picker::Stopped &stopped)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush()) {
        return file.errorString();
    }
    // The last moment before the rename. It is a check, not a lock: another
    // process can still get in between.
    if (expected) {
        const auto now = picker::checkSave(picker::parentPath(path), picker::leafName(path));
        if (!now.error.isEmpty()) {
            return now.error;
        }
        if (now.destination != *expected) {
            return text("the file changed after you chose it. Nothing was overwritten; choose the destination again");
        }
    }
    if (stopped && stopped()) {
        return text("stopped before the file was written");
    }
    return file.commit() ? QString{} : file.errorString();
}

FileJobs::~FileJobs()
{
    waitForWrites();
}

bool FileJobs::holds(const QString &path) const
{
    return std::any_of(m_jobs.cbegin(), m_jobs.cend(), [&](const Job &job) {
        return job.path.compare(path, picker::nameCase()) == 0;
    });
}

QString FileJobs::blocked(const QString &path) const
{
    if (holds(path)) {
        return text("an earlier operation on this file has not finished");
    }
    return m_jobs.size() < kMaxJobs ? QString{} : text("earlier file operations have not finished");
}

void FileJobs::stop(const QString &path)
{
    for (const auto &job : std::as_const(m_jobs)) {
        if (job.path == path) {
            job.stop->store(true);
        }
    }
}

void FileJobs::release(const QString &path)
{
    stop(path);
    for (const auto &job : std::as_const(m_jobs)) {
        if (job.path == path && job.thread) {
            job.thread->wait(QDeadlineTimer(kFinishMs));
        }
    }
}

void FileJobs::waitForWrites()
{
    if (std::exchange(m_waited, true)) {
        return;
    }
    const QDeadlineTimer deadline(kFinishMs);
    for (const auto &job : std::as_const(m_jobs)) {
        if (job.kind == Write && job.thread) {
            job.thread->wait(deadline);
        }
    }
}

void FileJobs::finishWrites()
{
    waitForWrites();
    QCoreApplication::sendPostedEvents(&m_context, QEvent::MetaCall);
}

} // namespace drivelink::gui
