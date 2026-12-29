#pragma once

// The host's side of a native Link for tests of the production CoreLink and diagnostics Reporter:
// frames go in as the host sends them, and what the link writes comes back by its message type.
// CoreLink's command task runs only by core_os::native::runManualTask("core_cfg") while scheduling
// is manual.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "core/status.hpp"
#include "core_link_platform_config.hpp"
#include "doctest.h"
#include "drivelink/link.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/scanner.hpp"

namespace core_link_test {

namespace defs = drivelink::protocol::defs;
namespace cw = drivelink::protocol::core_wire;
using Payload = std::vector<uint8_t>;

/// What `core::platform::sampleCpuLoad()` and `diag::activeErrorCount()` answer.
inline constexpr std::array<uint8_t, 2> kCpuLoad{12, 34};
inline std::atomic<uint8_t> g_active_errors{0};

class Transport final : public drivelink::link::ByteTransport {
public:
    void send(uint8_t type, std::span<const uint8_t> payload)
    {
        std::vector<uint8_t> frame(drivelink::protocol::frameSize(payload.size()));
        REQUIRE(drivelink::protocol::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size()) ==
                frame.size());
        sendRaw(frame);
    }
    /// Bytes as they are, for a broken frame.
    void sendRaw(std::span<const uint8_t> bytes)
    {
        std::lock_guard lock(m_mutex);
        m_input.insert(m_input.end(), bytes.begin(), bytes.end());
        m_received = true;
        m_changed.notify_all();
    }
    /// While blocked, every write is refused with WouldBlock, so the link's command buffers fill up.
    void block(bool blocked)
    {
        TxReadyCallback ready = nullptr;
        void *ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            m_blocked = blocked;
            ready = m_ready;
            ctx = m_ready_ctx;
        }
        if (ready != nullptr) { ready(ctx); }
    }
    /// Block now, and unblock at the `tries`th time from now that the link asks whether the
    /// connection is open. It does so once in each attempt to send a reply or an event.
    void blockForTries(int tries)
    {
        block(true);
        m_tries_left.store(tries);
    }
    /// The host is gone: the connection keeps its token and reads closed, as the H723's USB does.
    void lose() { m_open.store(false); }
    /// The next host: a new connection, open.
    void reconnect()
    {
        ++m_connection;
        m_open.store(true);
    }
    /// How often the link has asked whether the connection is open: at least once in each attempt
    /// to send a reply or an event.
    unsigned attempts() const { return m_attempts.load(); }
    /// What drain() answers.
    void failDrain(drivelink::link::Result result) { m_drain.store(result); }

    drivelink::link::Connection connection() const override { return m_connection.load(); }
    bool isOpen(drivelink::link::Connection token) const override
    {
        ++m_attempts;
        if (m_tries_left.load() > 0 && m_tries_left.fetch_sub(1) == 1) { const_cast<Transport *>(this)->block(false); }
        return open(token);
    }
    void setTxReadyCallback(TxReadyCallback callback, void *ctx) override
    {
        std::lock_guard lock(m_mutex);
        m_ready = callback;
        m_ready_ctx = ctx;
    }
    drivelink::link::ReceiveEvent waitForReceive(uint32_t timeout_ms) override
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return m_received; });
        m_received = false;
        return drivelink::link::ReceiveEvent::Wake;
    }
    size_t read(std::span<uint8_t> out) override
    {
        std::lock_guard lock(m_mutex);
        const auto n = std::min(out.size(), m_input.size());
        std::copy_n(m_input.begin(), n, out.begin());
        m_input.erase(m_input.begin(), m_input.begin() + static_cast<std::ptrdiff_t>(n));
        return n;
    }
    drivelink::link::WriteStatus writeFor(drivelink::link::Connection token, std::span<const uint8_t> bytes) override
    {
        if (!open(token)) { return drivelink::link::WriteStatus::Invalidated; }
        return write(bytes) ? drivelink::link::WriteStatus::Accepted : drivelink::link::WriteStatus::WouldBlock;
    }
    bool write(std::span<const uint8_t> bytes) override
    {
        std::lock_guard lock(m_mutex);
        if (m_blocked) { return false; }
        while (!bytes.empty()) {
            size_t space = 0;
            auto *window = m_scanner.writable(space);
            const auto n = std::min(space, bytes.size());
            std::memcpy(window, bytes.data(), n);
            m_scanner.commit(n);
            bytes = bytes.subspan(n);
            drivelink::protocol::Scanner::Frame frame;
            while (m_scanner.next(frame)) {
                m_frames.emplace_back(frame.msg_type, Payload(frame.payload, frame.payload + frame.len));
            }
        }
        m_changed.notify_all();
        return true;
    }
    drivelink::link::Result drain(uint32_t) override { return m_drain.load(); }

    /// The response to request `seq`, waited for up to `wait` (a hang guard).
    std::optional<Payload> response(uint8_t seq, std::chrono::milliseconds wait = std::chrono::seconds(10))
    {
        return take([seq](uint8_t type, const Payload &p) {
            return type == defs::msg::kCoreResponse && p.size() >= cw::kResponseHeader && p[1] == seq;
        }, wait);
    }
    /// The next frame of `type`, waited for up to `wait`. Taken: a second call gives a later one.
    std::optional<Payload> next(uint8_t type, std::chrono::milliseconds wait = std::chrono::seconds(10))
    {
        return take([type](uint8_t t, const Payload &) { return t == type; }, wait);
    }

private:
    bool open(drivelink::link::Connection token) const { return m_open.load() && token == connection(); }

    template <class Match>
    std::optional<Payload> take(Match match, std::chrono::milliseconds wait)
    {
        std::unique_lock lock(m_mutex);
        std::optional<Payload> found;
        m_changed.wait_for(lock, wait, [&] {
            const auto at = std::ranges::find_if(m_frames, [&](const auto &f) { return match(f.first, f.second); });
            if (at == m_frames.end()) { return false; }
            found = std::move(at->second);
            m_frames.erase(at);
            return true;
        });
        return found;
    }

    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<uint8_t> m_input;
    bool m_received = false;
    bool m_blocked = false;
    TxReadyCallback m_ready = nullptr;
    void *m_ready_ctx = nullptr;
    std::atomic<bool> m_open{true};
    std::atomic<drivelink::link::Connection> m_connection{0};
    mutable std::atomic<unsigned> m_attempts{0};
    mutable std::atomic<int> m_tries_left{0};
    std::atomic<drivelink::link::Result> m_drain{drivelink::link::Result::Ok};
    drivelink::protocol::Scanner m_scanner{drivelink::protocol::kMaxPayload};
    std::vector<std::pair<uint8_t, Payload>> m_frames;
};

/// `retry_ms`: how long the link tries to write a frame that the transport doesn't take.
inline drivelink::link::Config linkConfig(uint32_t retry_ms = 200)
{
    return {core::platform::kMaxPayload, 4, 4, {"test_rx", 8192, 5}, {"test_tx", 8192, 5}, retry_ms};
}

inline std::array<uint8_t, 4> systemRequest(defs::SystemOp op, uint8_t seq)
{
    return {cw::kVersion, seq, static_cast<uint8_t>(defs::Family::System), static_cast<uint8_t>(op)};
}
inline bool responds(const std::optional<Payload> &response, core::Status expected)
{
    return response && (*response)[4] == static_cast<uint8_t>(expected.result) &&
           (*response)[5] == static_cast<uint8_t>(expected.detail);
}

} // namespace core_link_test
