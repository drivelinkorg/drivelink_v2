#include "mod_aux_link/rom_driver.hpp"

#include <algorithm>
#include <numeric>

#include "drivelink/hwcaps/board.hpp"

namespace mod_aux_link {

namespace {

constexpr uint8_t kStartOfFrame = 0x5A;
constexpr uint8_t kAck = 0x79;
constexpr uint8_t kNack = 0x1F;
// The command codes. On I2C the no-stretch forms, which answer BUSY instead of
// holding the clock.
constexpr uint8_t kGetId = 0x02;
constexpr uint8_t kReadMemory = 0x11;
constexpr uint8_t kSpiWrite = 0x31;
constexpr uint8_t kI2cWrite = 0x32;
constexpr uint8_t kSpiErase = 0x44;
constexpr uint8_t kI2cErase = 0x45;
/// Writes are padded to whole words with the erased value.
constexpr size_t kWordBytes = 4;

uint8_t xorOf(std::span<const uint8_t> bytes)
{
    return std::accumulate(bytes.begin(), bytes.end(), uint8_t{0},
                           [](uint8_t a, uint8_t b) { return static_cast<uint8_t>(a ^ b); });
}

} // namespace

std::optional<mod_bus::RomChip> romChip(uint8_t mcu_kind)
{
    if (mcu_kind != static_cast<uint8_t>(drivelink::hwcaps::McuKind::Stm32f411)) {
        return std::nullopt;
    }
    return mod_bus::RomChip{.mcu_kind = mcu_kind, .product_id = 0x431, .flash_base = 0x0800'0000, .sectors = 2,
                            .bytes = 32U * 1024U};
}

void RomDriver::start(core::AuxUpdateJob &job, mod_bus::RomAccess &rom, bool spi, const mod_bus::RomChip &chip,
                      hw::ResetLine &reset, uint8_t node, int64_t now_us)
{
    *this = RomDriver{};
    m_job = &job;
    m_rom = &rom;
    m_reset = &reset;
    m_chip = chip;
    m_node = node;
    m_spi = spi;
    m_deadline_us = now_us + kAnswerUs;
    m_job->setErase(0, chip.sectors);
}

// ---- The tick -----------------------------------------------------------------------

RomDriver::Outcome RomDriver::service(int64_t now_us, uint32_t period_us)
{
    if (m_job == nullptr) {
        return Outcome::Ended;
    }
    m_answer_us = std::max(kAnswerUs, kAnswerTicks * static_cast<int64_t>(period_us));
    if (m_in_flight) {
        const mod_bus::Exchange result = m_rom->pollRom();
        if (result.status == mod_bus::ExchangeStatus::Pending) {
            return Outcome::Running; // the bus owns the buffers until it ends
        }
        m_in_flight = false;
        if (m_step == Step::Run) {
            transferred(result, now_us);
        }
    }
    if (m_step != Step::Leave && m_job->abortRequested()) {
        leave(State::Idle, Error::None, 0, now_us);
    }
    switch (m_step) {
    case Step::Claim:
        m_claimed = m_claimed || m_rom->claim(m_node);
        if (m_claimed && m_rom->othersHeld()) {
            enter(now_us);
        } else if (now_us - m_deadline_us >= m_answer_us - kAnswerUs) {
            leave(State::Error, Error::Rom, static_cast<uint32_t>(RomStep::Enter), now_us);
        }
        break;
    case Step::Pulse:
        if (now_us - m_until_us >= 0) {
            (void)m_reset->hold(false);
            m_step = Step::Boot;
            m_until_us = now_us + kBootUs;
        }
        break;
    case Step::Boot:
        if (now_us - m_until_us >= 0) {
            m_step = Step::Run;
            begin(m_spi ? Command::Sync : Command::GetId);
            nextAct(now_us);
        }
        break;
    case Step::Run:
    case Step::Leave:
        break;
    }
    if (m_step == Step::Run) {
        if (m_command == Command::None) {
            nextCommand();
            if (m_command != Command::None) {
                nextAct(now_us);
            } else if (m_end != State::Idle) {
                leave(m_end, m_error, m_detail, now_us);
            }
        }
        if (m_step == Step::Run && m_command != Command::None && now_us - m_not_before_us >= 0) {
            if (now_us - m_deadline_us >= 0 || !startTransfer()) {
                lost(now_us);
            }
        }
    }
    return m_step == Step::Leave && now_us - m_until_us >= 0 ? end() : Outcome::Running;
}

void RomDriver::enter(int64_t now_us)
{
    m_step = Step::Pulse;
    m_command = Command::None;
    m_answered = false;
    m_entered = true;
    m_until_us = now_us + kPulseUs;
    // BOOT0 is sampled when NRST rises, and stays high in case the ROM resets.
    if (m_reset->hold(true) != core_os::kOk || m_rom->setBoot0(true) != core_os::kOk) {
        leave(State::Error, Error::Rom, static_cast<uint32_t>(RomStep::Enter), now_us);
    }
}

void RomDriver::leave(State state, Error error, uint32_t detail, int64_t now_us)
{
    m_step = Step::Leave;
    m_command = Command::None;
    m_end = state;
    m_error = error;
    m_detail = detail;
    m_until_us = now_us;
    if (m_entered) {
        // NRST first: the running ROM never sees BOOT0 change.
        (void)m_reset->hold(true);
        (void)m_rom->setBoot0(false);
        m_until_us = now_us + kPulseUs;
    }
    if (state == State::Starting) {
        m_job->setState(State::Starting);
    }
}

RomDriver::Outcome RomDriver::end()
{
    if (m_claimed) {
        m_rom->release();
    }
    if (m_entered) {
        (void)m_reset->hold(false);
    }
    core::AuxUpdateJob *job = m_job;
    const State state = m_end;
    const Error error = m_error;
    const uint32_t detail = m_detail;
    *this = RomDriver{};
    if (state == State::Starting) {
        return Outcome::Restarted;
    }
    // Last: the config caller may reuse the job now.
    if (state == State::Error) {
        job->fail(error, detail);
    } else {
        job->setState(state);
    }
    return Outcome::Ended;
}

void RomDriver::retry(Error error, uint32_t detail, int64_t now_us)
{
    // Whether the ROM did what it was told is unknown: do it again. Erasing,
    // and programming the same bytes, may be repeated.
    m_written = false;
    if (m_erased < m_chip.sectors) {
        m_at = sectorStart(m_erased);
    }
    if (++m_attempts >= kMaxAttempts) {
        leave(State::Error, error, detail, now_us);
    } else {
        enter(now_us);
    }
}

RomDriver::RomStep RomDriver::romStep() const
{
    if (!m_answered || m_command == Command::Sync) {
        return RomStep::Enter;
    }
    switch (m_command) {
    case Command::Erase:
        return RomStep::Erase;
    case Command::Write:
        return RomStep::Write;
    case Command::Read:
        return RomStep::Read;
    default:
        return RomStep::Identify;
    }
}

// ---- The work ------------------------------------------------------------------------

void RomDriver::begin(Command command)
{
    m_command = command;
    m_stage = 0;
}

void RomDriver::nextCommand()
{
    if (m_erased < m_chip.sectors) {
        m_job->setState(State::Erasing);
        begin(m_written ? Command::Read : Command::Erase);
        return;
    }
    const uint32_t size = m_job->begin().size;
    if (!m_received) {
        m_received = true;
        m_job->startReceiving(0);
        return; // the host sends from the next tick on
    }
    if (m_at < size && !m_first) {
        const auto most = std::min<uint32_t>(static_cast<uint32_t>(m_rom->romBlockBytes()), size - m_at);
        if (m_job->accepted() - m_at < most) {
            return;
        }
        if (m_at == 0U) {
            // Kept for the end. Its hash counts what will be compared with the read-back.
            m_first_len = most;
            const auto first = firstBlock().first(most);
            m_job->read(0, first);
            m_sha.update(first);
            m_at = most;
            m_job->consume(m_at);
            return;
        }
        begin(m_written ? Command::Read : Command::Write);
        return;
    }
    if (!m_verified) {
        if (!m_job->finishRequested()) {
            return;
        }
        m_job->setState(State::Verifying);
        if (m_sha.final() != m_job->begin().sha256) {
            m_end = State::Error;
            m_error = Error::Hash;
            return;
        }
        m_verified = true;
        m_first = true;
        m_at = 0;
    }
    if (m_at == 0U) {
        begin(m_written ? Command::Read : Command::Write);
    } else {
        m_end = State::Starting;
    }
}

std::span<const uint8_t> RomDriver::block()
{
    if (m_first) {
        return firstBlock().first(m_first_len);
    }
    if (m_erased < m_chip.sectors) {
        const auto blank = blockBuffer().first(m_rom->romBlockBytes());
        std::fill(blank.begin(), blank.end(), uint8_t{0xFF});
        return blank;
    }
    const auto n = std::min<uint32_t>(static_cast<uint32_t>(m_rom->romBlockBytes()), m_job->begin().size - m_at);
    const auto out = blockBuffer().first(n);
    m_job->read(m_at, out);
    return out;
}

void RomDriver::send(std::span<const uint8_t> frame)
{
    std::copy(frame.begin(), frame.end(), frameBuffer().begin());
    m_frame_len = frame.size();
    m_act = Act::Send;
}

void RomDriver::sendCode(uint8_t code)
{
    const std::array<uint8_t, 3> frame{kStartOfFrame, code, static_cast<uint8_t>(~code)};
    send(std::span(frame).subspan(m_spi ? 0U : 1U));
}

void RomDriver::sendAddress()
{
    const uint32_t address = m_chip.flash_base + m_at;
    std::array<uint8_t, 5> frame{static_cast<uint8_t>(address >> 24U), static_cast<uint8_t>(address >> 16U),
                                 static_cast<uint8_t>(address >> 8U), static_cast<uint8_t>(address)};
    frame[4] = xorOf(std::span(frame).first(4));
    send(frame);
}

void RomDriver::awaitAck(int64_t delay_us, int64_t limit_us, int64_t now_us)
{
    m_act = Act::AwaitAck;
    m_not_before_us = now_us + delay_us;
    m_deadline_us = now_us + std::max(limit_us, m_answer_us);
}

// Each frame but data from the ROM is answered: stage 2n sends or receives,
// stage 2n + 1 waits for the ACK.
void RomDriver::nextAct(int64_t now_us)
{
    m_not_before_us = now_us;
    m_deadline_us = now_us + m_answer_us;
    const uint8_t stage = m_stage++;
    if (m_command == Command::Sync) {
        if (stage == 0U) {
            send(std::array{kStartOfFrame});
        } else if (stage == 1U) {
            awaitAck(0, kAnswerUs, now_us);
        } else {
            finished(now_us);
        }
        return;
    }
    if (stage == 0U) {
        sendCode(m_command == Command::GetId   ? kGetId
                 : m_command == Command::Read  ? kReadMemory
                 : m_command == Command::Write ? (m_spi ? kSpiWrite : kI2cWrite)
                                               : (m_spi ? kSpiErase : kI2cErase));
        return;
    }
    // The last ACK of an erase or a write comes when the flash is done.
    const bool last = stage == 5U;
    if (m_command == Command::GetId) {
        if (stage == 2U) {
            m_receive = m_id.size();
            m_act = Act::Receive;
        } else if (stage == 1U || stage == 3U) {
            awaitAck(0, kAnswerUs, now_us);
        } else {
            finished(now_us);
        }
        return;
    }
    if (stage == 1U || stage == 3U || last) {
        const bool erase = m_command == Command::Erase;
        const bool flash = last && m_command != Command::Read;
        const int64_t delay = flash && m_spi ? (erase ? kSpiEraseUs : kSpiWriteUs) : 0;
        awaitAck(delay, flash && erase ? kEraseUs : kAnswerUs + delay, now_us);
        return;
    }
    if (m_command == Command::Erase) {
        if (stage == 2U) {
            send(std::array<uint8_t, 3>{0, 0, 0}); // one sector
        } else if (stage == 4U) {
            send(std::array<uint8_t, 3>{0, m_erased, m_erased});
        } else {
            finished(now_us);
        }
        return;
    }
    if (stage == 2U) {
        sendAddress();
        return;
    }
    const auto bytes = block();
    if (stage == 4U && m_command == Command::Read) {
        const auto n = static_cast<uint8_t>(bytes.size() - 1U);
        send(std::array<uint8_t, 2>{n, static_cast<uint8_t>(~n)});
    } else if (stage == 4U) {
        const size_t padded = (bytes.size() + kWordBytes - 1U) / kWordBytes * kWordBytes;
        const auto out = frameBuffer();
        out[0] = static_cast<uint8_t>(padded - 1U);
        std::copy(bytes.begin(), bytes.end(), out.begin() + 1);
        std::fill_n(out.begin() + 1 + static_cast<std::ptrdiff_t>(bytes.size()), padded - bytes.size(), uint8_t{0xFF});
        out[padded + 1U] = xorOf(out.first(padded + 1U));
        m_frame_len = padded + 2U;
        m_act = Act::Send;
    } else if (stage == 6U && m_command == Command::Read) {
        m_receive = bytes.size();
        m_act = Act::Receive;
    } else {
        finished(now_us);
    }
}

// ---- Transfers ------------------------------------------------------------------------

bool RomDriver::startTransfer()
{
    const auto out = frameBuffer();
    size_t n = m_frame_len;
    if (m_act == Act::AwaitAck || m_act == Act::Receive) {
        const size_t want = m_act == Act::Receive ? m_receive : 1U;
        if (!m_spi) {
            m_in_flight = m_rom->startRom({}, want);
            return m_in_flight;
        }
        // SPI clocks zeros; before data the ROM sends one busy byte.
        n = want + (m_act == Act::Receive ? 1U : 0U);
        std::fill_n(out.begin(), n, uint8_t{0});
    } else if (m_act == Act::Acknowledge) {
        out[0] = kAck;
        n = 1;
    }
    m_in_flight = m_rom->startRom(out.first(n), m_spi ? n : 0U);
    return m_in_flight;
}

void RomDriver::transferred(const mod_bus::Exchange &result, int64_t now_us)
{
    const bool done = result.status == mod_bus::ExchangeStatus::Done;
    if (m_act == Act::AwaitAck) {
        const uint8_t byte = done && !result.rx.empty() ? result.rx[0] : uint8_t{0};
        if (byte == kAck) {
            m_answered = true;
            if (m_spi) {
                m_act = Act::Acknowledge;
            } else {
                nextAct(now_us);
            }
        } else if (byte == kNack) {
            m_answered = true;
            lost(now_us);
        }
        // Else it is busy, or doesn't acknowledge its address yet: ask again.
        return;
    }
    if (!done) {
        lost(now_us);
        return;
    }
    if (m_act == Act::Receive) {
        const auto data = result.rx.subspan(m_spi ? 1U : 0U);
        if (data.size() != m_receive) {
            lost(now_us);
            return;
        }
        const std::span<uint8_t> into = m_command == Command::GetId ? std::span<uint8_t>(m_id) : frameBuffer();
        std::copy(data.begin(), data.end(), into.begin());
    }
    nextAct(now_us);
}

void RomDriver::finished(int64_t now_us)
{
    const Command command = m_command;
    m_command = Command::None;
    switch (command) {
    case Command::Sync:
        begin(Command::GetId);
        nextAct(now_us);
        break;
    case Command::GetId:
        onId(now_us);
        break;
    case Command::Erase:
    case Command::Write:
        m_written = true; // the read-back tells
        break;
    case Command::Read:
        onRead(now_us);
        break;
    case Command::None:
        break;
    }
}

void RomDriver::onId(int64_t now_us)
{
    const uint32_t id = (uint32_t{m_id[1]} << 8U) | m_id[2];
    if (m_id[0] != 1U || id != m_chip.product_id) {
        retry(Error::Chip, id, now_us); // or a byte got lost
    }
}

void RomDriver::onRead(int64_t now_us)
{
    const auto expected = block();
    const auto read = frameBuffer().first(expected.size());
    if (!std::equal(expected.begin(), expected.end(), read.begin())) {
        retry(Error::Flash, m_at, now_us);
        return;
    }
    const auto end = m_at + static_cast<uint32_t>(expected.size());
    if (m_erased < m_chip.sectors) {
        m_at = end;
        if (m_at < sectorStart(m_erased + 1U)) {
            return; // the next block of the sector
        }
        ++m_erased;
        m_job->setErase(m_erased, m_chip.sectors);
        m_at = m_erased < m_chip.sectors ? m_at : 0U;
        m_written = false;
        m_attempts = 0;
        return;
    }
    m_written = false;
    m_attempts = 0;
    if (!m_first) {
        m_sha.update(read);
        m_job->consume(end);
    }
    m_at = end;
}

} // namespace mod_aux_link
