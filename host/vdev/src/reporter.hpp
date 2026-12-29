#pragma once

// vdev's own diagnostics reporter: records, latched conditions, counters and queries. All calls but
// the sink are for vdev's main thread. SIM4b replaces it with the device's.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <vector>

#include "core/core.hpp"
#include "core_os/native_diag.hpp"
#include "diag_table.hpp"

namespace vdev
{

class Reporter
{
public:
    /// Queue one event for the client. False: it didn't take it, and it is tried again.
    using Send = std::function<bool(std::span<const uint8_t> event)>;

    /// Takes the core's reports from here on. Make it before the core, destroy it after the core.
    explicit Reporter(Send send);
    ~Reporter();
    Reporter(const Reporter &) = delete;
    Reporter &operator=(const Reporter &) = delete;

    void sendBoot(const core::Core &core);
    /// Send what is due.
    void tick();
    std::vector<uint8_t> answer(std::span<const uint8_t> query, const core::Core &core);

private:
    struct Record
    {
        core_os::native::RecordedReport report;
        uint64_t timestamp;
    };

    void record(const core_os::native::RecordedReport &r);
    void sendLatched(int64_t now);
    void sendRecorded();
    void sendCounterDeltas(int64_t now);
    bool send(size_t n) { return m_send(std::span(m_event).first(n)); }

    const Send m_send;
    diag::detail::SlotTable &m_slots = core_os::native::diagTable();
    std::array<uint8_t, 1024> m_event{};
    uint16_t m_sequence = 0;
    std::array<uint32_t, 254> m_last{}; ///< the counters as last sent

    std::mutex m_mutex; ///< the records, which any task adds to
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization): m_count says which records are written; only those are read
    std::array<Record, 128> m_records{};
    size_t m_head = 0, m_count = 0;
    uint32_t m_dropped = 0;
};

} // namespace vdev
