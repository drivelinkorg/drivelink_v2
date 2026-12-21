#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "stm32_gpio/gpio.hpp"
#include "stm32_slave_buffers/slave_buffers.hpp"

/// An SPI slave on the STM32 "v1" SPI IP with the F2/F4/F7 DMA streams
/// (README.md): double-buffered DMA, hardware NSS, and the peripheral and
/// both streams reset at every rising NSS edge and whenever a newer reply is
/// committed between exchanges (aux_controller D-17).
/// Knows nothing of the aux link: the caller gives it reply bytes and takes
/// received frames.
namespace stm32_spi_slave {

// The buffer ownership it shares with the I2C v1 slave (slave_buffers/).
using stm32_slave_buffers::fillTx;
using stm32_slave_buffers::kNoBuffer;
using stm32_slave_buffers::SlaveBuffers;

/// One SPI unit with its fixed DMA streams and the EXTI line its NSS pin
/// uses. Addresses are register bases (host memory in the tests); the RCC
/// registers are named by address with the unit's bit, as the TIM unit
/// table does.
struct UnitInfo {
    uint8_t unit = 0;
    uintptr_t spi = 0;        ///< SPI_TypeDef
    uintptr_t dma = 0;        ///< DMA_TypeDef; its streams follow it (stream n at +0x10 + 0x18 n)
    uint8_t rx_stream = 0;
    uint8_t tx_stream = 0;
    uint8_t channel = 0;      ///< DMA request channel (CHSEL) of both streams
    uintptr_t rcc_enable = 0; ///< the SPI's APB enable register
    uintptr_t rcc_reset = 0;  ///< and its reset register
    uint8_t rcc_bit = 0;
    uintptr_t rcc_dma_enable = 0; ///< AHB1ENR
    uint8_t rcc_dma_bit = 0;
    int16_t spi_irq = -1;
    int16_t rx_irq = -1;
    int16_t tx_irq = -1;
    uintptr_t exti = 0;           ///< EXTI_TypeDef
    uintptr_t syscfg = 0;         ///< SYSCFG_TypeDef (EXTICR)
    uintptr_t rcc_syscfg_enable = 0; ///< APB2ENR
    uint8_t rcc_syscfg_bit = 0;
};

/// The MCU line's unit, or nullptr (`src/units_<line>.cpp`).
const UnitInfo *findUnit(uint8_t unit) noexcept;
/// The interrupt of EXTI line `line` (0..15) on the MCU line.
int16_t extiIrq(uint8_t line) noexcept;

/// An interrupt-safe time source in microseconds (the target's
/// core_os::nowUs()).
using NowFn = int64_t (*)();
/// Called from the NSS interrupt when a frame was handed to the task.
using FrameFn = void (*)(void *ctx);

struct Config {
    const UnitInfo *unit = nullptr;
    stm32_gpio::Pin nss;
    stm32_gpio::Pin sck;
    stm32_gpio::Pin miso;
    stm32_gpio::Pin mosi;
    uint8_t af = 0;
    /// SPI mode 0..3 (CPOL bit 1, CPHA bit 0).
    uint8_t mode = 0;
    /// Two TX and two RX buffers of one capacity (at most 65535, a multiple
    /// of 4), owned by the caller for the driver's life.
    std::array<std::span<uint8_t>, 2> tx;
    std::array<std::span<uint8_t>, 2> rx;
    NowFn now_us = nullptr;
    FrameFn on_frame = nullptr;
    void *ctx = nullptr;
};

/// A received frame, valid until releaseFrame().
struct Frame {
    std::span<const uint8_t> data;
    int64_t end_us = 0; ///< the rising NSS edge
};

/// Errors, the H723 drivers' errno-like numbers.
inline constexpr int kErrInvalidArg = -22;
inline constexpr int kErrBusy = -16;

/// NVIC priorities: NSS edges at the highest FreeRTOS-callable priority
/// (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5, as TIM5 and USB), the
/// error interrupts one below. Both may call FreeRTOS.
inline constexpr uint8_t kNssIrqPriority = 5;
inline constexpr uint8_t kErrorIrqPriority = 6;
/// The fall timestamps kept for the exchange-start match.
inline constexpr size_t kFallRing = 16;

/// The driver's counters, in the order the aux's `aux driver:` line prints
/// them (README "Counters").
enum class Counter : uint8_t { Transfers, NssFalls, NotArmed, RxOverrun, DmaErr, SpiErr, Count };
inline constexpr std::array<const char *, static_cast<size_t>(Counter::Count)> kCounterNames{
    "transfers", "nss_falls", "not_armed", "rx_overrun", "dma_err", "spi_err"};

class Slave {
public:
    Slave() = default;
    Slave(const Slave &) = delete;
    Slave &operator=(const Slave &) = delete;

