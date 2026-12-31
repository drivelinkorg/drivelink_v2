#include "doctest.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include "core_os/clock.hpp"
#include "core_os/realtime.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/scanner.hpp"
#include "drivelink/protocol/time_codec.hpp"

namespace {

namespace link = drivelink::link;
namespace protocol = drivelink::protocol;
using namespace std::chrono_literals;
constexpr size_t kPayloadLimit = 128;
constexpr uint8_t kCommand = 0x01;
constexpr uint8_t kResponse = 0x40;

std::vector<uint8_t> encode(uint8_t type, std::span<const uint8_t> payload)
{
    std::vector<uint8_t> frame(protocol::frameSize(payload.size()));
    REQUIRE(protocol::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size()) == frame.size());
    return frame;
}

/// The TIME response `bytes` hold, one whole frame.
protocol::time_wire::Response decodeTimeResponse(std::span<const uint8_t> bytes)
{
    protocol::Scanner scanner(kPayloadLimit);
    size_t space = 0;
    auto* dest = scanner.writable(space);
    REQUIRE(space >= bytes.size());
    std::copy(bytes.begin(), bytes.end(), dest);
    scanner.commit(bytes.size());
    protocol::Scanner::Frame frame;
    REQUIRE(scanner.next(frame));
    CHECK(frame.msg_type == protocol::defs::msg::kTimeResponse);
    protocol::time_wire::Response out;
    REQUIRE(protocol::time_wire::decodeResponse(frame.payload, frame.len, out));
    return out;
}

struct Write {
    std::vector<uint8_t> bytes;
    uint64_t time_us;
};

class FakeTransport final : public link::ByteTransport {
public:
    explicit FakeTransport(bool* destroyed = nullptr) : m_destroyed(destroyed) {}
    ~FakeTransport() override
    {
        if (m_destroyed != nullptr) {
            *m_destroyed = true;
        }
    }

    void feed(std::span<const uint8_t> bytes, link::ReceiveEvent event = link::ReceiveEvent::Wake)
    {
        std::lock_guard lock(m_mutex);
        m_input.insert(m_input.end(), bytes.begin(), bytes.end());
        m_events.push_back(event);
        m_changed.notify_all();
    }

