#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "stm32_gpio/gpio.hpp"
#include "stm32_slave_buffers/slave_buffers.hpp"

/// An I2C target (slave) on the older STM32 I2C IP (the F1/F2/F4/L1 "v1"
/// I2C: CR1, CR2, OAR1, DR, SR1, SR2), interrupt-driven with clock
/// stretching, reset through CR1.SWRST at the end of every transfer
/// addressed to it, so each reply starts at its first byte
/// (aux_controller/D-18), and released by a task-side check when the bus
/// stays stuck (aux_controller/D-19). README.md has the timing, the reset rule and the
/// counters. Knows nothing of the aux link: the caller gives it reply bytes
/// and takes received requests.
namespace stm32_i2c_slave {

using stm32_slave_buffers::fillTx;
using stm32_slave_buffers::kNoBuffer;
using stm32_slave_buffers::SlaveBuffers;

/// One I2C unit. Addresses are register bases (host memory in the tests);
/// the RCC registers are named by address with the unit's bit, as the TIM
/// and SPI slave unit tables do.
struct UnitInfo {
    uint8_t unit = 0;
    uintptr_t base = 0;       ///< the unit's registers (RM0383 §18.6.11)
    uintptr_t rcc_enable = 0; ///< its APB enable register
    uintptr_t rcc_reset = 0;  ///< and its reset register
    uint8_t rcc_bit = 0;
    int16_t ev_irq = -1;
    int16_t er_irq = -1;
};

/// The MCU line's unit, or nullptr (`src/units_<line>.cpp`).
const UnitInfo *findUnit(uint8_t unit) noexcept;

/// An interrupt-safe time source in microseconds (the target's
/// core_os::nowUs()).
using NowFn = int64_t (*)();
/// Called from the interrupt when a request was handed to the task.
using RequestFn = void (*)(void *ctx);

struct Config {
    const UnitInfo *unit = nullptr;
    stm32_gpio::Pin scl;
    stm32_gpio::Pin sda;
    uint8_t scl_af = 0;
    uint8_t sda_af = 0;
    /// The 7-bit own address (0x08..0x77).
    uint8_t address = 0;
    /// The unit's APB clock: CR2.FREQ in MHz, 4..50 for Fast mode (RM0383
    /// §18.3.2, §18.6.2).
    uint32_t pclk_hz = 0;
    /// Two TX buffers of one capacity (the longest reply) and two RX buffers
    /// of one capacity (the longest request), each at most 65535 bytes,
    /// owned by the caller for the driver's life.
    std::array<std::span<uint8_t>, 2> tx;
    std::array<std::span<uint8_t>, 2> rx;
    NowFn now_us = nullptr;
    RequestFn on_request = nullptr;
    void *ctx = nullptr;
};

/// A received request, valid until releaseRequest().
struct Request {
    std::span<const uint8_t> data;
    int64_t first_byte_us = 0; ///< the first request byte's interrupt
    bool have_first_byte = false;
    int64_t match_us = 0;      ///< the read-address match
};

/// Errors, the H723 drivers' errno-like numbers.
inline constexpr int kErrInvalidArg = -22;
inline constexpr int kErrBusy = -16;

/// Both interrupts at the highest FreeRTOS-callable priority
/// (configMAX_SYSCALL_INTERRUPT_PRIORITY 5, as TIM5, USB and the SPI
/// slave's NSS), the same so neither preempts the other.
inline constexpr uint8_t kIrqPriority = 5;
/// aux_controller/D-19: a bus BUSY with no byte progress, or SCL low, this long is
/// released (the S3 aux's `kReleaseUs`).
inline constexpr int64_t kReleaseUs = 20000;
/// The digital noise filter (FLTR.DNF): spikes up to 3 APB1 clocks (62.5 ns
/// at 48 MHz) on top of the analog filter; RM0383 Table 68 allows up to 15
/// in Fast mode at 40-50 MHz.
inline constexpr uint8_t kDigitalFilter = 3;

/// The driver's counters, in the order the aux's `aux driver:` line prints
/// them (README "Counters").
enum class Counter : uint8_t {
    Requests,
    Partial,
    RxOverflow,
    RxOverrun,
    BusRelease,
    Berr,
    Arlo,
    Ovr,
    Resets,
    Count
};
inline constexpr std::array<const char *, static_cast<size_t>(Counter::Count)> kCounterNames{
    "requests", "partial", "rx_overflow", "rx_overrun", "bus_release", "berr", "arlo", "ovr", "resets"};

class Slave {
public:
    Slave() = default;
    Slave(const Slave &) = delete;
    Slave &operator=(const Slave &) = delete;

