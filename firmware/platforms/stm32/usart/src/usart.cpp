// STM32 USART byte driver (see stm32_usart/usart.hpp). Register bits are
// from RM0468's USART register map; usart_units_h72x.cpp checks them against
// the CMSIS names.
#include "stm32_usart/usart.hpp"

#include "stm32_usart/usart_math.hpp"
#include "stm32_usart/usart_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_usart {
namespace {

using namespace regs;

constexpr uint8_t kMaxUnitNumber = 10;
Usart *g_ports[kMaxUnitNumber + 1]{};
uint32_t g_apb1_group_hz = 0;
uint32_t g_apb2_group_hz = 0;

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

USART_TypeDef &regsOf(const UnitInfo &info) noexcept { return *reinterpret_cast<USART_TypeDef *>(info.base); }

volatile uint32_t &enableReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LENR : RCC->APB2ENR;
}

volatile uint32_t &resetReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LRSTR : RCC->APB2RSTR;
}

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    for (const auto &info : units()) {
        if (info.unit == unit) { return &info; }
    }
    return nullptr;
}

void setClocks(uint32_t apb1_group_hz, uint32_t apb2_group_hz) noexcept
{
    g_apb1_group_hz = apb1_group_hz;
    g_apb2_group_hz = apb2_group_hz;
}

uint32_t clockHz(const UnitInfo &unit) noexcept { return unit.bus == Bus::Apb2 ? g_apb2_group_hz : g_apb1_group_hz; }

int32_t Usart::open(uint8_t unit, uint32_t baud, ConfigurePins configure_pins, void *pins_context, Wake wake,
                    void *wake_context) noexcept
{
    if (isOpen()) { return kErrBusy; }
    const UnitInfo *info = findUnit(unit);
    if (info == nullptr || info->unit > kMaxUnitNumber) { return kErrInvalidArg; }
    const BaudSetting setting = usartBaud(clockHz(*info), baud);
    if (!setting.ok) { return kErrInvalidArg; }
    {
        const IrqMask mask;
        if (g_ports[info->unit] != nullptr) { return kErrBusy; }
        g_ports[info->unit] = this;
    }
    m_info = info;
    m_baud = baud;
    m_wake = wake;
    m_wake_context = wake_context;
    m_rx.reset();
    m_tx.reset();
    m_errors.store(0U, std::memory_order_relaxed);
    m_overruns.store(0U, std::memory_order_relaxed);
    m_ring_overflows.store(0U, std::memory_order_relaxed);
    m_line_errors.store(0U, std::memory_order_relaxed);

    const uint32_t bit = 1U << info->enable_bit;
    {
        const IrqMask mask;
        auto &enable = enableReg(*info);
        auto &reset = resetReg(*info);
        enable = enable | bit;
        readBack(enable);
        reset = reset | bit;
        readBack(reset);
        reset = reset & ~bit;
        readBack(reset);
    }
    auto &u = regsOf(*info);
    // Configured with UE cleared: 8N1 (M = 0, no parity, STOP = 1), OVER16,
    // prescaler 1, FIFO mode with the RX threshold at half and the TX one at
    // empty, the receiver timeout on, errors interrupting.
    u.CR1 = 0U;
    u.PRESC = 0U;
    u.BRR = setting.brr;
    u.CR2 = kCr2Rtoen;
    u.RTOR = kRxTimeoutBits;
    u.CR3 = kCr3Eie | kCr3Rxftie | (kFifoHalf << kCr3RxftcfgPos) | (kFifoEmpty << kCr3TxftcfgPos);
    u.CR1 = kCr1Fifoen | kCr1Rtoie | kCr1Te | kCr1Re | kCr1Ue;
    readBack(u.CR1);
    // TX now idles high: hand the pins over, then drop whatever the RX input
    // saw before its pin was connected. TC stays: nothing has been sent, so
    // the transmitter is idle (txIdle()).
    if (configure_pins != nullptr) { configure_pins(pins_context); }
    u.RQR = kRqrRxfrq;
    u.ICR = kIcrOpen;
    readBack(u.CR1);
    const auto irq = static_cast<IRQn_Type>(info->irq);
    NVIC_SetPriority(irq, kIrqPriority);
    NVIC_ClearPendingIRQ(irq);
    NVIC_EnableIRQ(irq);
    return kOk;
}