    link::ReceiveEvent waitForReceive(uint32_t timeout_ms) override
    {
        std::unique_lock lock(m_mutex);
        if (!m_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return !m_events.empty(); })) {
            return link::ReceiveEvent::Wake;
        }
        const auto event = m_events.front();
        m_events.pop_front();
        return event;
    }

    link::Connection connection() const override { return m_connection.load(); }
    bool isOpen(link::Connection token) const override { return m_open.load() && token == connection(); }
    void setOpen(bool open) { m_open.store(open); }

    void reconnect()
    {
        TxReadyCallback cb = nullptr;
        void* ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            ++m_connection;
            m_input.clear();
            m_events.push_back(link::ReceiveEvent::Wake);
            m_changed.notify_all();
            cb = m_tx_ready_cb;
            ctx = m_tx_ready_ctx;
        }
        if (cb != nullptr) {
            cb(ctx);
        }
    }

    bool waitForInputDrain()
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, 1s, [this] { return m_input.empty(); });
    }

    size_t read(std::span<uint8_t> out) override { return readFor(connection(), out); }

    size_t readFor(link::Connection token, std::span<uint8_t> out) override
    {
        std::lock_guard lock(m_mutex);
        if (token != connection()) {
            return 0;
        }
        const auto count = std::min(out.size(), m_input.size());
        for (size_t i = 0; i < count; ++i) {
            out[i] = m_input.front();
            m_input.pop_front();
        }
        m_changed.notify_all();
        return count;
    }

    bool write(std::span<const uint8_t> bytes) override
    {
        return writeFor(connection(), bytes) == link::WriteStatus::Accepted;
    }

    link::WriteStatus writeFor(link::Connection token, std::span<const uint8_t> bytes) override
    {
        const auto handoff = static_cast<uint64_t>(core_os::nowUs());
        std::unique_lock lock(m_mutex);
        ++m_started;
        m_changed.notify_all();
        if (token != connection()) {
            return link::WriteStatus::Invalidated;
        }
        if (m_fail_writes) {
            return link::WriteStatus::Failed;
        }
        if (m_would_block) {
            return link::WriteStatus::WouldBlock;
        }
        if (!m_changed.wait_for(lock, 2s, [this] { return !m_hold_writes; })) {
            return link::WriteStatus::Failed;
        }
        if (token != connection()) {
            return link::WriteStatus::Invalidated;
        }
        m_writes.push_back({{bytes.begin(), bytes.end()}, handoff});
        m_changed.notify_all();
        return link::WriteStatus::Accepted;
    }

    void setTxReadyCallback(TxReadyCallback cb, void* ctx) override
    {
        std::lock_guard lock(m_mutex);
        m_tx_ready_cb = cb;
        m_tx_ready_ctx = ctx;
    }

    void setWouldBlock(bool block)
    {
        TxReadyCallback cb = nullptr;
        void* ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            m_would_block = block;
            cb = m_tx_ready_cb;
            ctx = m_tx_ready_ctx;
        }
        if (!block && cb != nullptr) {
            cb(ctx);
        }
    }

    void setFailWrites(bool fail)
    {
        std::lock_guard lock(m_mutex);
        m_fail_writes = fail;
    }

    link::Result drain(uint32_t) override
    {
        ++drain_calls;
        return drain_result;
    }

    void holdWrites(bool hold)
    {
        std::lock_guard lock(m_mutex);
        m_hold_writes = hold;
        m_changed.notify_all();
    }

    bool waitForWrite()
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, 1s, [this] { return m_started != 0; });
    }

    std::vector<Write> writes(size_t count)
    {
        std::unique_lock lock(m_mutex);
        (void)m_changed.wait_for(lock, 1s, [this, count] { return m_writes.size() >= count; });
        return m_writes;
    }

    bool hasWritten(std::span<const uint8_t> expected)
    {
        std::lock_guard lock(m_mutex);
        for (const auto& w : m_writes) {
            if (w.bytes.size() == expected.size() &&
                std::equal(w.bytes.begin(), w.bytes.end(), expected.begin())) {
                return true;
            }
        }
        return false;
    }

    size_t writeStartCount()
    {
        std::lock_guard lock(m_mutex);
        return m_started;
    }

    unsigned drain_calls = 0;
    link::Result drain_result = link::Result::Ok;

private:
    bool* m_destroyed;
    std::atomic<link::Connection> m_connection{0};
    std::atomic<bool> m_open{true};
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<uint8_t> m_input;
    std::deque<link::ReceiveEvent> m_events;
    std::vector<Write> m_writes;
    size_t m_started = 0;
    bool m_hold_writes = false;
    bool m_would_block = false;
    bool m_fail_writes = false;
    TxReadyCallback m_tx_ready_cb = nullptr;
    void* m_tx_ready_ctx = nullptr;
};

constexpr link::Config kConfig{kPayloadLimit, 2, 2, {"test_rx", 4096, 5}, {"test_tx", 4096, 5}};

struct Rig {
    std::unique_ptr<FakeTransport> transport = std::make_unique<FakeTransport>();
    FakeTransport& io = *transport;
    link::Link comm{std::move(transport), kConfig};
};

} // namespace

TEST_CASE("Firmware link recovers a frame behind a stale prefix and retains driver error counts")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const std::array<uint8_t, 64> incomplete{};
    auto input = encode(kCommand, incomplete);
    input.resize(protocol::frameSize(1));
    const std::array<uint8_t, 2> payload{7, 19};
    const auto good = encode(kCommand + 1, payload);
    input.insert(input.end(), good.begin(), good.end());

    rig.io.feed(input, link::ReceiveEvent::Overflow);
    link::FrameBuffer<kPayloadLimit> rx{};
    REQUIRE(rig.comm.receive(rx, 1000) == link::Result::Ok);
    CHECK(rx.header.msg_type == kCommand + 1);
    CHECK(rx.header.len == payload.size());
    CHECK(std::ranges::equal(std::span(rx.payload).first(payload.size()), payload));
    CHECK(rig.comm.getErrorCounters().timeouts == 1);
    CHECK(rig.comm.getErrorCounters().overflows == 1);
    CHECK(rig.comm.receive(rx, 0) == link::Result::Timeout);
}

