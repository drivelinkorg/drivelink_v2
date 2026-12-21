#pragma once

#include <cstdint>
#include <span>

#include "stm32_tim/tim_math.hpp"

/// STM32 general-purpose and advanced timers (TIM IP v2, shared by F4, G4
/// and H7, multi_controller/D-6) as PWM channels and encoder counters, with explicit units:
/// the caller names the timer, channel and pin alternate function (from
/// `hwcaps`), and the driver never picks one.
///
/// Sharing (multi_controller/D-67): PWM channels of one timer share it at one frequency; an
/// encoder owns its timer. A channel's force changes OCxM with a CCMRx
/// read-modify-write done with interrupts masked, so on a single-core MCU no
/// other channel's force or release can interleave, and `setCompare()`
/// touches only CCRx, so a force holds whatever it writes. OCxM is never
/// preloaded: CCPC stays 0 (RM0468 TIMx_CR2: CCPC = 0 leaves CCxE, CCxNE and
/// OCxM unbuffered). Advanced timers get MOE once, when the timer starts,
/// with break inputs off (multi_controller/D-158); MOE is never used as a force.
///
/// `open()` and `close()` are setup-time calls, never for real-time paths.
/// They claim the timer with interrupts masked, so any task may call them, and
/// neither allocates or blocks. A PWM channel's writes all happen under that
/// mask. An encoder configures its claimed timer outside it and then busy-waits
/// while its pins settle: about 10 us plus its input filter, bounded by a spin
/// count if the timer clock were stopped.
namespace stm32_tim {

/// Errors, in the H723's errno-like numbering (`diag::platform::errorCategory`).
inline constexpr int32_t kOk = 0;
inline constexpr int32_t kErrBusy = -16;       ///< the unit, channel or frequency is taken
inline constexpr int32_t kErrInvalidArg = -22; ///< no such unit or channel, a bad pin or frequency

enum class Bus : uint8_t { Apb1, Apb2 };

/// One timer of the MCU line. The table comes from a per-line source chosen
/// by the CMake source list (`src/tim_units_h72x.cpp`, `src/tim_units_f411.cpp`),
/// never by `#ifdef`.
struct UnitInfo {
    uint8_t unit = 0;         ///< TIMn
    uintptr_t base = 0;       ///< register block
    Bus bus = Bus::Apb1;      ///< for the kernel clock
    uint8_t enable_bit = 0;   ///< the timer's bit in rcc_enable and rcc_reset
    uintptr_t rcc_enable = 0; ///< RCC clock enable register (H7 APB1LENR/APB2ENR, F4 APB1ENR/APB2ENR)
    uintptr_t rcc_reset = 0;  ///< RCC reset register (H7 APB1LRSTR/APB2RSTR, F4 APB1RSTR/APB2RSTR)
    uint8_t channels = 0;     ///< output-compare channels 1..channels
    bool counter32 = false;   ///< 32-bit CNT and ARR
    bool main_output = false; ///< has BDTR (break, MOE): TIM1/8/15/16/17
    bool encoder = false;     ///< supports encoder mode on CH1/CH2
};

std::span<const UnitInfo> units() noexcept;
const UnitInfo *findUnit(uint8_t unit) noexcept;

/// The timer kernel clocks, set once by the target before any open().
void setClocks(uint32_t apb1_timer_hz, uint32_t apb2_timer_hz) noexcept;
uint32_t clockHz(const UnitInfo &unit) noexcept;

/// Keep `unit` from every open() (kErrBusy): a timer the board reserves,
/// such as the H723's TIM5 system clock (multi_controller/D-110). Set once at startup.
void reserve(uint8_t unit) noexcept;

/// A pin and its alternate function for a timer channel.
struct PinAf {
    uint8_t code = 0xFF; ///< `hwcaps` STM32 pin code
    uint8_t af = 0xFF;   ///< 0..15
};

/// One PWM output channel (PWM mode 1, active high), created forced low.
/// Noncopyable; its destructor closes it.
class PwmChannel {
public:
    PwmChannel() = default;
    ~PwmChannel() { close(); }
    PwmChannel(const PwmChannel &) = delete;
    PwmChannel &operator=(const PwmChannel &) = delete;

    /// Claim `channel` of TIM`unit` at `freq_hz` on `pin`. The first channel
    /// starts the timer; later ones must ask the same frequency (kErrBusy
    /// otherwise, as for a channel taken or a timer an encoder owns). The
    /// pin is switched to the timer only after the channel is forced low and
    /// enabled, so it goes from high-Z to low.
    int32_t open(uint8_t unit, uint8_t channel, PinAf pin, uint32_t freq_hz) noexcept;
    /// Force low, disable the channel, return the pin to analog (high-Z) and
    /// release the claim; the last channel stops the timer. Idempotent.
    void close() noexcept;
    bool isOpen() const noexcept { return m_base != 0; }

    /// Counts per PWM period (ARR + 1); compares at or above it are 100 %.
    uint32_t period() const noexcept { return m_period; }
    /// Write CCRx only (preloaded: takes effect at the next period). No lock.
    void setCompare(uint32_t compare) noexcept;
    /// Hold the output low (OCxM "force inactive") whatever setCompare() does.
    /// Interrupt-masked CCMRx read-modify-write; any context.
    void forceLow() noexcept;
    /// Back to PWM mode 1; the output follows the compare from the next
    /// period. Interrupt-masked CCMRx read-modify-write; any context.
    void releaseForce() noexcept;
    /// setCompare() and releaseForce() as one interrupt-masked step, so a
    /// concurrent forceLow() lands wholly before or after it (the servo).
    void writeAndRelease(uint32_t compare) noexcept;

private:
    uintptr_t m_base = 0;
    uint32_t m_period = 0;
    uint32_t m_max_compare = 0;
    uint8_t m_unit = 0;
    uint8_t m_channel = 0;
    uint8_t m_pin = 0xFF;
};

/// A quadrature encoder on CH1 and CH2 of an encoder timer, x4 decoding.
/// Noncopyable; its destructor closes it.
class EncoderCounter {
public:
    EncoderCounter() = default;
    ~EncoderCounter() { close(); }
    EncoderCounter(const EncoderCounter &) = delete;
    EncoderCounter &operator=(const EncoderCounter &) = delete;

    /// Claim TIM`unit` whole. `ch1` and `ch2` are the pins on CH1 and CH2;
    /// `swapped` when A is on CH2, which negates the count. `glitch_ns`
    /// picks the input filter (multi_controller/D-156).
    int32_t open(uint8_t unit, PinAf ch1, PinAf ch2, bool swapped, bool pullup, uint16_t glitch_ns) noexcept;
    void close() noexcept;
    bool isOpen() const noexcept { return m_base != 0; }

    /// The accumulated count, 0 at open. 16-bit timers extend it by the
    /// difference since the previous read (multi_controller/D-157). One reader.
    int32_t read() noexcept;
    /// The filter open() chose.
    const InputFilter &filter() const noexcept { return m_filter; }

private:
    uintptr_t m_base = 0;
    CountExtender m_extender;
    InputFilter m_filter{};
    uint8_t m_unit = 0;
    uint8_t m_pins[2] = {0xFF, 0xFF};
    bool m_counter32 = false;
    bool m_swapped = false;
};

} // namespace stm32_tim
