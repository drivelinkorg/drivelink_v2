// STM32 I2C v2 interrupt-driven master (see stm32_i2c/master.hpp). Register
// bits are from RM0468's I2C register map; i2c_units_h72x.cpp checks them
// against the CMSIS names.
#include "stm32_i2c/master.hpp"

#include <initializer_list>

#include "stm32_i2c/i2c_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_i2c {
namespace {

using namespace regs;

constexpr uint8_t kMaxUnitNumber = 7;
Master *g_masters[kMaxUnitNumber + 1]{};
uint32_t g_i2c1235_hz = 0;
uint32_t g_i2c4_hz = 0;

class IrqMask {
public:
    IrqMask() noexcept : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask &) = delete;
    IrqMask &operator=(const IrqMask &) = delete;

private:
    uint32_t m_primask;
};

/// Read a register back, so the write before it has reached the peripheral.
void readBack(const volatile uint32_t &reg) noexcept
{
    const uint32_t value = reg;
    (void)value;
}

I2C_TypeDef &regsOf(const UnitInfo &info) noexcept { return *reinterpret_cast<I2C_TypeDef *>(info.base); }

volatile uint32_t &enableReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LENR : RCC->APB4ENR;
}

volatile uint32_t &resetReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LRSTR : RCC->APB4RSTR;
}

/// Clear PE for longer than three APB cycles (RM0468: the software reset),
/// then set it again.
void cyclePe(I2C_TypeDef &i2c) noexcept
{
    i2c.CR1 = i2c.CR1 & ~kCr1Pe;
    for (int i = 0; i < 3; ++i) { readBack(i2c.CR1); }
    i2c.CR1 = i2c.CR1 | kCr1Pe;
    readBack(i2c.CR1);
}

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    for (const auto &info : units()) {
        if (info.unit == unit) { return &info; }
    }
    return nullptr;
}

void setClocks(uint32_t i2c1235_hz, uint32_t i2c4_hz) noexcept
{
    g_i2c1235_hz = i2c1235_hz;
    g_i2c4_hz = i2c4_hz;
}

uint32_t clockHz(const UnitInfo &unit) noexcept { return unit.bus == Bus::Apb4 ? g_i2c4_hz : g_i2c1235_hz; }

int32_t Master::open(uint8_t unit, ConfigurePins configure_pins, void *context) noexcept
{
    if (isOpen()) { return kErrBusy; }
    const UnitInfo *info = findUnit(unit);
    if (info == nullptr || info->unit > kMaxUnitNumber || clockHz(*info) == 0U) { return kErrInvalidArg; }
    {
        const IrqMask mask;
        if (g_masters[info->unit] != nullptr) { return kErrBusy; }
        g_masters[info->unit] = this;
    }
    m_info = info;
    const uint32_t bit = 1U << info->enable_bit;
    auto &enable = enableReg(*info);
    auto &reset = resetReg(*info);
    {
        const IrqMask mask;
        enable = enable | bit;
        readBack(enable);
        reset = reset | bit;
        readBack(reset);
        reset = reset & ~bit;
        readBack(reset);
    }
    auto &i2c = regsOf(*info);
    // Analog filter on (ANFOFF = 0), DNF = 0, master only. TIMINGR is
    // written by the first transfer, with PE cleared.
    i2c.CR1 = 0;
    i2c.TIMINGR = 0;
    m_timingr = 0;
    i2c.ICR = kIcrAll;
    if (configure_pins != nullptr) { configure_pins(context); }
    i2c.CR1 = kCr1Interrupts | kCr1Pe;
    readBack(i2c.CR1);
    for (const int16_t irq : {info->event_irq, info->error_irq}) {
        NVIC_SetPriority(static_cast<IRQn_Type>(irq), kIrqPriority);
        NVIC_ClearPendingIRQ(static_cast<IRQn_Type>(irq));
        NVIC_EnableIRQ(static_cast<IRQn_Type>(irq));
    }
    return kOk;
}

uint32_t Master::busErrors() const noexcept
{
    const IrqMask mask;
    return m_bus_errors;
}

