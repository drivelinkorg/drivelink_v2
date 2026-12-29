#pragma once

// The bytes between vdev's socket or PTY and the device's own Link. vdev's main thread does all
// the I/O; the Link's workers and the command task only touch the two bounded buffers here.
// The port outlives a reboot of the device, each boot's Link gets a transport() of its own.

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "drivelink/link.hpp"

namespace vdev
{

class LinkPort
{
public:
    static constexpr size_t kReceiveBytes = 16384;
    /// Two frames of the largest size, as little as keeps streams flowing: with a PTY that nobody
    /// reads, these bytes come out before the reply to the next client's first request.
    static constexpr size_t kSendBytes = 2048;

    /// `attention`: the main thread should call its service function. From any thread, under no
    /// lock. `loses`: whether a frame that the Link sends gets lost; from the Link's TX worker.
    struct Hooks
    {
        std::function<void()> attention;
        std::function<bool(std::span<const uint8_t>)> loses;
    };
    explicit LinkPort(Hooks hooks) : m_hooks(std::move(hooks)) {}
    LinkPort(const LinkPort &) = delete;
    LinkPort &operator=(const LinkPort &) = delete;

    std::unique_ptr<drivelink::link::ByteTransport> transport();

    // -- Main thread ---------------------------------------------------------

    /// Open an empty connection. A TCP client is a new one each time; a PTY is one permanent link.
    void open(bool new_connection);
    /// The client is gone. As on the H723's USB the connection keeps its token until the next one
    /// opens: a command that is running still ends in it, and a queued one is refused.
    void lose();
    bool isOpen() const;
    /// Whether the device has taken in all that the last connection sent and nothing is being
    /// written. Asks for attention once it has, if not.
    bool settled();
    /// Whether `n` received bytes fit. Asks for attention once they do, if not.
    bool hasRoom(size_t n);
    void received(std::span<const uint8_t> bytes);
    /// What to write next; empty if there is nothing or a write is still running. Ends with sent().
    std::vector<uint8_t> take();
    /// The write of the bytes that take() gave has ended.
    void sent(bool all);
    /// While interrupted, no worker waits for a byte or gets one out, so that a Link can end.
    void interrupt(bool on);

private:
    class Transport;
    using Connection = drivelink::link::Connection;

    const Hooks m_hooks;
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    std::vector<uint8_t> m_input;
    std::vector<uint8_t> m_output;
    size_t m_writing = 0;           ///< bytes that take() gave out
    Connection m_connection = 0;
    bool m_open = false;
    bool m_interrupted = false;
    bool m_receiver_waits = false;  ///< the RX worker is waiting, done with all it has read
    bool m_unsent = false;          ///< this connection ended with bytes that didn't get out
    bool m_wants_settled = false;
    size_t m_wants_room = 0;
    drivelink::link::ByteTransport::TxReadyCallback m_tx_ready = nullptr;
    void *m_tx_ready_ctx = nullptr;
};

} // namespace vdev