    /// Clocks, pins (open-drain AF, no pull), the unit's reset and the
    /// interrupts. The unit stays off (no address acknowledged) until the
    /// first commitReply(). Returns 0, kErrInvalidArg (bad unit, pins,
    /// address, clock or buffers) or kErrBusy (open).
    int open(const Config &config);

    // --- Task side ---

    /// The TX buffer to write the next reply into (its full capacity; the
    /// caller zero-fills past the reply, `fillTx()`), or an empty span when
    /// one is already being written.
    std::span<uint8_t> beginReply();
    /// The buffer from beginReply() holds a reply of `reply_bytes`. The next
    /// read-address match sends the newest committed reply from its first
    /// byte: the buffer, then zeros. The first commit turns the unit on.
    void commitReply(size_t reply_bytes);
    /// The oldest received request not taken yet.
    bool takeRequest(Request &out);
    void releaseRequest();
    /// aux_controller/D-19, at every link-task wake: BUSY with no byte progress, or SCL
    /// low, for kReleaseUs resets the unit (which lets go of SDA) and counts
    /// `bus_release`. Returns true when it released.
    bool checkBus(int64_t now_us);

    // --- Interrupts (the target's vector handlers) ---

    /// The event and the error interrupt share one handler: it reads SR1
    /// once and clears what it found (ADDR always with SR2, as RM0383
    /// §18.3.2 asks), so no SR1 read with ADDR set is left without its SR2
    /// read.
    void onEventInterrupt() { serviceInterrupt(); }
    void onErrorInterrupt() { serviceInterrupt(); }

    const std::atomic<uint32_t> &counter(Counter c) const { return m_counters[static_cast<size_t>(c)]; }
    bool enabled() const { return m_enabled; }
    const SlaveBuffers &buffers() const { return m_buffers; }

private:
    void serviceInterrupt();
    void onAddress(bool transmit, int64_t now);
    void onRxByte(uint8_t byte, int64_t now);
    uint8_t nextTxByte();
    /// The end of a transfer addressed to the unit: a read that sent fewer
    /// bytes than the reply counts `partial`; then the reset and re-arm.
    /// `dr_full`: the last byte written to DR never left (no TxE).
    void endTransfer(bool dr_full);
    /// CR1.SWRST pulse and the whole configuration again (it resets every
    /// register); the next read-address match picks the newest reply.
    void resetUnit();
    void configure();

    Config m_cfg;
    bool m_open = false;
    bool m_enabled = false;

    // Interrupt state (the task touches it only with interrupts masked).
    bool m_addressed = false; ///< a transfer to the unit is under way
    bool m_sending = false;   ///< in its read phase
    uint8_t m_tx_sel = kNoBuffer;
    uint32_t m_tx_pos = 0;    ///< bytes written to DR in this read phase
    uint32_t m_rx_n = 0;      ///< request bytes in the RX buffer in flight
    std::array<int64_t, 2> m_first_us{};
    std::array<bool, 2> m_first_ok{};
    std::atomic<uint32_t> m_progress{0}; ///< every interrupt event, for checkBus()

    // Task only.
    uint8_t m_writing = kNoBuffer;
    uint8_t m_taken = kNoBuffer;
    uint32_t m_seen_progress = 0;
    int64_t m_quiet_since = 0;
    bool m_watching = false; ///< the last check found the bus held with nothing moving

    SlaveBuffers m_buffers;
    void count(Counter c) { m_counters[static_cast<size_t>(c)].fetch_add(1, std::memory_order_relaxed); }
    std::array<std::atomic<uint32_t>, static_cast<size_t>(Counter::Count)> m_counters{};
};

} // namespace stm32_i2c_slave
