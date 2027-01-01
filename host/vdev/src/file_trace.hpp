#pragma once

// What the test trace says of the files that vdev writes and erases, and the scenario `slow-writes`.

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "core_os/native_file.hpp"

namespace vdev
{

/// One at a time. Make and destroy it while no file is written.
class FileTrace
{
public:
    explicit FileTrace(bool trace);
    ~FileTrace();
    FileTrace(const FileTrace &) = delete;
    FileTrace &operator=(const FileTrace &) = delete;

    /// Every file takes `ms` longer. 0 ends that.
    void setSlow(unsigned ms) { m_slow_ms = ms; }

    /// Around Core::save(), on its thread: the files between them are the SAVE's.
    void saveBegins();
    void saveEnded();
    struct SaveFiles
    {
        std::chrono::microseconds running{0}; ///< what the file has taken that the SAVE is at
        std::chrono::microseconds all{0};     ///< with those that the SAVE which began last is done with
    };
    SaveFiles saveFiles();

    /// Every few milliseconds: traces each file that isn't done for long, once.
    void traceRunning();

private:
    using Clock = std::chrono::steady_clock;
    struct Running
    {
        std::thread::id thread;
        core_os::native::FileOp op{};
        std::string name;
        Clock::time_point since{};
        bool in_save = false;
        bool traced = false;
    };

    void begins(core_os::native::FileOp op, const std::filesystem::path &path);
    void ended(core_os::Err result, std::chrono::microseconds took);

    const bool m_trace;
    const core_os::native::FileObserver m_observer;
    std::atomic<unsigned> m_slow_ms{0};
    std::mutex m_mutex;
    std::vector<Running> m_running;
    std::chrono::microseconds m_save_done{0};
};

} // namespace vdev
