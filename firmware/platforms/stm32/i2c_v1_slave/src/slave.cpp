// STM32 I2C v1 target (see stm32_i2c_slave/slave.hpp and README.md). Register
// bits are from RM0383 §18.6; units_<line>.cpp checks them and the register
// layout against the CMSIS names.
#include "stm32_i2c_slave/slave.hpp"

#include <algorithm>

#include "stm32_device.h"
#include "stm32_gpio/irq_mask.hpp"
#include "stm32_i2c_slave/i2c_v1_bits.hpp"
#include "stm32_i2c_slave/i2c_v1_regs.hpp"

namespace stm32_i2c_slave {
namespace {

using namespace bits;

/// PRIMASK for a few dozen cycles: the task's buffer hand-offs, the first
/// enable and the stuck-bus reset, against the interrupts.
using Masked = stm32_gpio::IrqMask;

constexpr uint32_t kMinFastModeMhz = 4;  // RM0383 §18.3.2
constexpr uint32_t kMaxFreqMhz = 50;     // RM0383 §18.6.2
constexpr uint8_t kMinAddress = 0x08;    // 0x00..0x07 and 0x78..0x7F are reserved by the I2C spec
constexpr uint8_t kMaxAddress = 0x77;

volatile uint32_t &reg(uintptr_t address) { return *reinterpret_cast<volatile uint32_t *>(address); }

regs::Regs &regsOf(const UnitInfo &u) { return *reinterpret_cast<regs::Regs *>(u.base); }

void enableIrq(int16_t irq, uint8_t priority)
{
    const auto n = static_cast<IRQn_Type>(irq);
    NVIC_SetPriority(n, priority);
    NVIC_ClearPendingIRQ(n);
    NVIC_EnableIRQ(n);
}

bool validBuffers(const Config &c)
{
    const size_t tx = c.tx[0].size();
    const size_t rx = c.rx[0].size();
    bool ok = tx > 0U && tx <= 0xFFFFU && rx > 0U && rx <= 0xFFFFU;
    for (size_t i = 0; i < 2U; ++i) {
        ok = ok && c.tx[i].size() == tx && c.rx[i].size() == rx && c.tx[i].data() != nullptr &&
             c.rx[i].data() != nullptr;
    }
    return ok;
}

} // namespace

int Slave::open(const Config &config)
{
    if (m_open) {
        return kErrBusy;
    }
    const UnitInfo *u = config.unit;
    const uint32_t mhz = config.pclk_hz / 1'000'000U;
    if (u == nullptr || u->base == 0U || u->ev_irq < 0 || u->er_irq < 0 || !stm32_gpio::isValid(config.scl) ||
        !stm32_gpio::isValid(config.sda) || config.scl_af > 15U || config.sda_af > 15U ||
        config.address < kMinAddress || config.address > kMaxAddress || mhz < kMinFastModeMhz || mhz > kMaxFreqMhz ||
        !validBuffers(config) || config.now_us == nullptr) {
        return kErrInvalidArg;
    }
    m_cfg = config;
    for (size_t i = 0; i < 2U; ++i) {
        std::fill(m_cfg.tx[i].begin(), m_cfg.tx[i].end(), uint8_t{0});
        std::fill(m_cfg.rx[i].begin(), m_cfg.rx[i].end(), uint8_t{0});
    }
    m_buffers = SlaveBuffers{};
    m_enabled = false;
    m_addressed = false;
    m_sending = false;
    m_tx_sel = kNoBuffer;
    m_tx_pos = 0;
    m_rx_n = 0;
    m_first_ok = {};
    m_writing = kNoBuffer;
    m_taken = kNoBuffer;
    m_watching = false;

    {
        Masked masked;
        reg(u->rcc_enable) = reg(u->rcc_enable) | (1U << u->rcc_bit);
        const uint32_t on = reg(u->rcc_enable); // read back: the clock is on before the first access
        (void)on;
        reg(u->rcc_reset) = reg(u->rcc_reset) | (1U << u->rcc_bit);
        reg(u->rcc_reset) = reg(u->rcc_reset) & ~(1U << u->rcc_bit);
    }
    // Open-drain, no pull (the bus has its pull-ups). The unit is off (PE=0)
    // after its reset, so it drives neither line as the pins switch to AF.
    stm32_gpio::setAlternate(config.scl, config.scl_af, stm32_gpio::Pull::None, stm32_gpio::Drive::OpenDrain);
    stm32_gpio::setAlternate(config.sda, config.sda_af, stm32_gpio::Pull::None, stm32_gpio::Drive::OpenDrain);

    m_open = true;
    enableIrq(u->ev_irq, kIrqPriority);
    enableIrq(u->er_irq, kIrqPriority);
    return 0;
}

void Slave::configure()
{
    regs::Regs &r = regsOf(*m_cfg.unit);
    // SWRST cleared every register: interrupts, clock, own address and
    // filters again, the filters while PE=0 (RM0383 §18.6.10). NOSTRETCH=0
    // (D-18, ES0287 §2.9.5) and ENGC=0 stay at their reset value.
    r.CR2 = ((m_cfg.pclk_hz / 1'000'000U) & kCr2FreqMask) | kCr2Iterren | kCr2Itevten | kCr2Itbufen;
    r.OAR1 = kOar1Bit14 | (static_cast<uint32_t>(m_cfg.address) << kOar1AddPos);
    r.OAR2 = 0U;
    r.FLTR = kDigitalFilter; // ANOFF=0: the analog filter on as well
    r.CR1 = kCr1Pe;
    r.CR1 = kCr1Pe | kCr1Ack; // ACK reads 0 while PE=0, so after it
    m_addressed = false;
    m_sending = false;
    m_tx_sel = kNoBuffer;
    m_tx_pos = 0;
    m_rx_n = 0;
}

void Slave::resetUnit()
{
    regs::Regs &r = regsOf(*m_cfg.unit);
    r.CR1 = kCr1Swrst;
    r.CR1 = 0U;
    configure();
    count(Counter::Resets);
}

std::span<uint8_t> Slave::beginReply()
{
    if (!m_open) {
        return {};
    }
    uint8_t i = kNoBuffer;
    {
        Masked masked;
        i = m_buffers.beginWrite();
    }
    m_writing = i;
    return i == kNoBuffer ? std::span<uint8_t>{} : m_cfg.tx[i];
}

void Slave::commitReply(size_t reply_bytes)
{
    if (!m_open || m_writing == kNoBuffer) {
        return;
    }
    const auto len = static_cast<uint16_t>(std::min(reply_bytes, m_cfg.tx[0].size()));
    Masked masked;
    m_buffers.commitWrite(m_writing, len);
    m_writing = kNoBuffer;
    if (!m_enabled) {
        // The first reply: an RX buffer in flight, the unit on. Until now the
        // address was not acknowledged at all.
        const SlaveBuffers::Armed a = m_buffers.arm();
        if (a.tx != kNoBuffer) {
            configure();
            m_enabled = true;
        }
    }
}

bool Slave::takeRequest(Request &out)
{
    if (!m_open || m_taken != kNoBuffer) {
        return false;
    }
    SlaveBuffers::Frame f;
    {
        Masked masked;
        if (!m_buffers.take(f)) {
            return false;
        }
        out.first_byte_us = m_first_us[f.rx];
        out.have_first_byte = m_first_ok[f.rx];
    }
    m_taken = f.rx;
    out.data = std::span<const uint8_t>(m_cfg.rx[f.rx].data(), f.length);
    out.match_us = f.end_us;
    return true;
}

void Slave::releaseRequest()
{
    if (m_taken == kNoBuffer) {
        return;
    }
    Masked masked;
    m_buffers.release(m_taken);
    m_taken = kNoBuffer;
}

bool Slave::checkBus(int64_t now_us)
{
    if (!m_open || !m_enabled) {
        return false;
    }
    Masked masked;
    // SR2 alone is safe here: the interrupt reads SR2 after every SR1 read
    // that found ADDR set, so this read never completes an ADDR clear.
    const bool busy = (regsOf(*m_cfg.unit).SR2 & kSr2Busy) != 0U;
    const bool scl_low = !stm32_gpio::read(m_cfg.scl);
    const uint32_t progress = m_progress.load(std::memory_order_relaxed);
    const bool stuck = busy || scl_low;
    if (!stuck || !m_watching || progress != m_seen_progress) {
        // Idle, or bytes moved: a stuck spell starts at the next check that
        // finds the bus held with nothing moving.
        m_watching = stuck;
        m_seen_progress = progress;
        m_quiet_since = now_us;
        return false;
    }
    if (now_us - m_quiet_since < kReleaseUs) {
        return false;
    }
    count(Counter::BusRelease);
    if (m_addressed) {
        endTransfer(true);
    } else {
        resetUnit();
    }
    m_watching = false;
    m_seen_progress = m_progress.load(std::memory_order_relaxed);
    return true;
}

void Slave::serviceInterrupt()
{
    if (!m_open || !m_enabled) {
        return;
    }
    regs::Regs &r = regsOf(*m_cfg.unit);
    const uint32_t sr1 = r.SR1;
    const int64_t now = m_cfg.now_us();
    m_progress.fetch_add(1, std::memory_order_relaxed);

    // A request byte first: when the interrupt is late, the last one waits
    // beside the read-address match and belongs to that request.
    if ((sr1 & kSr1Rxne) != 0U) {
        onRxByte(static_cast<uint8_t>(r.DR), now);
    }
    const uint32_t errors = sr1 & (kSr1Berr | kSr1Arlo | kSr1Af | kSr1Ovr);
    if (errors != 0U) {
        r.SR1 = ~errors & kSr1ClearableMask; // rc_w0: only these clear
        if ((errors & kSr1Berr) != 0U) {
            count(Counter::Berr);
        }
        if ((errors & kSr1Arlo) != 0U) {
            count(Counter::Arlo);
        }
        if ((errors & kSr1Ovr) != 0U) {
            count(Counter::Ovr);
        }
        if (m_addressed) {
            // AF: the master NACKed the read's last byte, the normal end
            // (no STOPF follows a NACK). The others: a fault in our transfer.
            endTransfer((sr1 & kSr1Txe) == 0U);
            return;
        }
        // A bus error on another target's transfer: counted, nothing reset.
    }
    if ((sr1 & kSr1Stopf) != 0U) {
        r.CR1 = r.CR1; // SR1 read above, then a CR1 write: STOPF clear
        if (m_addressed) {
            endTransfer((sr1 & kSr1Txe) == 0U); // a write-only transfer, or a read ended without a NACK
        }
        return;
    }
    if ((sr1 & kSr1Addr) != 0U) {
        const uint32_t sr2 = r.SR2; // SR1 then SR2: ADDR clear, SCL released once DR is loaded
        onAddress((sr2 & kSr2Tra) != 0U, now);
        return; // a TxE now is the one the first byte leaves; the next interrupt serves it
    }
    if ((sr1 & (kSr1Txe | kSr1Btf)) != 0U && m_sending) {
        r.DR = nextTxByte();
    }
}

void Slave::onAddress(bool transmit, int64_t now)
{
    m_addressed = true;
    if (!transmit) {
        // The write phase: a new request into the RX buffer in flight.
        m_sending = false;
        m_rx_n = 0;
        const uint8_t rx = m_buffers.rxInFlight();
        if (rx != kNoBuffer) {
            m_first_ok[rx] = false;
        }
        return;
    }
    // The read phase: the request is complete. Hand it over, pick the newest
    // reply and load its first byte (SCL stretches until DR holds it).
    const uint16_t received = static_cast<uint16_t>(std::min<uint32_t>(m_rx_n, 0xFFFFU));
    const SlaveBuffers::Finish f = m_buffers.finish(received, now, true);
    if (f.overrun) {
        count(Counter::RxOverrun);
    }
    m_tx_sel = f.next.tx;
    m_tx_pos = 0;
    m_sending = true;
    m_rx_n = 0;
    regsOf(*m_cfg.unit).DR = nextTxByte();
    if (f.handed) {
        count(Counter::Requests);
        if (m_cfg.on_request != nullptr) {
            m_cfg.on_request(m_cfg.ctx);
        }
    }
}

void Slave::onRxByte(uint8_t byte, int64_t now)
{
    const uint8_t rx = m_buffers.rxInFlight();
    if (rx == kNoBuffer || m_sending) {
        return;
    }
    if (m_rx_n == 0U && !m_first_ok[rx]) {
        m_first_us[rx] = now; // the exchange started two byte times ago (aux_common::i2cExchangeStart)
        m_first_ok[rx] = true;
    }
    if (m_rx_n < m_cfg.rx[rx].size()) {
        m_cfg.rx[rx][m_rx_n++] = byte;
    } else {
        count(Counter::RxOverflow);
    }
}

uint8_t Slave::nextTxByte()
{
    uint8_t b = 0; // past the reply: zeros, never a stretch for want of data
    if (m_tx_sel != kNoBuffer && m_tx_pos < m_cfg.tx[m_tx_sel].size()) {
        b = m_cfg.tx[m_tx_sel][m_tx_pos];
    }
    if (m_tx_pos < 0xFFFF'FFFFU) {
        ++m_tx_pos;
    }
    return b;
}

void Slave::endTransfer(bool dr_full)
{
    if (m_sending && m_tx_sel != kNoBuffer) {
        // A byte still in DR never left: the master stopped before it.
        const uint32_t sent = dr_full && m_tx_pos > 0U ? m_tx_pos - 1U : m_tx_pos;
        if (sent < m_buffers.txLength(m_tx_sel)) {
            count(Counter::Partial);
        }
    }
    resetUnit();
}

} // namespace stm32_i2c_slave
