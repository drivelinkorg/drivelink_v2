// The STM32 slaves' buffer ownership (slave_buffers, aux_controller/D-17, aux_controller/D-18): the TX buffer
// in flight is never written, the newest reply goes out next, a frame the
// task hasn't taken is replaced and counted.
#include "doctest.h"

#include <array>
#include <cstdint>

#include "stm32_slave_buffers/slave_buffers.hpp"

using stm32_slave_buffers::kNoBuffer;
using stm32_slave_buffers::SlaveBuffers;
using Tx = SlaveBuffers::Tx;
using Rx = SlaveBuffers::Rx;

namespace {

/// Write a reply of `length` and commit it; returns the buffer.
uint8_t reply(SlaveBuffers &b, uint16_t length)
{
    const uint8_t i = b.beginWrite();
    REQUIRE(i != kNoBuffer);
    b.commitWrite(i, length);
    return i;
}

} // namespace

TEST_CASE("slave buffers: nothing arms before the first reply")
{
    SlaveBuffers b;
    CHECK(b.arm().tx == kNoBuffer);
    CHECK(b.rxInFlight() == kNoBuffer);
    const uint8_t first = reply(b, 16);
    const SlaveBuffers::Armed a = b.arm();
    CHECK(a.tx == first);
    CHECK(a.rx != kNoBuffer);
    CHECK(a.length == 16);
    CHECK_FALSE(a.repeat);
    CHECK(b.tx(first) == Tx::InFlight);
    CHECK(b.rx(a.rx) == Rx::InFlight);
    // Already armed: a second arm changes nothing.
    CHECK(b.arm().tx == kNoBuffer);
}

TEST_CASE("slave buffers: the in-flight TX is never handed out for writing")
{
    SlaveBuffers b;
    const uint8_t first = reply(b, 16);
    (void)b.arm();
    const uint8_t w = b.beginWrite();
    CHECK(w != first);
    CHECK(b.tx(w) == Tx::Writing);
    // Only one writer at a time.
    CHECK(b.beginWrite() == kNoBuffer);
    b.commitWrite(w, 20);
    CHECK(b.tx(w) == Tx::Ready);
    // A ready reply not yet armed may be rewritten (the newest wins); the
    // in-flight one still isn't offered.
    CHECK(b.beginWrite() == w);
    b.commitWrite(w, 24);

    const SlaveBuffers::Finish f = b.finish(16, 1000, true);
    CHECK(f.handed);
    CHECK(f.next.tx == w);
    CHECK(f.next.length == 24);
    CHECK_FALSE(f.next.repeat);
    CHECK(b.tx(first) == Tx::Free);
    CHECK(b.tx(w) == Tx::InFlight);
}

TEST_CASE("slave buffers: with no newer reply the in-flight one goes out again")
{
    SlaveBuffers b;
    const uint8_t first = reply(b, 16);
    (void)b.arm();
    const SlaveBuffers::Finish f = b.finish(16, 1000, true);
    CHECK(f.next.tx == first);
    CHECK(f.next.repeat);
    CHECK(f.next.length == 16);
}

TEST_CASE("slave buffers: a reply committed between exchanges is swapped in with the same RX buffer")
{
    SlaveBuffers b;
    CHECK(b.swapTx().tx == kNoBuffer); // nothing armed
    const uint8_t first = reply(b, 16);
    const SlaveBuffers::Armed armed = b.arm();
    CHECK(b.swapTx().tx == kNoBuffer); // armed, but nothing newer ready
    const uint8_t second = reply(b, 20);
    const SlaveBuffers::Armed swapped = b.swapTx();
    CHECK(swapped.tx == second);
    CHECK(swapped.rx == armed.rx);
    CHECK(swapped.length == 20);
    CHECK_FALSE(swapped.repeat);
    CHECK(b.tx(first) == Tx::Free);
    CHECK(b.tx(second) == Tx::InFlight);
    CHECK(b.rx(armed.rx) == Rx::InFlight);
    CHECK(b.beginWrite() == first); // the freed buffer takes the next reply
}

