#include "stm32_slave_buffers/slave_buffers.hpp"

#include <algorithm>

namespace stm32_slave_buffers {

size_t fillTx(std::span<uint8_t> buffer, std::span<const uint8_t> reply, size_t rx_capacity) noexcept
{
    size_t length = std::max(rx_capacity, reply.size());
    length = (length + 3U) & ~static_cast<size_t>(3U);
    length = std::min(length, buffer.size());
    const size_t copy = std::min(reply.size(), length);
    std::copy_n(reply.begin(), copy, buffer.begin());
    std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(copy), buffer.end(), uint8_t{0});
    return length;
}

uint8_t SlaveBuffers::beginWrite()
{
    if (find(m_tx, Tx::Writing) != kNoBuffer) {
        return kNoBuffer;
    }
    // The ready one first (a newer reply replaces it), then a free one.
    uint8_t i = find(m_tx, Tx::Ready);
    if (i == kNoBuffer) {
        i = find(m_tx, Tx::Free);
    }
    if (i != kNoBuffer) {
        m_tx[i] = Tx::Writing;
    }
    return i;
}

void SlaveBuffers::commitWrite(uint8_t tx, uint16_t length)
{
    if (tx > 1U || m_tx[tx] != Tx::Writing) {
        return;
    }
    const uint8_t other = static_cast<uint8_t>(tx ^ 1U);
    if (m_tx[other] == Tx::Ready) {
        m_tx[other] = Tx::Free; // older than this one (nothing in flight yet)
    }
    m_tx[tx] = Tx::Ready;
    m_tx_len[tx] = length;
}

bool SlaveBuffers::take(Frame &out)
{
    const uint8_t i = find(m_rx, Rx::Handed);
    if (i == kNoBuffer) {
        return false;
    }
    m_rx[i] = Rx::Taken;
    out = Frame{i, m_rx_len[i], m_rx_end[i]};
    return true;
}

void SlaveBuffers::release(uint8_t rx)
{
    if (rx <= 1U && m_rx[rx] == Rx::Taken) {
        m_rx[rx] = Rx::Free;
    }
}

SlaveBuffers::Armed SlaveBuffers::pickTx()
{
    Armed a;
    const uint8_t ready = find(m_tx, Tx::Ready);
    const uint8_t flight = find(m_tx, Tx::InFlight);
    if (ready != kNoBuffer) {
        if (flight != kNoBuffer) {
            m_tx[flight] = Tx::Free;
        }
        m_tx[ready] = Tx::InFlight;
        a.tx = ready;
    } else if (flight != kNoBuffer) {
        a.tx = flight;
        a.repeat = true;
    } else {
        return a;
    }
    a.length = m_tx_len[a.tx];
    return a;
}

SlaveBuffers::Armed SlaveBuffers::arm()
{
    if (rxInFlight() != kNoBuffer) {
        return {}; // already armed
    }
    uint8_t rx = find(m_rx, Rx::Free);
    if (rx == kNoBuffer) {
        rx = find(m_rx, Rx::Handed); // can't happen with one in flight at most; dropping is the bound
    }
    if (rx == kNoBuffer || (find(m_tx, Tx::Ready) == kNoBuffer && txInFlight() == kNoBuffer)) {
        return {};
    }
    Armed a = pickTx();
    m_rx[rx] = Rx::InFlight;
    a.rx = rx;
    return a;
}

SlaveBuffers::Armed SlaveBuffers::swapTx()
{
    const uint8_t rx = rxInFlight();
    if (rx == kNoBuffer || find(m_tx, Tx::Ready) == kNoBuffer) {
        return {};
    }
    Armed a = pickTx();
    a.rx = rx;
    return a;
}

SlaveBuffers::Finish SlaveBuffers::finish(uint16_t received, int64_t end_us, bool valid)
{
    Finish f;
    const uint8_t done = rxInFlight();
    if (done == kNoBuffer) {
        return f;
    }
    uint8_t next = done;
    if (valid && received > 0U) {
        const uint8_t other = static_cast<uint8_t>(done ^ 1U);
        switch (m_rx[other]) {
        case Rx::Free:
            next = other;
            break;
        case Rx::Handed: // the task never took it: replaced by this one
            f.overrun = true;
            next = other;
            break;
        case Rx::Taken: // the task still reads it: this frame is dropped
        case Rx::InFlight:
            f.overrun = true;
            break;
        }
        if (next != done) {
            m_rx[done] = Rx::Handed;
            m_rx_len[done] = received;
            m_rx_end[done] = end_us;
            f.handed = true;
        }
    }
    m_rx[done] = next == done ? Rx::Free : m_rx[done];
    f.next = pickTx();
    if (f.next.tx == kNoBuffer) {
        if (next != done) {
            m_rx[next] = Rx::Free;
        }
        return f;
    }
    m_rx[next] = Rx::InFlight;
    f.next.rx = next;
    return f;
}

} // namespace stm32_slave_buffers