TEST_CASE("Firmware link fences external callback reset and allows self-removal")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    link::CallbackRegistration registration;
    std::promise<void> entered;
    auto callback_entered = entered.get_future();
    std::promise<void> release;
    auto can_return = release.get_future();
    REQUIRE(rig.comm.registerCallback(kCommand, [&](const link::RxFrame&) {
        entered.set_value();
        (void)can_return.wait_for(1s);
    }, registration) == link::Result::Ok);
    const auto incoming = encode(kCommand, {});
    rig.io.feed(incoming);
    REQUIRE(callback_entered.wait_for(1s) == std::future_status::ready);
    std::promise<void> resetting;
    auto reset_started = resetting.get_future();
    auto unset = std::async(std::launch::async, [&] {
        resetting.set_value();
        registration.reset();
    });
    REQUIRE(reset_started.wait_for(1s) == std::future_status::ready);
    CHECK(unset.wait_for(25ms) == std::future_status::timeout);
    release.set_value();
    REQUIRE(unset.wait_for(1s) == std::future_status::ready);

    std::promise<void> removed;
    auto removal = removed.get_future();
    REQUIRE(rig.comm.registerCallback(kCommand, [&](const link::RxFrame&) {
        registration.reset();
        removed.set_value();
    }, registration) == link::Result::Ok);
    rig.io.feed(incoming);
    REQUIRE(removal.wait_for(1s) == std::future_status::ready);
    rig.io.feed(incoming);
    link::FrameBuffer<kPayloadLimit> rx{};
    REQUIRE(rig.comm.receive(rx, 1000) == link::Result::Ok);
    CHECK(rx.header.msg_type == kCommand);
}

TEST_CASE("Firmware link preserves command priority, stamps at the write and waits for in-flight commands")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    REQUIRE(rig.comm.openStream(protocol::kStreamMin, 1) == link::Result::Ok);
    rig.io.holdWrites(true);
    REQUIRE(rig.comm.sendCommand(kResponse, nullptr, 0) == link::Result::Ok);
    REQUIRE(rig.io.waitForWrite());

    CHECK(rig.comm.waitTxIdle(10) == link::Result::Timeout);
    CHECK(rig.io.drain_calls == 0);
    std::array<uint8_t, protocol::time_wire::kResponseBytes> reply{};
    REQUIRE(protocol::time_wire::response(reply.data(), reply.size(), {42, 123, 0}) == reply.size());
    REQUIRE(rig.comm.sendCommand(protocol::defs::msg::kTimeResponse, reply.data(), reply.size(), true) == link::Result::Ok);
    CHECK(rig.comm.sendCommand(kResponse, nullptr, 0) == link::Result::NoMemory);
    uint8_t sample = 1;
    REQUIRE(rig.comm.sendData(protocol::kStreamMin, &sample, 1) == link::Result::Ok);
    sample = 2;
    REQUIRE(rig.comm.sendData(protocol::kStreamMin, &sample, 1) == link::Result::Ok);
    const auto unblocked_at = static_cast<uint64_t>(core_os::nowUs());
    rig.io.holdWrites(false);

    const auto written = rig.io.writes(3);
    REQUIRE(written.size() == 3);
    CHECK(written[0].bytes == encode(kResponse, {}));
    CHECK(written[2].bytes == encode(protocol::kStreamMin, {&sample, 1}));
    const auto& stamp = written[1];
    const auto time = decodeTimeResponse(stamp.bytes);
    CHECK(time.id == 42);
    CHECK(time.rx_us == 123);
    CHECK(time.tx_us >= unblocked_at);
    CHECK(time.tx_us <= stamp.time_us);

    rig.io.drain_result = link::Result::Timeout;
    CHECK(rig.comm.waitTxIdle(1000) == link::Result::Timeout);
    CHECK(rig.io.drain_calls == 1);
}

