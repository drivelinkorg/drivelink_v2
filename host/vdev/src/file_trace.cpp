#include "file_trace.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>

#include "core_os/clock.hpp"

namespace vdev
{
namespace
{
using core_os::native::FileOp;

// Far above what a file takes, and the second below the host's deadline of 1.5 s.
constexpr std::chrono::milliseconds kSlow{100};
constexpr std::chrono::milliseconds kRunning{500};

thread_local bool t_in_save = false;

const char *name(FileOp op) { return op == FileOp::Erase ? "erase" : "write"; }

template <class Duration> std::chrono::microseconds microseconds(Duration time)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(time);
}
} // namespace

FileTrace::FileTrace(bool trace)
    : m_trace(trace),
      m_observer{[](void *ctx, FileOp op, const std::filesystem::path &path)
                 { static_cast<FileTrace *>(ctx)->begins(op, path); },
                 [](void *ctx, FileOp, const std::filesystem::path &, core_os::Err result, std::chrono::microseconds took)
                 { static_cast<FileTrace *>(ctx)->ended(result, took); },
                 this}
{
    core_os::native::setFileObserver(&m_observer);
}

FileTrace::~FileTrace() { core_os::native::setFileObserver(nullptr); }

void FileTrace::saveBegins()
{
    t_in_save = true;
    std::lock_guard lock(m_mutex);
    m_save_done = {};
}

void FileTrace::saveEnded() { t_in_save = false; }

FileTrace::SaveFiles FileTrace::saveFiles()
{
    std::lock_guard lock(m_mutex);
    SaveFiles files;
    const auto file = std::ranges::find(m_running, true, &Running::in_save);
    if (file != m_running.end()) { files.running = microseconds(Clock::now() - file->since); }
    files.all = m_save_done + files.running;
    return files;
}

// From the thread that writes or erases: the command task, the one that stores the crash counter or the main thread.
void FileTrace::begins(FileOp op, const std::filesystem::path &path)
{
    if (m_trace)
    {
        std::lock_guard lock(m_mutex);
        m_running.push_back({std::this_thread::get_id(), op, path.filename().string(), Clock::now(), t_in_save, false});
    }
    if (const auto ms = m_slow_ms.load(); ms != 0) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
}

void FileTrace::ended(core_os::Err result, std::chrono::microseconds took)
{
    if (!m_trace) { return; }
    std::unique_lock lock(m_mutex);
    const auto found = std::ranges::find(m_running, std::this_thread::get_id(), &Running::thread);
    const auto file = std::move(*found);
    m_running.erase(found);
    if (file.in_save) { m_save_done += took; }
    lock.unlock();
    if (took < kSlow) { return; }
    std::ostringstream out;
    out << "vdev file " << name(file.op) << " slow t_us=" << core_os::nowUs() << " file_us=" << took.count()
        << " in_save=" << file.in_save << " result=" << result << " file=" << file.name << '\n';
    std::cerr << out.str();
}

void FileTrace::traceRunning()
{
    std::ostringstream out;
    {
        std::lock_guard lock(m_mutex);
        for (auto &file : m_running)
        {
            const auto running = Clock::now() - file.since;
            if (file.traced || running < kRunning) { continue; }
            file.traced = true;
            out << "vdev file " << name(file.op) << " running t_us=" << core_os::nowUs()
                << " file_us=" << microseconds(running).count() << " in_save=" << file.in_save << " file=" << file.name << '\n';
        }
    }
    std::cerr << out.str();
}

} // namespace vdev
