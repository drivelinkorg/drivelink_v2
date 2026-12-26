#include "sim_stm32_rom.hpp"

#include <algorithm>
#include <numeric>

namespace mod_bus::sim {

namespace {

constexpr uint8_t kGetId = 0x02;
constexpr uint8_t kReadMemory = 0x11;
constexpr uint8_t kWriteMemory = 0x31;
constexpr uint8_t kWriteNoStretch = 0x32;
constexpr uint8_t kEraseMemory = 0x44;
constexpr uint8_t kEraseNoStretch = 0x45;

uint8_t xorOf(std::span<const uint8_t> bytes)
{
    return std::accumulate(bytes.begin(), bytes.end(), uint8_t{0},
                           [](uint8_t a, uint8_t b) { return static_cast<uint8_t>(a ^ b); });
}

} // namespace

void SimStm32Rom::reset(bool spi)
{
    m_spi = spi;
    m_expect = spi ? Expect::Sync : Expect::Command;
    m_in_len = 0;
    m_answering = false;
    m_out_len = 0;
    m_ack_after = false;
    m_program = false;
    m_wait = 0;
    m_erases = 0;
    m_erasing = false;
}

size_t SimStm32Rom::frameBytes() const
{
    switch (m_expect) {
    case Expect::Sync:
        return 1;
    case Expect::Command:
        return m_spi ? 3 : 2;
    case Expect::Address:
        return 5;
    case Expect::ReadCount:
        return 2;
    case Expect::EraseCount:
        return 3;
    case Expect::EraseSectors:
        return 2U * m_erases + 1U;
    case Expect::Data:
        return m_in_len == 0U ? 0U : m_in[0] + 3U;
    }
    return 0;
}

void SimStm32Rom::answer(bool ok, Expect next)
{
    if (nacks > 0U) {
        --nacks;
        ok = false;
    }
    m_answering = true;
    m_reply = ok ? kAck : kNack;
    m_reply_seen = false;
    m_first_poll = true;
    m_out_started = false;
    m_expect = ok ? next : Expect::Command;
    if (!ok) {
        m_out_len = 0;
        m_ack_after = false;
        m_program = false;
        m_erases = 0;
    }
}

void SimStm32Rom::consume(std::span<const uint8_t> frame)
{
    if (m_expect == Expect::Sync) {
        answer(true, Expect::Command);
        return;
    }
    if (m_expect == Expect::Command) {
        const auto code = frame.last(2);
        const bool known = code[0] == kGetId || code[0] == kReadMemory ||
                           code[0] == (m_spi ? kWriteMemory : kWriteNoStretch) ||
                           code[0] == (m_spi ? kEraseMemory : kEraseNoStretch);
        if (static_cast<uint8_t>(~code[0]) != code[1] || !known) {
            ++protocol_errors;
            answer(false, Expect::Command);
            return;
        }
        m_command = code[0];
        if (m_command == kGetId) {
            m_out = {1, static_cast<uint8_t>(m_product_id >> 8U), static_cast<uint8_t>(m_product_id)};
            m_out_len = 3;
            m_out_at = 0;
            m_ack_after = true;
            ++commands;
            answer(true, Expect::Command);
            return;
        }
        ++commands;
        const bool erase = m_command == kEraseMemory || m_command == kEraseNoStretch;
        answer(!readout_protected, erase ? Expect::EraseCount : Expect::Address);
        return;
    }
    if (xorOf(frame) != (m_expect == Expect::ReadCount ? 0xFFU : 0U)) {
        ++protocol_errors;
        answer(false, Expect::Command);
        return;
    }
    switch (m_expect) {
    case Expect::Address: {
        m_address = (uint32_t{frame[0]} << 24U) | (uint32_t{frame[1]} << 16U) | (uint32_t{frame[2]} << 8U) | frame[3];
        const bool valid = m_address >= m_base && m_address - m_base < m_flash.capacity();
        answer(valid, m_command == kReadMemory ? Expect::ReadCount : Expect::Data);
        break;
    }
    case Expect::ReadCount: {
        m_out_len = frame[0] + size_t{1};
        m_out_at = 0;
        const bool ok = m_flash.read(m_address - m_base, std::span(m_out).first(m_out_len));
        if (corrupt_reads > 0U) {
            --corrupt_reads;
            m_out[m_out_len / 2U] ^= 0x10U;
        }
        answer(ok, Expect::Command);
        break;
    }
    case Expect::Data:
        m_wait = busy_polls;
        m_program = true;
        answer(true, Expect::Command);
        break;
    case Expect::EraseCount:
        m_erases = ((unsigned{frame[0]} << 8U) | frame[1]) + 1U;
        answer(m_erases <= m_sectors.size(), Expect::EraseSectors);
        break;
    case Expect::EraseSectors: {
        bool valid = true;
        for (unsigned i = 0; i < m_erases; ++i) {
            m_sectors[i] = frame[2U * i + 1U];
            valid = valid && frame[size_t{2} * i] == 0U && m_sectors[i] < m_flash.sectorCount();
        }
        answer(valid, Expect::Command);
        break;
    }
    default:
        break;
    }
}

void SimStm32Rom::program()
{
    // m_in holds N, N + 1 bytes and the checksum.
    const size_t n = m_in[0] + size_t{1};
    (void)m_flash.program(m_address - m_base, std::span(m_in).subspan(1, n)); // the ROM doesn't check
}

bool SimStm32Rom::working()
{
    if (m_wait > 0U) {
        --m_wait;
        return true;
    }
    if (m_program) {
        program();
        m_program = false;
    }
    if (m_erases > 0U && m_expect == Expect::Command) {
        if (!m_erasing) {
            m_erasing = m_flash.startErase(m_sectors[m_erases - 1U]);
        }
        if (m_flash.pollErase() != fw_update::SectoredFlash::EraseState::Busy) {
            m_erasing = false;
            --m_erases;
        }
        return m_erases > 0U || m_erasing;
    }
    return false;
}

uint8_t SimStm32Rom::clock(uint8_t mosi)
{
    if (silent) {
        return 0;
    }
    if (skip_bytes > 0U) {
        --skip_bytes;
        return kSpiBusy;
    }
    if (m_answering) {
        if (m_reply_seen && mosi == kAck) {
            m_answering = false; // the host acknowledged the answer
            m_out_started = false;
            return kSpiBusy;
        }
        if (m_reply_seen) {
            if (m_reply == kNack && mosi == kSpiStart) {
                m_answering = false; // the next command
                m_in_len = 0;
            } else {
                return m_reply;
            }
        } else {
            if (working()) {
                return stale_acks ? kAck : kSpiBusy;
            }
            if (m_first_poll) {
                m_first_poll = false;
                return kSpiBusy;
            }
            m_reply_seen = true;
            return m_reply;
        }
    }
    if (m_out_len > 0U) {
        if (!m_out_started) {
            m_out_started = true; // the dummy before the data
            return kSpiBusy;
        }
        const uint8_t out = m_out[m_out_at++];
        if (m_out_at == m_out_len) {
            m_out_len = 0;
            if (m_ack_after) {
                m_ack_after = false;
                answer(true, Expect::Command);
            }
        }
        return out;
    }
    if (m_in_len == 0U && (m_expect == Expect::Sync || m_expect == Expect::Command) && mosi != kSpiStart) {
        return kSpiBusy; // waits for a start of frame
    }
    m_in[m_in_len++] = mosi;
    if (m_in_len == frameBytes()) {
        const size_t n = m_in_len;
        m_in_len = 0;
        consume(std::span(m_in).first(n));
    }
    return kSpiBusy;
}

bool SimStm32Rom::write(std::span<const uint8_t> frame)
{
    if (silent) {
        return false;
    }
    if (skip_frames > 0U) {
        --skip_frames;
        return false;
    }
    if (m_answering || m_out_len > 0U || frame.empty() || frame.size() > m_in.size()) {
        ++protocol_errors;
        return false; // it transmits, and doesn't listen
    }
    std::copy(frame.begin(), frame.end(), m_in.begin());
    m_in_len = frame.size();
    const bool whole = m_in_len == frameBytes();
    m_in_len = 0;
    if (whole) {
        consume(frame);
    } else {
        ++protocol_errors;
        answer(false, Expect::Command);
    }
    return true;
}

bool SimStm32Rom::read(std::span<uint8_t> out)
{
    if (silent) {
        return false;
    }
    if (skip_frames > 0U) {
        --skip_frames;
        return false;
    }
    if (m_answering) {
        if (out.size() != 1U) {
            ++protocol_errors;
            return false;
        }
        if (working()) {
            out[0] = kI2cBusy;
            return true;
        }
        out[0] = m_reply;
        m_answering = false;
        return true;
    }
    if (m_out_len == 0U || out.size() != m_out_len) {
        ++protocol_errors;
        return false;
    }
    std::copy_n(m_out.begin(), out.size(), out.begin());
    m_out_len = 0;
    if (m_ack_after) {
        m_ack_after = false;
        answer(true, Expect::Command);
    }
    return true;
}

} // namespace mod_bus::sim
