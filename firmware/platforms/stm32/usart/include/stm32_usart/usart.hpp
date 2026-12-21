#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "stm32_usart/ring.hpp"

/// STM32 USART byte driver with its FIFOs and interrupts, no DMA (multi_controller/D-172).
/// One `Usart` owns one unit, 8N1 at 16x oversampling.
///
/// - RX: the RXFIFO threshold (half, 8 bytes) and the receiver timeout (two
///   characters of quiet line) interrupt; the handler moves every byte in the
///   RXFIFO into a ring and calls the owner's wake hook.
/// - TX: `write()` queues a whole buffer into a ring or nothing; the TXFIFO
///   threshold interrupt (TXFIFO empty) refills 16 bytes at a time and turns
///   itself off once the ring is empty.
/// - Errors: an overrun (the handler was late) or a full RX ring reads as
///   `kErrorOverflow`, a framing, noise or parity error as `kErrorLine`. The
///   flags are cleared and counted; bytes already in the ring stay.
///
/// No allocation and no wait. One task reads and one task writes; the
/// interrupt handler is the other side of each ring. Pins are the caller's:
/// `open()` enables the unit first, so TX idles high before the pin becomes
/// its alternate function.
namespace stm32_usart {

inline constexpr int32_t kOk = 0;
inline constexpr int32_t kErrBusy = -16;       ///< the unit is taken
inline constexpr int32_t kErrInvalidArg = -22; ///< no such unit, no kernel clock, or a rate it cannot make

/// NVIC priority of the unit's interrupt: the host link's, the USB link's 5
/// (configMAX_SYSCALL_INTERRUPT_PRIORITY), so the wake hook may give a semaphore.
inline constexpr uint8_t kIrqPriority = 5;

inline constexpr size_t kRxRingBytes = 4096;
inline constexpr size_t kTxRingBytes = 4096;

/// `takeErrors()` bits.
inline constexpr uint32_t kErrorOverflow = 1U << 0;
inline constexpr uint32_t kErrorLine = 1U << 1;

enum class Bus : uint8_t { Apb1, Apb2 };

struct UnitInfo {
    uint8_t unit = 0;       ///< USARTn or UARTn
    uintptr_t base = 0;     ///< register block
    Bus bus = Bus::Apb1;    ///< enable/reset register and kernel clock group
    uint8_t enable_bit = 0; ///< in RCC APB1LENR/APB1LRSTR or APB2ENR/APB2RSTR
    int16_t irq = 0;
};

/// The MCU line's units (`src/usart_units_h72x.cpp` for the H723).
std::span<const UnitInfo> units() noexcept;
const UnitInfo *findUnit(uint8_t unit) noexcept;

/// The kernel clocks the target selected: the APB1 group (H72x
/// USART234578SEL) and the APB2 group (USART16910SEL).
void setClocks(uint32_t apb1_group_hz, uint32_t apb2_group_hz) noexcept;
uint32_t clockHz(const UnitInfo &unit) noexcept;

struct UsartCounters {
    uint32_t overruns = 0;       ///< ORE: the RXFIFO overflowed
    uint32_t ring_overflows = 0; ///< bytes dropped on a full RX ring
    uint32_t line_errors = 0;    ///< FE, NE or PE
};

class Usart {
public:
    Usart() = default;
    ~Usart() { close(); }
    Usart(const Usart &) = delete;
    Usart &operator=(const Usart &) = delete;

    using ConfigurePins = void (*)(void *context) noexcept;
    /// Called from the interrupt handler after it moved bytes or saw an error.
    using Wake = void (*)(void *context) noexcept;

    /// Claim `unit` at `baud`, reset it, enable it, then configure the
    /// caller's pins and enable the interrupt. kErrBusy if another `Usart`
    /// holds it; kErrInvalidArg for an unknown unit, no kernel clock or a
    /// rate `usartBaud()` refuses.
    int32_t open(uint8_t unit, uint32_t baud, ConfigurePins configure_pins, void *pins_context, Wake wake,
                 void *wake_context) noexcept;
    /// Disable the interrupt and the unit and release the claim. Idempotent;
    /// the pins stay as they are.
    void close() noexcept;
    bool isOpen() const noexcept { return m_info != nullptr; }
    uint8_t unit() const noexcept { return m_info ? m_info->unit : 0U; }
    uint32_t baud() const noexcept { return m_baud; }

    /// Reader: take up to `out.size()` received bytes.
    size_t read(std::span<uint8_t> out) noexcept;
    /// Writer: queue all of `bytes`, or nothing when the TX ring cannot hold
    /// them now. False when closed.
    bool write(std::span<const uint8_t> bytes) noexcept;
    /// Writer: what `write()` can take now.
    size_t writeSpace() const noexcept { return m_tx.space(); }
    /// True when every queued byte has left the shift register.
    bool txIdle() const noexcept;
    /// The `kError*` bits since the last call.
    uint32_t takeErrors() noexcept { return m_errors.exchange(0U, std::memory_order_acq_rel); }
    UsartCounters counters() const noexcept;

    /// Interrupt entry point (from `irq()`).
    void onIrq() noexcept;

private:
    void fillTx() noexcept;

    const UnitInfo *m_info = nullptr;
    Wake m_wake = nullptr;
    void *m_wake_context = nullptr;
    uint32_t m_baud = 0;
    Ring<kRxRingBytes> m_rx;
    Ring<kTxRingBytes> m_tx;
    std::atomic<uint32_t> m_errors{0};
    std::atomic<uint32_t> m_overruns{0};
    std::atomic<uint32_t> m_ring_overflows{0};
    std::atomic<uint32_t> m_line_errors{0};
};

/// Dispatch the USARTn/UARTn interrupt to its open driver (the target's
/// `USARTn_IRQHandler` and `UARTn_IRQHandler` call this).
void irq(uint8_t unit) noexcept;

} // namespace stm32_usart
