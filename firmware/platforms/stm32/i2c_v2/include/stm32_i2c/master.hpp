#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

/// STM32 I2C v2 interrupt-driven master (multi_controller/D-164). One `Master` owns one unit.
///
/// `transfer()` blocks its calling task on a task notification, bounded by
/// the timeout, while the event and error interrupts (priority 6) move the
/// bytes: a write phase, then a repeated START and a read phase when the
/// read buffer is nonempty. Above 255 bytes a phase continues with RELOAD.
///
/// - A NACK (address or data) ends the transfer with `kErrIo`; the master
///   sends STOP by itself.
/// - Arbitration loss ends it with `kErrIo` and resets the unit (PE).
/// - A bus error is cleared and counted, and the transfer goes on (ES0491
///   §2.18.2: the H723 can raise BERR spuriously; Tarun's call in M11).
/// - A timeout clears PE, which stops the transfer and releases the lines,
///   and returns `kErrTimeout`.
///
/// No allocation and no wait outside `transfer()`. Pins are the caller's
/// (the `bus_master` layer sets them to open-drain AF).
namespace stm32_i2c {

inline constexpr int32_t kOk = 0;
inline constexpr int32_t kErrIo = -5;            ///< NACK or arbitration loss
inline constexpr int32_t kErrBusy = -16;         ///< the unit is taken
inline constexpr int32_t kErrInvalidArg = -22;   ///< no such unit, no clock, bad address or buffers
inline constexpr int32_t kErrTimeout = -110;     ///< no completion within the timeout

/// NVIC priority of the event and error interrupts: below the FreeRTOS
/// syscall ceiling (5), so the ISRs may notify a task.
inline constexpr uint8_t kIrqPriority = 6;

enum class Bus : uint8_t { Apb1, Apb4 };

struct UnitInfo {
    uint8_t unit = 0;       ///< I2Cn
    uintptr_t base = 0;     ///< register block
    Bus bus = Bus::Apb1;    ///< enable/reset register; I2C4 also has its own kernel clock
    uint8_t enable_bit = 0; ///< in RCC APB1LENR/APB1LRSTR or APB4ENR/APB4RSTR
    int16_t event_irq = 0;
    int16_t error_irq = 0;
};

/// The MCU line's units (`src/i2c_units_h72x.cpp` for the H723).
std::span<const UnitInfo> units() noexcept;
const UnitInfo *findUnit(uint8_t unit) noexcept;

/// The kernel clocks the target selected (I2C1/2/3/5 and I2C4).
void setClocks(uint32_t i2c1235_hz, uint32_t i2c4_hz) noexcept;
uint32_t clockHz(const UnitInfo &unit) noexcept;

class Master {
public:
    Master() = default;
    ~Master() { close(); }
    Master(const Master &) = delete;
    Master &operator=(const Master &) = delete;

    using ConfigurePins = void (*)(void *context) noexcept;

    /// Claim I2C`unit`, reset it, configure the caller's pins if requested,
    /// then enable the unit and its interrupts. kErrBusy if
    /// another master holds it; kErrInvalidArg for an unknown unit or one
    /// with no kernel clock.
    int32_t open(uint8_t unit, ConfigurePins configure_pins = nullptr, void *context = nullptr) noexcept;
    /// Disable the interrupts and the unit and release the claim. Idempotent.
    void close() noexcept;
    bool isOpen() const noexcept { return m_info != nullptr; }
    uint8_t unit() const noexcept { return m_info ? m_info->unit : 0U; }

    /// Write `tx` to the 7-bit `address`, then, if `rx` is nonempty, a
    /// repeated START and read `rx`. Either may be empty but not both.
    /// `timingr` comes from `i2cTiming()`. Blocks up to about `timeout_ms`.
    int32_t transfer(uint8_t address, uint32_t timingr, std::span<const uint8_t> tx, std::span<uint8_t> rx,
                     uint32_t timeout_ms) noexcept;

    uint32_t busErrors() const noexcept; ///< BERR flags cleared and ignored
    uint32_t unitResets() const noexcept { return m_unit_resets; } ///< PE cycles after a timeout, ARLO or a stale BUSY

    /// Interrupt entry points (from `eventIrq()` and `errorIrq()`).
    void onEvent() noexcept;
    void onError() noexcept;

private:
    enum class Phase : uint8_t { Idle, Write, Read };

    void startPhase(Phase phase) noexcept;
    void nextChunk() noexcept;
    void finish(int32_t result) noexcept;

    const UnitInfo *m_info = nullptr;
    const uint8_t *m_tx = nullptr;
    uint8_t *m_rx = nullptr;
    void *m_task = nullptr;
    size_t m_tx_len = 0;
    size_t m_rx_len = 0;
    size_t m_tx_pos = 0;      ///< bytes written to TXDR
    size_t m_rx_pos = 0;      ///< bytes read from RXDR
    size_t m_chunk_end = 0;   ///< phase byte count the current NBYTES reaches
    uint32_t m_timingr = 0;
    uint32_t m_bus_errors = 0;
    uint32_t m_unit_resets = 0;
    volatile int32_t m_result = kOk;
    volatile bool m_pending = false;
    int32_t m_error = kOk;    ///< a NACK seen, reported at STOP
    uint8_t m_address = 0;
    Phase m_phase = Phase::Idle;
    volatile bool m_reset_after = false;
};

/// Dispatch an I2Cn event or error interrupt to its open master (the
/// target's `I2Cn_EV_IRQHandler` and `I2Cn_ER_IRQHandler` call these).
void eventIrq(uint8_t unit) noexcept;
void errorIrq(uint8_t unit) noexcept;

/// The wait primitive, a task notification on the target
/// (`src/notify_freertos.cpp`) and a model in the native tests.
namespace os {
void *currentTask() noexcept;
/// Drop any notification left from an earlier transfer.
void clearNotify() noexcept;
/// Block up to `timeout_ms` (rounded up to whole ticks, plus one) for a
/// notification; true when one arrived.
bool waitNotify(uint32_t timeout_ms) noexcept;
void notifyFromIsr(void *task) noexcept;
} // namespace os

} // namespace stm32_i2c