    /// Clocks, pins, the SPI reset, the NSS EXTI line (both edges) and the
    /// interrupts. Nothing is armed until the first commitReply(). Returns 0,
    /// kErrInvalidArg (bad unit, pins, mode or buffers) or kErrBusy (open).
    int open(const Config &config);

    // --- Task side ---

    /// The TX buffer to write the next reply into (its full capacity), or an
    /// empty span when one is already being written.
    std::span<uint8_t> beginReply();
    /// The buffer from beginReply() holds the next reply; both streams run
    /// `length` bytes (<= capacity, the caller zero-fills past the reply).
    /// Between exchanges (NSS high) it goes out in the next one: armed now
    /// if nothing is armed, or swapped in for the reply the last rising edge
    /// armed (the peripheral and streams reset and re-armed, as at that
    /// edge) while nothing has been clocked. During an exchange, the next
    /// rising edge arms it.
    void commitReply(size_t length);
    /// The oldest received frame not taken yet.
    bool takeFrame(Frame &out);
    void releaseFrame();
    /// A copy of the fall timestamps ring (`ring[i % kFallRing]` is fall i)
    /// and the fall count.
    uint32_t copyFalls(std::array<int64_t, kFallRing> &ring) const;

    // --- Interrupts (the target's vector handlers) ---

    /// EXTI: NSS fell or rose (both edges; the pin level tells which).
    void onNssInterrupt();
    /// Either DMA stream: transfer and direct-mode errors.
    void onDmaInterrupt();
    /// SPI: overrun and mode fault.
    void onSpiInterrupt();

    const std::atomic<uint32_t> &counter(Counter c) const { return m_counters[static_cast<size_t>(c)]; }

    /// SPI resets through RCC since open(): one per finished exchange and
    /// one per reply swapped in between exchanges.
    uint32_t spiResets() const { return m_resets; }
    bool armed() const { return m_armed; }
    const SlaveBuffers &buffers() const { return m_buffers; }

private:
    void fall(int64_t now);
    void rise(int64_t now);
    /// Program and start both streams and the SPI. Interrupts masked.
    void armWith(const SlaveBuffers::Armed &a);
    /// SPI off, both streams off, the received length, the SPI reset.
    uint16_t stop();
    /// Armed, no NSS edge pending and no byte received since the arm.
    /// Interrupts masked.
    bool idleSinceArm();
    bool nssHigh() const;

    Config m_cfg;
    bool m_open = false;
    bool m_armed = false;
    bool m_in_frame = false;
    bool m_frame_valid = true;
    uint16_t m_armed_length = 0;
    uint8_t m_writing = kNoBuffer;
    uint8_t m_taken = kNoBuffer;
    SlaveBuffers m_buffers;
    std::array<int64_t, kFallRing> m_falls{};
    uint32_t m_fall_count = 0;
    uint32_t m_resets = 0;
    void count(Counter c) { m_counters[static_cast<size_t>(c)].fetch_add(1, std::memory_order_relaxed); }

    std::array<std::atomic<uint32_t>, static_cast<size_t>(Counter::Count)> m_counters{};
};

} // namespace stm32_spi_slave
