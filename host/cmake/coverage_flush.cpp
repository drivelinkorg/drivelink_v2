// Coverage builds only (DRIVELINK_COVERAGE_FLUSH, set by tools/coverage.py).
// The host tests stop drivelink-vdev, -cli and -agent with SIGKILL on purpose,
// which skips gcov's at-exit write and loses the process's counts. This thread
// writes and clears the counts every 200 ms, so a kill loses at most the last
// 200 ms; a normal exit stops the thread and gcov writes the rest as usual.
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

extern "C" void __gcov_dump(void);
extern "C" void __gcov_reset(void);

namespace {

class CoverageFlush {
public:
    CoverageFlush() : m_thread([this] { run(); }) {}
    ~CoverageFlush()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_one();
        m_thread.join();
    }
    CoverageFlush(const CoverageFlush &) = delete;
    CoverageFlush &operator=(const CoverageFlush &) = delete;

private:
    void run()
    {
        std::unique_lock lock(m_mutex);
        while (!m_wake.wait_for(lock, std::chrono::milliseconds(200), [this] { return m_stop; })) {
            __gcov_dump();
            __gcov_reset();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    std::thread m_thread;
};

CoverageFlush flush;

} // namespace