TEST_CASE("Firmware link releases its transport if TX worker startup fails")
{
    bool destroyed = false;
    auto config = kConfig;
    config.tx.stack_bytes = 0;
    link::Link comm(std::make_unique<FakeTransport>(&destroyed), config);
    CHECK_FALSE(comm.isValid());
    CHECK(destroyed);
}

TEST_CASE("Firmware link rejects old partial frames, replies and streams after reconnect")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const std::array<uint8_t, 1> old_payload{9};
    const auto incoming = encode(kCommand, old_payload);
    const auto stream = protocol::kStreamMin;
    REQUIRE(rig.comm.openStream(stream, 1) == link::Result::Ok);
    rig.io.holdWrites(true);
    REQUIRE(rig.comm.sendCommand(kResponse, old_payload.data(), 1) == link::Result::Ok);
    REQUIRE(rig.io.waitForWrite());
    REQUIRE(rig.comm.sendCommand(kResponse, old_payload.data(), 1) == link::Result::Ok);
    REQUIRE(rig.comm.sendData(stream, old_payload.data(), 1) == link::Result::Ok);

    const auto old_connection = rig.io.connection();
    // A complete frame confirms RX has consumed data from this connection.
    rig.io.feed(incoming);
    link::FrameBuffer<kPayloadLimit> rx{};
    REQUIRE(rig.comm.receive(rx, 1000) == link::Result::Ok);
    rig.io.feed(std::span(incoming).first(incoming.size() - 1));
    REQUIRE(rig.io.waitForInputDrain());
    rig.io.reconnect();
    rig.io.feed(std::span(incoming).last(1));
    const std::array<uint8_t, 1> new_payload{12};
    rig.io.feed(encode(kCommand, new_payload));
    REQUIRE(rig.comm.receive(rx, 1000) == link::Result::Ok);
    CHECK(rx.header.connection != old_connection);
    CHECK(rx.payload[0] == new_payload[0]);
    CHECK(rig.comm.sendCommand(kResponse, old_payload.data(), 1, false, old_connection) == link::Result::Io);

    rig.io.holdWrites(false);
    REQUIRE(rig.comm.waitTxIdle(1000) == link::Result::Ok);
    REQUIRE(rig.comm.sendCommand(kResponse, new_payload.data(), 1) == link::Result::Ok);
    const auto writes = rig.io.writes(1);
    REQUIRE(writes.size() == 1);
    CHECK(writes[0].bytes == encode(kResponse, new_payload));
}

TEST_CASE("Firmware time responder keeps the production codec and malformed-request behavior")
{
    Rig rig;
    link::CallbackRegistration registration;
    REQUIRE(link::registerTimeResponder(rig.comm, registration, nullptr) == link::Result::Ok);
    const std::array<uint8_t, 2> malformed{1, 0};
    const std::array<uint8_t, 3> request{1, 0x32, 0x71};
    const auto fed_at = static_cast<uint64_t>(core_os::nowUs());
    rig.io.feed(encode(protocol::defs::msg::kTimeRequest, malformed));
    rig.io.feed(encode(protocol::defs::msg::kTimeRequest, request));
    const auto writes = rig.io.writes(1);
    REQUIRE(writes.size() == 1);
    const auto reply = decodeTimeResponse(writes[0].bytes);
    CHECK(reply.id == 0x7132);
    CHECK(reply.rx_us >= fed_at);
    CHECK(reply.rx_us <= reply.tx_us);
}

