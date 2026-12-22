#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

/// STM32 SPI (H7 IP) DMA master with software chip selects (multi_controller/D-164). One
/// `Master` owns one unit and its fixed pair of DMA streams.
///
/// Up to `kMaxSlots` slots share the unit, each with its own chip-select
/// GPIO, SPI mode and DMA buffers (which must lie in `.dma_bss`, multi_controller/D-46).
/// `queue()` puts a slot on the unit's FIFO and returns at once; the EOT
/// interrupt (priority 6) ends a transfer and starts the next queued slot.
/// `poll()` reads a slot's state. Neither waits nor allocates.
///
/// A transfer, from the task (queue on an idle unit) or the EOT interrupt:
/// - CFG1, CFG2 and TSIZE are written with SPE cleared; the RX stream, then
///   RXDMAEN, the TX stream, then TXDMAEN (RM0468's DMA order);
/// - the chip select goes low, `start_us` is read, one SCK period passes,
///   then SPE and CSTART;
/// - at EOT: the interrupt enables are cleared first (ES0491 §2.21.3), the
///   RX stream's count must be 0, one SCK period passes (ES0491 §2.21.5),
///   then SPE is cleared (the unit is off between transfers, ES0491 §2.21.1)
///   and the chip select goes high.
/// A DMA transfer error ends the slot with `kErrIo`.
namespace stm32_spi {

inline constexpr int32_t kOk = 0;
inline constexpr int32_t kErrIo = -5;           ///< a DMA transfer error
inline constexpr int32_t kErrBusy = -16;        ///< the unit is taken, or a transfer is in the hardware
inline constexpr int32_t kErrInvalidArg = -22;  ///< no such unit, no clock, bad slot, pin, mode or buffer

inline constexpr uint8_t kIrqPriority = 6;
inline constexpr size_t kMaxSlots = 4;

enum class Bus : uint8_t { Apb1, Apb2 };
enum class KernelClock : uint8_t { Spi123, Spi45 };

/// One DMA stream of a unit, with its DMAMUX1 channel (DMA1 stream n is
/// channel n, DMA2 stream n is channel 8 + n).
struct DmaLink {
    uintptr_t stream = 0;      ///< DMA_Stream_TypeDef
    uintptr_t mux_channel = 0; ///< DMAMUX_Channel_TypeDef
    uint8_t index = 0;         ///< stream number 0..7
    uint8_t request = 0;       ///< DMAMUX1 request id (RM0468 Table "DMAMUX1 ...")
    int16_t irq = 0;
};

struct UnitInfo {
    uint8_t unit = 0;          ///< SPIn
    uintptr_t base = 0;        ///< SPI_TypeDef
    Bus bus = Bus::Apb1;       ///< APB1LENR/APB1LRSTR or APB2ENR/APB2RSTR
    uint8_t enable_bit = 0;
    KernelClock clock = KernelClock::Spi123;
    int16_t irq = 0;
    uintptr_t dma = 0;         ///< DMA_TypeDef
    uint8_t dma_controller = 1; ///< DMA1 or DMA2 (RCC AHB1ENR bit controller - 1)
    DmaLink rx;
    DmaLink tx;
};

/// The MCU line's units (`src/spi_units_h72x.cpp`: SPI1-5; SPI6 is on the
/// BDMA and isn't listed, so it is refused).
std::span<const UnitInfo> units() noexcept;
const UnitInfo *findUnit(uint8_t unit) noexcept;

/// The kernel clocks the target selected (SPI1/2/3 and SPI4/5).
void setClocks(uint32_t spi123_hz, uint32_t spi45_hz) noexcept;
uint32_t clockHz(const UnitInfo &unit) noexcept;

/// A slot's state as `poll()` reports it.
struct Completion {
    bool pending = true;       ///< queued or in the hardware, or nothing queued
    int32_t error = kOk;
    const uint8_t *rx = nullptr;
    size_t len = 0;
    bool has_start = false;
    int64_t start_us = 0;      ///< read when the chip select went low
};

class Master {
public:
    Master() = default;
    ~Master() { (void)close(); }
    Master(const Master &) = delete;
    Master &operator=(const Master &) = delete;