void Usart::close() noexcept
{
    if (!isOpen()) { return; }
    const UnitInfo &info = *m_info;
    NVIC_DisableIRQ(static_cast<IRQn_Type>(info.irq));
    auto &u = regsOf(info);
    u.CR1 = 0U;
    readBack(u.CR1);
    {
        const IrqMask mask;
        auto &enable = enableReg(info);
        enable = enable & ~(1U << info.enable_bit);
        readBack(enable);
        g_ports[info.unit] = nullptr;
    }
    NVIC_ClearPendingIRQ(static_cast<IRQn_Type>(info.irq));
    m_info = nullptr;
    m_baud = 0;
}

size_t Usart::read(std::span<uint8_t> out) noexcept { return isOpen() ? m_rx.pop(out) : 0U; }

bool Usart::write(std::span<const uint8_t> bytes) noexcept
{
    if (!isOpen() || !m_tx.pushAll(bytes)) { return false; }
    // Start the TXFIFO now and arm its threshold interrupt for the rest. The
    // handler turns the interrupt off once the ring is empty; this runs with
    // it masked, so the bytes just queued always find it on.
    const IrqMask mask;
    fillTx();
    if (!m_tx.empty()) {
        auto &u = regsOf(*m_info);
        u.CR3 = u.CR3 | kCr3Txftie;
    }
    return true;
}

bool Usart::txIdle() const noexcept
{
    if (!isOpen()) { return true; }
    return m_tx.empty() && (regsOf(*m_info).ISR & kIsrTc) != 0U;
}

UsartCounters Usart::counters() const noexcept
{
    return {m_overruns.load(std::memory_order_relaxed), m_ring_overflows.load(std::memory_order_relaxed),
            m_line_errors.load(std::memory_order_relaxed)};
}

void Usart::fillTx() noexcept
{
    auto &u = regsOf(*m_info);
    uint8_t byte = 0;
    while ((u.ISR & kIsrTxfnf) != 0U && m_tx.pop(byte)) {
        u.TDR = byte;
    }
    if (m_tx.empty()) {
        u.CR3 = u.CR3 & ~kCr3Txftie;
    }
}

void Usart::onIrq() noexcept
{
    auto &u = regsOf(*m_info);
    const uint32_t isr = u.ISR;
    bool wake = false;

    // Errors first: clear them, count them, and keep the bytes. A byte with
    // a framing or noise error is still read out with the rest.
    const uint32_t line = isr & kIsrLineErrors;
    const uint32_t errors = line | (isr & kIsrOre);
    if (errors != 0U) {
        u.ICR = errors; // the clear bits sit at the flag positions
        uint32_t bits = 0;
        if ((isr & kIsrOre) != 0U) {
            m_overruns.fetch_add(1U, std::memory_order_relaxed);
            bits |= kErrorOverflow;
        }
        if (line != 0U) {
            m_line_errors.fetch_add(1U, std::memory_order_relaxed);
            bits |= kErrorLine;
        }
        m_errors.fetch_or(bits, std::memory_order_acq_rel);
        wake = true;
    }

    // RX: empty the FIFO into the ring. At most the FIFO depth plus what
    // arrives meanwhile; a full ring drops and counts.
    uint32_t dropped = 0;
    for (uint32_t n = 0; n < 2U * kFifoDepth && (u.ISR & kIsrRxfne) != 0U; ++n) {
        const auto byte = static_cast<uint8_t>(u.RDR);
        if (!m_rx.push(byte)) { ++dropped; }
        wake = true;
    }
    if (dropped != 0U) {
        m_ring_overflows.fetch_add(dropped, std::memory_order_relaxed);
        m_errors.fetch_or(kErrorOverflow, std::memory_order_acq_rel);
    }
    if ((isr & kIsrRtof) != 0U) {
        u.ICR = kIcrRtocf;
        wake = true;
    }

    // TX: refill while the threshold interrupt is armed.
    if ((u.CR3 & kCr3Txftie) != 0U) { fillTx(); }

    if (wake && m_wake != nullptr) { m_wake(m_wake_context); }
}

void irq(uint8_t unit) noexcept
{
    if (unit > kMaxUnitNumber) { return; }
    Usart *port = g_ports[unit];
    if (port != nullptr) { port->onIrq(); }
}

} // namespace stm32_usart