void Master::close() noexcept
{
    if (!isOpen()) { return; }
    const UnitInfo &info = *m_info;
    for (const int16_t irq : {info.event_irq, info.error_irq}) {
        NVIC_DisableIRQ(static_cast<IRQn_Type>(irq));
    }
    auto &i2c = regsOf(info);
    i2c.CR1 = 0;
    readBack(i2c.CR1);
    {
        const IrqMask mask;
        auto &enable = enableReg(info);
        enable = enable & ~(1U << info.enable_bit);
        readBack(enable);
        g_masters[info.unit] = nullptr;
        m_pending = false;
        m_phase = Phase::Idle;
    }
    m_info = nullptr;
}

int32_t Master::transfer(uint8_t address, uint32_t timingr, std::span<const uint8_t> tx, std::span<uint8_t> rx,
                         uint32_t timeout_ms) noexcept
{
    if (!isOpen() || address > 0x7FU || (tx.empty() && rx.empty())) { return kErrInvalidArg; }
    if (m_pending) { return kErrBusy; }
    auto &i2c = regsOf(*m_info);
    if (timingr != m_timingr) {
        // RM0468: TIMINGR may change only with PE cleared.
        i2c.CR1 = i2c.CR1 & ~kCr1Pe;
        for (int i = 0; i < 3; ++i) { readBack(i2c.CR1); }
        i2c.TIMINGR = timingr;
        i2c.CR1 = i2c.CR1 | kCr1Pe;
        readBack(i2c.CR1);
        m_timingr = timingr;
    }
    m_tx = tx.data();
    m_tx_len = tx.size();
    m_rx = rx.data();
    m_rx_len = rx.size();
    m_tx_pos = 0;
    m_rx_pos = 0;
    m_address = address;
    m_error = kOk;
    m_reset_after = false;
    m_result = kOk;
    m_task = os::currentTask();
    os::clearNotify();
    // A glitch on the lines can look like a START with no STOP after it, which leaves BUSY set: the next START
    // would wait out the timeout. This is the bus's only master, so BUSY between transfers is stale.
    if ((i2c.ISR & kIsrBusy) != 0U) {
        cyclePe(i2c);
        ++m_unit_resets;
    }
    i2c.ICR = kIcrAll;
    {
        const IrqMask mask;
        m_pending = true;
        if (m_tx_len != 0U) {
            // ES0491 §2.18.4: load the first byte before START, not on TXIS.
            i2c.ISR = kIsrTxe; // flush TXDR
            i2c.TXDR = m_tx[0];
            m_tx_pos = 1;
            startPhase(Phase::Write);
        } else {
            startPhase(Phase::Read);
        }
    }

    // A wait that times out ends the transfer. A notification that arrives
    // with the transfer still pending cannot come from this driver, but do not
    // trust a single one: wait once more, and only once, to stay bounded.
    for (int attempt = 0; attempt < 2 && m_pending; ++attempt) {
        if (!os::waitNotify(timeout_ms)) { break; }
    }
    bool timed_out = false;
    {
        const IrqMask mask;
        if (m_pending) {
            m_pending = false;
            m_phase = Phase::Idle;
            m_result = kErrTimeout;
            timed_out = true;
        }
    }
    if (timed_out || m_reset_after) {
        // Clearing PE stops the transfer, releases SCL and SDA and clears
        // the flags (RM0468 software reset).
        cyclePe(i2c);
        ++m_unit_resets;
        os::clearNotify();
    }
    return m_result;
}

void Master::startPhase(Phase phase) noexcept
{
    auto &i2c = regsOf(*m_info);
    m_phase = phase;
    const size_t len = phase == Phase::Write ? m_tx_len : m_rx_len;
    const size_t chunk = len > kMaxChunk ? kMaxChunk : len;
    m_chunk_end = chunk;
    uint32_t cr2 = (static_cast<uint32_t>(m_address) << 1U) << kCr2SaddPos;
    cr2 |= static_cast<uint32_t>(chunk) << kCr2NbytesPos;
    if (phase == Phase::Read) { cr2 |= kCr2RdWrn; }
    if (chunk < len) {
        cr2 |= kCr2Reload;
    } else if (phase == Phase::Read || m_rx_len == 0U) {
        cr2 |= kCr2Autoend; // the last phase ends with STOP; a write before a read ends at TC
    }
    i2c.CR2 = cr2 | kCr2Start;
}