    /// Claim SPI`unit` and its DMA streams, at the fastest SCK not above
    /// `max_hz`. kErrBusy if another master holds it; kErrInvalidArg for an
    /// unknown unit (SPI6 included), no kernel clock or an unreachable rate.
    int32_t open(uint8_t unit, uint32_t max_hz) noexcept;
    /// Release the unit and return its remaining CS pins to high impedance.
    /// A transfer still in the hardware returns kErrBusy.
    int32_t close() noexcept;
    bool isOpen() const noexcept { return m_info != nullptr; }
    uint32_t actualHz() const noexcept { return m_hz; }

    /// Slot `index` on chip select `cs_pin` (a stm32_gpio pin code, set as a
    /// push-pull output, high), SPI `mode` 0..3, with `capacity`-byte DMA
    /// buffers in `.dma_bss`.
    int32_t addSlot(size_t index, uint8_t cs_pin, uint8_t mode, uint8_t *tx, uint8_t *rx, size_t capacity) noexcept;
    /// Remove an idle or queued slot and return its CS pin to high impedance.
    /// An active slot stays owned by the hardware.
    bool removeSlot(size_t index) noexcept;

    /// The slot's TX buffer, for the caller to fill before `queue()`.
    uint8_t *txBuffer(size_t index) noexcept;

    /// Queue `len` bytes from the slot's TX buffer. False with `error` kOk
    /// when the slot is still queued or in the hardware; false with an error
    /// for a bad slot, length or rate. This transfer's SCK is the fastest not
    /// above `max_hz`, or the unit's own for 0.
    bool queue(size_t index, size_t len, int32_t &error, uint32_t max_hz = 0) noexcept;
    /// Done once: a finished slot reports its RX bytes and `start_us` and
    /// goes back to idle. RX stays valid until the slot is queued again.
    Completion poll(size_t index) noexcept;

    /// True while any slot is queued or in the hardware.
    bool busy() const noexcept;
    /// True while slot `index` is queued or in the hardware: its buffers
    /// belong to the DMA until it finishes.
    bool slotBusy(size_t index) const noexcept;
    /// Wait for the unit to go idle, checking the elapsed deadline once per tick.
    bool drain(uint32_t timeout_ms) noexcept;

    uint32_t dmaErrors() const noexcept; ///< DMA errors since the last successful open

    /// Interrupt entry points (from `spiIrq()` and `dmaIrq()`).
    void onSpi() noexcept;
    void onDma() noexcept;

private:
    enum class State : uint8_t { Unused, Idle, Queued, Active, Done, Failed };

    struct Slot {
        uint8_t *tx = nullptr;
        uint8_t *rx = nullptr;
        size_t capacity = 0;
        size_t len = 0;
        int64_t start_us = 0;
        uint8_t cs_pin = 0;
        uint8_t mode = 0;
        uint8_t mbr = 0;   ///< the queued transfer's divider
        uint32_t hz = 0;   ///< and its SCK
        volatile State state = State::Unused;
    };

    void startNext() noexcept;
    void startSlot(size_t index) noexcept;
    void endActive(int32_t result) noexcept;
    void stopStreams() noexcept;

    const UnitInfo *m_info = nullptr;
    uint32_t m_hz = 0;
    uint8_t m_mbr = 0;
    Slot m_slots[kMaxSlots]{};
    uint8_t m_fifo[kMaxSlots]{};
    uint8_t m_fifo_head = 0;
    volatile uint8_t m_fifo_count = 0;
    volatile int8_t m_active = -1;
    uint32_t m_dma_errors = 0;
};

/// Interrupt dispatch: the SPI unit's IRQ, and a DMA stream's IRQ by its
/// controller (1 or 2) and stream number.
void spiIrq(uint8_t unit) noexcept;
void dmaIrq(uint8_t dma, uint8_t stream) noexcept;

/// What the driver needs from the platform (`src/os_stm32.cpp` on the
/// target; the tests supply their own).
namespace os {
int64_t nowUs() noexcept;
/// Busy-wait at least one period of `sck_hz` (safe in an interrupt).
void waitSckPeriod(uint32_t sck_hz) noexcept;
/// True when [p, p + len) lies in `.dma_bss` (multi_controller/D-46).
bool inDmaRegion(const void *p, size_t len) noexcept;
void sleepTick() noexcept;
} // namespace os

} // namespace stm32_spi