TEST_CASE("Firmware link recovers from bounded backpressure, preserves FIFO order, and refreshes TX timestamp")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const auto before = rig.comm.workerProgress();
    rig.io.setWouldBlock(true);

    const std::array<uint8_t, 2> first_payload{0x10, 0x20};
    std::array<uint8_t, protocol::time_wire::kResponseBytes> time_reply{};
    REQUIRE(protocol::time_wire::response(time_reply.data(), time_reply.size(), {99, 456, 0}) == time_reply.size());

    link::TxReceipt r1{};
    link::TxReceipt r2{};
    REQUIRE(rig.comm.sendResponse(rig.io.connection(), kResponse, first_payload.data(), first_payload.size(),
                                  false, &r1) == link::Result::Ok);
    REQUIRE(rig.comm.sendResponse(rig.io.connection(), protocol::defs::msg::kTimeResponse, time_reply.data(),
                                  time_reply.size(), true, &r2) == link::Result::Ok);

    // Wait until the TX worker hits WouldBlock at least once before host
    // reads resume (a hang guard bounds it: a loaded desktop runs it late).
    const auto blocked_by = std::chrono::steady_clock::now() + 10s;
    while (rig.comm.getErrorCounters().tx_backpressure < 1 && std::chrono::steady_clock::now() < blocked_by) {
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE(rig.comm.getErrorCounters().tx_backpressure >= 1);
    const auto blocked_at = static_cast<uint64_t>(core_os::nowUs());
    rig.io.setWouldBlock(false);

    REQUIRE(rig.comm.waitForDelivery(r1, 1000) == link::Result::Ok);
    REQUIRE(rig.comm.waitForDelivery(r2, 1000) == link::Result::Ok);
    REQUIRE(rig.comm.waitTxIdle(1000) == link::Result::Ok);

    const auto writes = rig.io.writes(2);
    REQUIRE(writes.size() == 2);
    CHECK(writes[0].bytes == encode(kResponse, first_payload));

    const auto decoded = decodeTimeResponse(writes[1].bytes);
    CHECK(decoded.id == 99);
    CHECK(decoded.rx_us == 456);
    CHECK(decoded.tx_us >= blocked_at);

    const auto ec = rig.comm.getErrorCounters();
    CHECK(ec.tx_backpressure >= 1);
    CHECK(ec.tx_timeouts == 0);
    CHECK(ec.tx_cancelled == 0);
    CHECK(ec.tx_io_errors == 0);
    CHECK(rig.comm.workerProgress().tx != before.tx);
}

TEST_CASE("Firmware link publishes progress from both idle workers")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const auto before = rig.comm.workerProgress();
    const auto deadline = std::chrono::steady_clock::now() + 10s; // a hang guard
    while (std::chrono::steady_clock::now() < deadline) {
        const auto current = rig.comm.workerProgress();
        if (current.rx != before.rx && current.tx != before.tx) {
            return;
        }
        std::this_thread::sleep_for(10ms);
    }
    FAIL("Both workers must advance progress while idle");
}

TEST_CASE("Firmware link counts backpressure timeout, returns buffer to pool, and fails drain barriers")
{
    auto transport = std::make_unique<FakeTransport>();
    auto& io = *transport;
    constexpr link::Config short_retry{kPayloadLimit, 2, 2, {"rx", 4096, 5}, {"tx", 4096, 5}, 40};
    link::Link comm(std::move(transport), short_retry);
    REQUIRE(comm.isValid());

    io.setWouldBlock(true);
    const std::array<uint8_t, 1> payload{0x44};
    link::TxReceipt receipt{};
    REQUIRE(comm.sendResponse(io.connection(), kResponse, payload.data(), payload.size(), false, &receipt) == link::Result::Ok);
    CHECK(comm.waitForDelivery(receipt, 1000) == link::Result::Timeout);
    CHECK(comm.waitTxIdle(1000) == link::Result::Timeout);

    const auto ec = comm.getErrorCounters();
    CHECK(ec.tx_backpressure >= 1);
    CHECK(ec.tx_timeouts == 1);
    CHECK(ec.tx_cancelled == 0);
    CHECK(ec.tx_io_errors == 0);

    // Command buffer must be returned to the pool so new commands succeed once backpressure clears.
    io.setWouldBlock(false);
    REQUIRE(comm.sendResponse(io.connection(), kResponse, payload.data(), payload.size()) == link::Result::Ok);
    REQUIRE(comm.waitTxIdle(1000) == link::Result::Ok);
}