void Master::nextChunk() noexcept
{
    auto &i2c = regsOf(*m_info);
    const size_t len = m_phase == Phase::Write ? m_tx_len : m_rx_len;
    const size_t left = len - m_chunk_end;
    const size_t chunk = left > kMaxChunk ? kMaxChunk : left;
    m_chunk_end += chunk;
    uint32_t cr2 = i2c.CR2 & ~(kCr2Nbytes | kCr2Reload | kCr2Autoend | kCr2Start | kCr2Stop);
    cr2 |= static_cast<uint32_t>(chunk) << kCr2NbytesPos;
    if (m_chunk_end < len) {
        cr2 |= kCr2Reload;
    } else if (m_phase == Phase::Read || m_rx_len == 0U) {
        cr2 |= kCr2Autoend;
    }
    i2c.CR2 = cr2;
}

void Master::finish(int32_t result) noexcept
{
    m_result = result;
    m_phase = Phase::Idle;
    m_pending = false;
    os::notifyFromIsr(m_task);
}

void Master::onEvent() noexcept
{
    if (!isOpen()) { return; }
    auto &i2c = regsOf(*m_info);
    const uint32_t isr = i2c.ISR;
    if (!m_pending) {
        // A late event after a timeout: clear what can be cleared.
        i2c.ICR = kIcrAll;
        return;
    }
    if ((isr & kIsrNackf) != 0U) {
        // The master sends STOP after a NACK by itself; STOPF ends the transfer.
        i2c.ICR = kIcrNackcf;
        m_error = kErrIo;
        i2c.ISR = kIsrTxe; // flush TXDR
    }
    if ((isr & kIsrRxne) != 0U) {
        const auto byte = static_cast<uint8_t>(i2c.RXDR);
        if (m_rx_pos < m_rx_len) { m_rx[m_rx_pos++] = byte; }
    }
    if ((isr & kIsrTxis) != 0U && (isr & kIsrNackf) == 0U) {
        i2c.TXDR = m_tx_pos < m_tx_len ? m_tx[m_tx_pos++] : 0U;
    }
    if ((isr & kIsrTcr) != 0U) {
        nextChunk();
    }
    if ((isr & kIsrTc) != 0U) {
        if (m_phase == Phase::Write && m_rx_len != 0U && m_error == kOk) {
            startPhase(Phase::Read); // repeated START
        } else {
            i2c.CR2 = i2c.CR2 | kCr2Stop;
        }
    }
    if ((isr & kIsrStopf) != 0U) {
        i2c.ICR = kIcrStopcf;
        finish(m_error);
    }
}

void Master::onError() noexcept
{
    if (!isOpen()) { return; }
    auto &i2c = regsOf(*m_info);
    const uint32_t isr = i2c.ISR;
    if ((isr & kIsrBerr) != 0U) {
        // ES0491 §2.18.2: a spurious BERR; the transfer carries on.
        i2c.ICR = kIcrBerrcf;
        ++m_bus_errors;
    }
    if ((isr & kIsrOvr) != 0U) {
        i2c.ICR = kIcrOvrcf; // slave-only with NOSTRETCH; never expected here
    }
    if ((isr & kIsrArlo) != 0U) {
        i2c.ICR = kIcrArlocf;
        if (m_pending) {
            m_reset_after = true;
            finish(kErrIo);
        }
    }
}

void eventIrq(uint8_t unit) noexcept
{
    if (unit <= kMaxUnitNumber && g_masters[unit] != nullptr) { g_masters[unit]->onEvent(); }
}

void errorIrq(uint8_t unit) noexcept
{
    if (unit <= kMaxUnitNumber && g_masters[unit] != nullptr) { g_masters[unit]->onError(); }
}

} // namespace stm32_i2c
