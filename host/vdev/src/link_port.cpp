#include "link_port.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace vdev
{
using drivelink::link::ReceiveEvent;
using drivelink::link::Result;
using drivelink::link::WriteStatus;

class LinkPort::Transport final : public drivelink::link::ByteTransport
{
public:
    explicit Transport(LinkPort &port) : m_port(port) {}

    Connection connection() const override
    {
        std::lock_guard lock(m_port.m_mutex);
        return m_port.m_connection;
    }
    bool isOpen(Connection token) const override
    {
        std::lock_guard lock(m_port.m_mutex);
        return m_port.m_open && !m_port.m_interrupted && token == m_port.m_connection;
    }
    void setTxReadyCallback(TxReadyCallback callback, void *ctx) override
    {
        std::lock_guard lock(m_port.m_mutex);
        m_port.m_tx_ready = callback;
        m_port.m_tx_ready_ctx = ctx;
    }
    ReceiveEvent waitForReceive(uint32_t timeout_ms) override
    {
        std::unique_lock lock(m_port.m_mutex);
        const auto ready = [this] { return !m_port.m_input.empty() || m_port.m_interrupted; };
        if (ready()) { return ReceiveEvent::Wake; }
        m_port.m_receiver_waits = true;
        if (std::exchange(m_port.m_wants_settled, false))
        {
            lock.unlock();
            m_port.m_hooks.attention();
            lock.lock();
        }
        m_port.m_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
        m_port.m_receiver_waits = false;
        return ReceiveEvent::Wake;
    }
    size_t read(std::span<uint8_t> bytes) override { return readFor(connection(), bytes); }
    size_t readFor(Connection token, std::span<uint8_t> bytes) override
    {
        std::unique_lock lock(m_port.m_mutex);
        if (token != m_port.m_connection) { return 0; }
        const auto n = std::min(bytes.size(), m_port.m_input.size());
        std::copy_n(m_port.m_input.begin(), n, bytes.begin());
        m_port.m_input.erase(m_port.m_input.begin(), m_port.m_input.begin() + static_cast<std::ptrdiff_t>(n));
        const bool room = m_port.m_wants_room != 0 && kReceiveBytes - m_port.m_input.size() >= m_port.m_wants_room;
        if (room) { m_port.m_wants_room = 0; }
        lock.unlock();
        if (room) { m_port.m_hooks.attention(); }
        return n;
    }
    bool write(std::span<const uint8_t> bytes) override
    {
        return writeFor(connection(), bytes) == WriteStatus::Accepted;
    }
    WriteStatus writeFor(Connection token, std::span<const uint8_t> bytes) override
    {
        {
            std::lock_guard lock(m_port.m_mutex);
            if (m_port.m_interrupted || !m_port.m_open || token != m_port.m_connection) { return WriteStatus::Invalidated; }
            if (m_port.m_output.size() + m_port.m_writing + bytes.size() > kSendBytes) { return WriteStatus::WouldBlock; }
            // Asked only once the frame has its place: a frame that is written again counts once.
            if (m_port.m_hooks.loses(bytes)) { return WriteStatus::Accepted; }
            m_port.m_output.insert(m_port.m_output.end(), bytes.begin(), bytes.end());
        }
        m_port.m_hooks.attention();
        return WriteStatus::Accepted;
    }
    Result drain(uint32_t timeout_ms) override
    {
        std::unique_lock lock(m_port.m_mutex);
        const auto empty = [this] { return m_port.m_output.empty() && m_port.m_writing == 0; };
        const bool ended = m_port.m_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                                     [&] { return empty() || m_port.m_interrupted; });
        if (!ended) { return Result::Timeout; }
        // A client may close as soon as it has read a reply: what got out, got out.
        return empty() && !m_port.m_unsent ? Result::Ok : Result::Io;
    }

private:
    LinkPort &m_port;
};

std::unique_ptr<drivelink::link::ByteTransport> LinkPort::transport() { return std::make_unique<Transport>(*this); }

void LinkPort::open(bool new_connection)
{
    {
        std::lock_guard lock(m_mutex);
        if (new_connection) { ++m_connection; }
        m_input.clear();
        m_output.clear();
        m_writing = 0;
        m_unsent = false;
        m_wants_settled = false;
        m_wants_room = 0;
        m_open = true;
    }
    m_changed.notify_all();
}

void LinkPort::lose()
{
    {
        std::lock_guard lock(m_mutex);
        m_open = false;
        m_unsent = m_unsent || !m_output.empty();
        m_output.clear();
        m_wants_room = 0;
    }
    m_changed.notify_all();
}

bool LinkPort::isOpen() const
{
    std::lock_guard lock(m_mutex);
    return m_open;
}

bool LinkPort::settled()
{
    std::lock_guard lock(m_mutex);
    const bool settled = m_input.empty() && m_receiver_waits && m_writing == 0;
    m_wants_settled = !settled;
    return settled;
}

bool LinkPort::hasRoom(size_t n)
{
    std::lock_guard lock(m_mutex);
    const bool room = kReceiveBytes - m_input.size() >= n;
    m_wants_room = room ? 0 : n;
    return room;
}

void LinkPort::received(std::span<const uint8_t> bytes)
{
    if (bytes.empty()) { return; }
    {
        std::lock_guard lock(m_mutex);
        m_input.insert(m_input.end(), bytes.begin(), bytes.end());
    }
    m_changed.notify_all();
}

std::vector<uint8_t> LinkPort::take()
{
    std::lock_guard lock(m_mutex);
    if (m_writing != 0) { return {}; }
    m_writing = m_output.size();
    return std::exchange(m_output, {});
}

void LinkPort::sent(bool all)
{
    drivelink::link::ByteTransport::TxReadyCallback ready = nullptr;
    void *ctx = nullptr;
    {
        std::lock_guard lock(m_mutex);
        m_writing = 0;
        m_unsent = m_unsent || !all;
        ready = m_tx_ready;
        ctx = m_tx_ready_ctx;
    }
    m_changed.notify_all();
    // The Link that set it ends on this thread too, so it is still there.
    if (ready != nullptr) { ready(ctx); }
}

void LinkPort::interrupt(bool on)
{
    {
        std::lock_guard lock(m_mutex);
        m_interrupted = on;
    }
    m_changed.notify_all();
}

} // namespace vdev
