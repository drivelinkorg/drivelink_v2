#pragma once

// The bytes between vdev's socket or PTY and the device's own Link. vdev's main thread does all
// the I/O; the Link's workers and the command task only touch the two bounded buffers here.
// The port outlives a reboot of the device, each boot's Link gets a transport() of its own.

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"

namespace vdev
{

class LinkPort
{
public:
    static constexpr size_t kReceiveBytes = 16384;
    /// Two frames of the largest size and no more, as little as keeps streams flowing: with a PTY that nobody
    /// reads, these bytes come out before the reply to the next client's first request.
    static constexpr size_t kSendBytes = 2 * drivelink::protocol::frameSize(drivelink::protocol::kMaxPayload);

    /// `attention`: the main thread should call its service function. From any thread, under no
    /// lock. `loses`: whether a frame that the Link sends gets lost; from the Link's TX worker.
    /// `translate`, if any: what goes out for such a frame, never more bytes; from there too.
    struct Hooks
    {
        std::function<void()> attention;
        std::function<bool(std::span<const uint8_t>)> loses;
        std::function<std::vector<uint8_t>(std::span<const uint8_t>)> translate{};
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
    /// The write of the bytes that take() gave has ended, with the first `written` of them out.
    void sent(size_t written);
    /// While interrupted, no worker waits long for a byte or gets one out, so that a Link can end. What it
    /// has not taken in by the end of that is lost, as in a reset.
    void interrupt(bool on);

private:
    class Transport;
    using Connection = drivelink::link::Connection;
    static constexpr uint64_t kNoneLost = std::numeric_limits<uint64_t>::max();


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
    // Places in the stream of all bytes that the links have sent through this port.
    uint64_t m_accepted = 0;        ///< the end of all that a Link has written
    uint64_t m_ended = 0;           ///< up to here every byte has got out or is lost; m_writing follows
    uint64_t m_drain_end = 0;       ///< the end of the last frame that isn't a stream sample
    uint64_t m_reply_end = 0;       ///< the end of the last one that isn't an event either
    uint64_t m_lost_from = kNoneLost; ///< the first byte of this connection that didn't get out
    bool m_wants_settled = false;
    size_t m_wants_room = 0;
    drivelink::link::ByteTransport::TxReadyCallback m_tx_ready = nullptr;
    void *m_tx_ready_ctx = nullptr;
};

} // namespace vdev