TEST_CASE("Firmware link propagates transport failure into waitForDelivery and waitTxIdle")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    rig.io.setFailWrites(true);
    const std::array<uint8_t, 1> payload{0x55};
    link::TxReceipt receipt{};
    REQUIRE(rig.comm.sendResponse(rig.io.connection(), kResponse, payload.data(), payload.size(), false, &receipt) == link::Result::Ok);
    CHECK(rig.comm.waitForDelivery(receipt, 1000) == link::Result::Io);
    CHECK(rig.comm.waitTxIdle(1000) == link::Result::Io);
    CHECK(rig.comm.getErrorCounters().tx_io_errors == 1);
}

TEST_CASE("Firmware link reclaims full RX FIFO and full TX command pool on reconnect")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const std::array<uint8_t, 1> old_payload{0x01};
    const auto old_cmd = encode(kCommand, old_payload);

    // Fill receive_queue (receive_depth == 2) without consuming it, and fill command pool (command_depth == 2) under WouldBlock.
    rig.io.feed(old_cmd);
    rig.io.feed(old_cmd);
    REQUIRE(rig.io.waitForInputDrain());
    std::this_thread::sleep_for(20ms);

    rig.io.setWouldBlock(true);
    const auto old_conn = rig.io.connection();
    link::TxReceipt r1{}, r2{};
    REQUIRE(rig.comm.sendResponse(old_conn, kResponse, old_payload.data(), 1, false, &r1) == link::Result::Ok);
    REQUIRE(rig.comm.sendResponse(old_conn, kResponse, old_payload.data(), 1, false, &r2) == link::Result::Ok);
    CHECK(rig.comm.sendResponse(old_conn, kResponse, old_payload.data(), 1) == link::Result::NoMemory);

    rig.io.reconnect();
    rig.io.setWouldBlock(false);
    CHECK(rig.comm.waitForDelivery(r1, 1000) == link::Result::Io);
    CHECK(rig.comm.waitForDelivery(r2, 1000) == link::Result::Io);
    REQUIRE(rig.comm.waitTxIdle(1000) == link::Result::Ok);
    CHECK(rig.comm.getErrorCounters().tx_cancelled == 2);

    // Both RX slots and both TX pool slots must be available on the new connection.
    const std::array<uint8_t, 1> new_payload{0x77};
    rig.io.feed(encode(kCommand, new_payload));
    REQUIRE(rig.io.waitForInputDrain());
    // The worker queues the frame before receive() could make room: its second step after the read comes later.
    const auto drained = rig.comm.workerProgress().rx;
    const auto queued_by = std::chrono::steady_clock::now() + 10s; // a hang guard
    while (rig.comm.workerProgress().rx - drained < 2U && std::chrono::steady_clock::now() < queued_by) {
        std::this_thread::sleep_for(1ms);
    }
    link::FrameBuffer<kPayloadLimit> rx{};
    REQUIRE(rig.comm.receive(rx, 1000) == link::Result::Ok);
    CHECK(rx.header.connection != old_conn);
    CHECK(rx.payload[0] == new_payload[0]);

    link::TxReceipt r3{}, r4{};
    REQUIRE(rig.comm.sendResponse(rx, kResponse, new_payload.data(), 1, false, &r3) == link::Result::Ok);
    REQUIRE(rig.comm.sendEvent(0xC0, new_payload.data(), 1, &r4) == link::Result::Ok);
    REQUIRE(rig.comm.waitForDelivery(r3, 1000) == link::Result::Ok);
    REQUIRE(rig.comm.waitForDelivery(r4, 1000) == link::Result::Ok);
}

