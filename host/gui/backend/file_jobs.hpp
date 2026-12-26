#pragma once

#include "picker_filesystem.hpp"

#include <QObject>
#include <QPointer>
#include <QThread>
#include <QVariant>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace drivelink::gui {

// A dialog's file URL or a plain path as a local path; empty for any other URL.
QString chosenPath(const QString &fileOrUrl);

// The destination the picker checked before it accepted a save
// (FilePicker::acceptedTarget); none for a caller without a picker.
std::optional<picker::Destination> checkedTarget(const QVariant &target);

// Writes a file through a temporary one and a rename, so that no half-written
// file is left: "" or why not. With `expected` it refuses a destination that
// isn't as the picker showed it (gui_file_picker/D-10). `stopped` is asked last.
QString writeAtomically(const QString &path, const QByteArray &bytes,
                        const std::optional<picker::Destination> &expected = std::nullopt,
                        const picker::Stopped &stopped = {});

// File work of one owner, off the GUI thread (gui_file_picker/D-8, gui_file_picker/D-11).
//
// Every job has its own detached QThread and only copied inputs: a filesystem
// call that hangs can't be cancelled, and nothing here waits for one except
// finishWrites() and the destructor, both bounded. `done` runs on the GUI
// thread, also after stop(), and never once the FileJobs is gone.
class FileJobs {
public:
    enum Kind { Read, Write };
    static constexpr int kMaxJobs = 4;
    static constexpr int kFinishMs = 5000;

    FileJobs() = default;
    FileJobs(const FileJobs &) = delete;
    FileJobs &operator=(const FileJobs &) = delete;
    ~FileJobs();

    // Why no job can start on this path now ("" when one can): another job
    // still has the path, or too many are unfinished.
    QString blocked(const QString &path) const;
    // Whether a job, also a stopped one, still has this path.
    bool holds(const QString &path) const;

    // Runs `work(stopped)` and then `done(result)`. The caller checks blocked().
    template <typename Work, typename Done>
    void start(Kind kind, const QString &path, Work work, Done done)
    {
        using Result = std::invoke_result_t<Work &, const picker::Stopped &>;
        auto result = std::make_shared<std::optional<Result>>();
        auto stop = std::make_shared<std::atomic<bool>>(false);
        // A QThread, not std::thread: Qt's adopted threads can fault on MinGW teardown.
        auto *thread = QThread::create([work = std::move(work), before = m_beforeIo, path, result, stop]() mutable {
            if (before) {
                before(path);
            }
            result->emplace(work([stop] { return stop->load(); }));
        });
        m_jobs.append({kind, path, thread, stop});
        QObject::connect(thread, &QThread::finished, &m_context,
                         [this, thread, result, done = std::move(done)]() mutable {
            m_jobs.removeIf([thread](const Job &job) { return job.thread == thread; });
            done(std::move(**result));
        });
        QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        thread->start();
    }

    // Asks this path's job to end without effect. A write that has reached its
    // commit still lands; the job keeps the path until it ends.
    void stop(const QString &path);
    // Stops it and waits until it let go of the file, at most kFinishMs: for a
    // write that can't be put off. Its result is still delivered later.
    void release(const QString &path);

    // For an owner that goes away: waits for the writes in flight, together at
    // most kFinishMs, and delivers the results that are in.
    void finishWrites();

    // Tests block a job at its start. The hook is copied into the job.
    void setBeforeIoForTest(std::function<void(const QString &)> hook) { m_beforeIo = std::move(hook); }

private:
    struct Job {
        Kind kind;
        QString path;
        QPointer<QThread> thread;
        std::shared_ptr<std::atomic<bool>> stop;
    };
    void waitForWrites(); // once

    QList<Job> m_jobs;
    std::function<void(const QString &)> m_beforeIo;
    bool m_waited = false;
    QObject m_context;
};

} // namespace drivelink::gui