TEST_CASE("slave buffers: a frame goes to the task, which takes and releases it")
{
    SlaveBuffers b;
    (void)reply(b, 16);
    const SlaveBuffers::Armed a = b.arm();
    SlaveBuffers::Frame frame;
    CHECK_FALSE(b.take(frame));
    const SlaveBuffers::Finish f = b.finish(13, 4242, true);
    CHECK(f.handed);
    CHECK_FALSE(f.overrun);
    CHECK(f.next.rx != a.rx); // the other RX is armed
    REQUIRE(b.take(frame));
    CHECK(frame.rx == a.rx);
    CHECK(frame.length == 13);
    CHECK(frame.end_us == 4242);
    CHECK(b.rx(a.rx) == Rx::Taken);
    CHECK_FALSE(b.take(frame));
    b.release(a.rx);
    CHECK(b.rx(a.rx) == Rx::Free);
}

TEST_CASE("slave buffers: an unread frame is replaced and counted")
{
    SlaveBuffers b;
    (void)reply(b, 16);
    const SlaveBuffers::Armed a = b.arm();
    const SlaveBuffers::Finish first = b.finish(16, 1000, true);
    CHECK_FALSE(first.overrun);
    // The task never took the first frame; the second replaces it.
    const SlaveBuffers::Finish second = b.finish(16, 2000, true);
    CHECK(second.handed);
    CHECK(second.overrun);
    CHECK(second.next.rx == a.rx); // the unread buffer is armed again
    SlaveBuffers::Frame frame;
    REQUIRE(b.take(frame));
    CHECK(frame.end_us == 2000); // the newest frame
}

TEST_CASE("slave buffers: while the task reads a frame, the newest one is dropped")
{
    SlaveBuffers b;
    (void)reply(b, 16);
    (void)b.arm();
    (void)b.finish(16, 1000, true);
    SlaveBuffers::Frame frame;
    REQUIRE(b.take(frame));
    const uint8_t in_flight = b.rxInFlight();
    const SlaveBuffers::Finish f = b.finish(16, 2000, true);
    CHECK(f.overrun);
    CHECK_FALSE(f.handed);
    CHECK(f.next.rx == in_flight); // re-armed, its frame dropped
    CHECK(b.rx(frame.rx) == Rx::Taken);
    b.release(frame.rx);
    const SlaveBuffers::Finish g = b.finish(16, 3000, true);
    CHECK(g.handed);
    CHECK_FALSE(g.overrun);
}

TEST_CASE("slave buffers: an invalid or empty frame is not handed and re-arms its buffer")
{
    SlaveBuffers b;
    (void)reply(b, 16);
    const SlaveBuffers::Armed a = b.arm();
    for (const bool valid : {false, true}) {
        const SlaveBuffers::Finish f = b.finish(valid ? 0 : 16, 1000, valid);
        CHECK_FALSE(f.handed);
        CHECK_FALSE(f.overrun);
        CHECK(f.next.rx == a.rx);
        SlaveBuffers::Frame frame;
        CHECK_FALSE(b.take(frame));
    }
}

TEST_CASE("slave buffers: two replies before the first arm keep the newer")
{
    SlaveBuffers b;
    const uint8_t older = reply(b, 16);
    const uint8_t newer = b.beginWrite();
    CHECK(newer == older); // the ready one is rewritten first
    b.commitWrite(newer, 32);
    CHECK(b.arm().length == 32);
}

TEST_CASE("slave buffers: a TX buffer runs the rx capacity, zero past the reply")
{
    std::array<uint8_t, 64> buffer;
    buffer.fill(0xEE);
    const std::array<uint8_t, 13> frame{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    // The capacity a layout switch needs exceeds the reply: both streams run it.
    CHECK(stm32_slave_buffers::fillTx(buffer, frame, 40) == 40);
    for (size_t i = 0; i < buffer.size(); ++i) {
        CAPTURE(i);
        CHECK(buffer[i] == (i < frame.size() ? frame[i] : 0));
    }
    // A reply longer than the capacity rounds up to 4; the buffer bounds it.
    CHECK(stm32_slave_buffers::fillTx(buffer, frame, 0) == 16);
    CHECK(stm32_slave_buffers::fillTx(std::span<uint8_t>(buffer).first(12), frame, 40) == 12);
}