TEST_CASE("Firmware link enforces sendResponse/sendEvent message classes and steady-state zero-alloc path")
{
    Rig rig;
    REQUIRE(rig.comm.isValid());
    const std::array<uint8_t, 1> payload{0x12};
    CHECK(rig.comm.sendResponse(rig.io.connection(), kCommand, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendResponse(rig.io.connection(), 0xC0, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendEvent(kResponse, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendEvent(kCommand, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendCommand(protocol::kStreamMin, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendCommand(0x00, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendCommand(0xFF, payload.data(), 1) == link::Result::InvalidArgument);
    CHECK(rig.comm.sendCommand(kResponse, nullptr, 1) == link::Result::InvalidArgument);
    REQUIRE(rig.comm.openStream(protocol::kStreamMin, 1) == link::Result::Ok);
    CHECK(rig.comm.sendData(protocol::kStreamMin, nullptr, 1) == link::Result::InvalidArgument);

    // Steady-state RX callback -> sendResponse must not allocate on the RX worker or caller paths.
    link::CallbackRegistration reg;
    REQUIRE(rig.comm.registerCallback(protocol::defs::msg::kTimeRequest, [&](const link::RxFrame& frame) {
        const core_os::RealtimeScope guard(true);
        const auto rx = static_cast<uint64_t>(core_os::nowUs());
        uint16_t id = 0;
        if (protocol::time_wire::decodeRequest(frame.payload, frame.len, id)) {
            std::array<uint8_t, protocol::time_wire::kResponseBytes> reply{};
            const auto n = protocol::time_wire::response(reply.data(), reply.size(), {id, rx, 0});
            (void)rig.comm.sendResponse(frame, protocol::defs::msg::kTimeResponse, reply.data(), n, true);
        }
    }, reg) == link::Result::Ok);

    const uint64_t violations_before = core_os::realtimeViolations();
    const std::array<uint8_t, 3> req{1, 0x01, 0x00};
    const auto req_frame = encode(protocol::defs::msg::kTimeRequest, req);
    for (int i = 0; i < 5; ++i) {
        rig.io.feed(req_frame);
        const auto writes = rig.io.writes(static_cast<size_t>(i + 1));
        REQUIRE(writes.size() >= static_cast<size_t>(i + 1));
    }
    {
        const core_os::RealtimeScope guard(true);
        CHECK(rig.comm.waitTxIdle(1000) == link::Result::Ok);
    }
    CHECK(core_os::realtimeViolations() == violations_before);
}

TEST_CASE("Firmware link concurrent multi-producer waitForDelivery never returns Ok before frame is written")
{
    auto transport = std::make_unique<FakeTransport>();
    auto& io = *transport;
    constexpr link::Config cfg{kPayloadLimit, 8, 4, {"conc_rx", 4096, 5}, {"conc_tx", 4096, 5}, 1000};
    link::Link comm(std::move(transport), cfg);
    REQUIRE(comm.isValid());
    const auto conn = io.connection();

    constexpr int kProducers = 4;
    constexpr int kPerProducer = 30;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> ordering_violations{0};
    std::atomic<int> send_failures{0};

    std::vector<std::thread> threads;
    threads.reserve(kProducers);
    for (int tid = 0; tid < kProducers; ++tid) {
        threads.emplace_back([&, tid] {
            ready.fetch_add(1);
            while (!go.load()) {
                std::this_thread::yield();
            }
            for (int iter = 0; iter < kPerProducer; ++iter) {
                const std::array<uint8_t, 2> payload{static_cast<uint8_t>(tid), static_cast<uint8_t>(iter)};
                const auto expected = encode(kResponse, payload);
                link::TxReceipt receipt{};
                link::Result rc = link::Result::NoMemory;
                for (int tries = 0; tries < 200; ++tries) {
                    rc = comm.sendResponse(conn, kResponse, payload.data(), payload.size(), false, &receipt);
                    if (rc != link::Result::NoMemory) {
                        break;
                    }
                    std::this_thread::sleep_for(1ms);
                }
                if (rc != link::Result::Ok) {
                    send_failures.fetch_add(1);
                    continue;
                }
                if (comm.waitForDelivery(receipt, 2000) != link::Result::Ok) {
                    send_failures.fetch_add(1);
                    continue;
                }
                if (!io.hasWritten(expected)) {
                    ordering_violations.fetch_add(1);
                }
            }
        });
    }

    while (ready.load() < kProducers) {
        std::this_thread::yield();
    }
    go.store(true);
    for (int i = 0; i < 6; ++i) {
        std::this_thread::sleep_for(2ms);
        io.setWouldBlock(true);
        std::this_thread::sleep_for(2ms);
        io.setWouldBlock(false);
    }
    for (auto& t : threads) {
        t.join();
    }

    CHECK(send_failures.load() == 0);
    CHECK(ordering_violations.load() == 0);
    REQUIRE(comm.waitTxIdle(1000) == link::Result::Ok);
}

TEST_CASE("Firmware link does not return Ok for an evicted failed frame when a newer failure also occurred")
{
    auto transport = std::make_unique<FakeTransport>();
    auto& io = *transport;
    constexpr link::Config cfg{kPayloadLimit, 8, 2, {"evict_rx", 4096, 5}, {"evict_tx", 4096, 5}, 200};
    link::Link comm(std::move(transport), cfg);
    REQUIRE(comm.isValid());
    const auto conn = io.connection();

    const std::array<uint8_t, 1> p1{0x01};
    const std::array<uint8_t, 1> p2{0x02};
    const std::array<uint8_t, 1> p3{0x03};

    // Fail frame 1, without immediately calling waitForDelivery on it.
    io.setFailWrites(true);
    link::TxReceipt r_fail_1{};
    REQUIRE(comm.sendResponse(conn, kResponse, p1.data(), p1.size(), false, &r_fail_1) == link::Result::Ok);
    const auto deadline1 = std::chrono::steady_clock::now() + 10s; // a hang guard
    while (comm.getErrorCounters().tx_io_errors < 1 && std::chrono::steady_clock::now() < deadline1) {
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE(comm.getErrorCounters().tx_io_errors == 1);

    // Succeed one frame, then fail r_fail_2 so tx_last_failed_seq advances past r_fail_1.seq.
    io.setFailWrites(false);
    link::TxReceipt r_mid{};
    REQUIRE(comm.sendResponse(conn, kResponse, p2.data(), p2.size(), false, &r_mid) == link::Result::Ok);
    REQUIRE(comm.waitForDelivery(r_mid, 1000) == link::Result::Ok);

    io.setFailWrites(true);
    link::TxReceipt r_fail_2{};
    REQUIRE(comm.sendResponse(conn, kResponse, p2.data(), p2.size(), false, &r_fail_2) == link::Result::Ok);
    REQUIRE(comm.waitForDelivery(r_fail_2, 1000) == link::Result::Io);

    // Record one clean delivery right after r_fail_2, then send >64 frames to evict both
    // r_fail_1 and r_after from the 64-entry outcome ring.
    io.setFailWrites(false);
    link::TxReceipt r_after{};
    REQUIRE(comm.sendResponse(conn, kResponse, p3.data(), p3.size(), false, &r_after) == link::Result::Ok);
    REQUIRE(comm.waitForDelivery(r_after, 1000) == link::Result::Ok);

    for (int i = 0; i < 68; ++i) {
        link::TxReceipt r_ok{};
        REQUIRE(comm.sendResponse(conn, kResponse, p3.data(), p3.size(), false, &r_ok) == link::Result::Ok);
        REQUIRE(comm.waitForDelivery(r_ok, 1000) == link::Result::Ok);
    }

    CHECK(comm.waitForDelivery(r_fail_1, 500) != link::Result::Ok);
    CHECK(comm.waitForDelivery(r_after, 500) == link::Result::Ok);
}

TEST_CASE("A closed transport refuses events so the reporter can retry after reconnect")
{
    Rig rig;
    constexpr std::array<uint8_t, 1> payload{1};
    const auto old = rig.io.connection();
    rig.io.setOpen(false);
    CHECK_FALSE(rig.comm.connectionOpen(old));
    CHECK(rig.comm.sendEvent(0xC0, payload.data(), payload.size()) == link::Result::Io);
    rig.io.reconnect();
    rig.io.setOpen(true);
    CHECK_FALSE(rig.comm.connectionOpen(old));
    CHECK(rig.comm.sendEvent(0xC0, payload.data(), payload.size()) == link::Result::Ok);
}
