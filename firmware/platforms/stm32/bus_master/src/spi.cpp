// bus_master::SpiMaster on the STM32 H7 SPI DMA driver (stm32_spi). The DMA
// buffers come from a static pool in .dma_bss (D-46), sized for two open
// masters of four slots; the slot records are the only heap use.

#include "bus_master/spi.hpp"

#include <algorithm>
#include <array>
#include <new>

#include "bus_master/gpio.hpp"
#include "bus_master/spi_transfer.hpp"
#include "drivelink/protocol/aux_link/transfer.hpp"
#include "errors.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_spi/master.hpp"

namespace bus_master {
namespace {

namespace hc = drivelink::hwcaps;

/// Two masters open at once: the H723's free SPI units (SPI2..SPI5) are four,
/// but the pool holds what two buses use.
constexpr size_t kMasters = 2;
/// The largest exchange, in whole 32-byte lines.
constexpr size_t kBufferBytes = (drivelink::protocol::aux_link::kMaxTransferBytes + 31U) / 32U * 32U;
static_assert(SpiMaster::kSlots == stm32_spi::kMaxSlots);

struct Buffers {
    std::array<uint8_t, kBufferBytes> tx;
    std::array<uint8_t, kBufferBytes> rx;
};

DRIVELINK_DMA_BUFFER std::array<std::array<Buffers, SpiMaster::kSlots>, kMasters> g_pool;

struct Unit {
    stm32_spi::Master driver;
    bool used = false; ///< setup and teardown are serialized by the core's configuration owner
    std::array<uint8_t, 3> pins{}; ///< SCLK, MOSI, MISO
};

std::array<Unit, kMasters> g_units;

/// How long teardown waits for a transfer still in the hardware: a full
/// exchange at the slowest SCK (/256 of 80 MHz) is about 7 ms.
constexpr uint32_t kDrainMs = 20;

} // namespace

struct SpiMaster::Slot {};

constinit const size_t SpiMaster::kHeapBytes = kSlots * (sizeof(Slot) + 16U);

SpiMaster::SpiMaster() = default;
SpiMaster::~SpiMaster() { (void)close(); }

core_os::Err SpiMaster::open(uint8_t unit, uint8_t sclk, uint8_t mosi, uint8_t miso, size_t slots, uint32_t hz)
{
    if (m_host >= 0) {
        return stm32_bus::kErrBusy;
    }
    // The unit is the SPI peripheral number (hwcaps). SPI6 has no table
    // entry (BDMA, D-164), so it is refused here and by the checker.
    if (slots > kSlots || stm32_spi::findUnit(unit) == nullptr) {
        return stm32_bus::kErrInvalidArg;
    }
    uint8_t sclk_af = 0;
    uint8_t mosi_af = 0;
    uint8_t miso_af = 0;
    if (!stm32_module_adapters::findAltFunction(sclk, hc::PinFunction::SpiSclk, hc::PeripheralKind::Spi, unit, sclk_af) ||
        !stm32_module_adapters::findAltFunction(mosi, hc::PinFunction::SpiMosi, hc::PeripheralKind::Spi, unit, mosi_af) ||
        !stm32_module_adapters::findAltFunction(miso, hc::PinFunction::SpiMiso, hc::PeripheralKind::Spi, unit, miso_af)) {
        return stm32_bus::kErrInvalidArg;
    }
    const auto free = std::find_if(g_units.begin(), g_units.end(), [](const Unit &u) { return !u.used; });
    if (free == g_units.end()) {
        return stm32_bus::kErrNoMem;
    }
    const int32_t err = free->driver.open(unit, hz);
    if (err != stm32_spi::kOk) {
        return err; // kErrBusy: the unit is taken
    }
    free->used = true;
    free->pins = {sclk, mosi, miso};
    using stm32_gpio::Drive;
    using stm32_gpio::Pull;
    using stm32_gpio::Speed;
    stm32_gpio::setAlternate(stm32_gpio::fromCode(sclk), sclk_af, Pull::None, Drive::PushPull, Speed::High);
    stm32_gpio::setAlternate(stm32_gpio::fromCode(mosi), mosi_af, Pull::None, Drive::PushPull, Speed::High);
    stm32_gpio::setAlternate(stm32_gpio::fromCode(miso), miso_af, Pull::None, Drive::PushPull, Speed::High);
    m_host = static_cast<int>(free - g_units.begin());
    m_clock_hz = hz;
    m_actual_hz = free->driver.actualHz();
    return core_os::kOk;
}

core_os::Err SpiMaster::add(size_t index, uint8_t pin, uint8_t mode)
{
    if (m_host < 0 || index >= kSlots || m_slots[index] || !validOutputPin(pin)) {
        return stm32_bus::kErrInvalidArg;
    }
    auto *slot = new (std::nothrow) Slot{};
    if (slot == nullptr) {
        return stm32_bus::kErrNoMem;
    }
    m_slots[index].reset(slot);
    Buffers &buffers = g_pool[static_cast<size_t>(m_host)][index];
    const int32_t err = g_units[static_cast<size_t>(m_host)].driver.addSlot(
        index, pin, mode, buffers.tx.data(), buffers.rx.data(), kBufferBytes);
    if (err != stm32_spi::kOk) {
        m_slots[index].reset();
    }
    return err;
}

bool SpiMaster::releaseSlot(size_t index)
{
    stm32_spi::Master &driver = g_units[static_cast<size_t>(m_host)].driver;
    const auto drain = [&driver] { return driver.drain(kDrainMs); };
    const auto remove = [&driver, index] { return driver.removeSlot(index); };
    return retireSpiDevice(m_slots[index], driver.slotBusy(index), drain, remove);
}

unsigned SpiMaster::close()
{
    if (m_host < 0) {
        return 0;
    }
    unsigned errors = 0;
    for (size_t i = 0; i < m_slots.size(); ++i) {
        if (m_slots[i] && !releaseSlot(i)) {
            ++errors;
        }
    }
    Unit &unit = g_units[static_cast<size_t>(m_host)];
    // A slot the DMA still owns keeps the unit and its buffers until reset.
    if (errors == 0U) {
        if (unit.driver.close() == stm32_spi::kOk) {
            for (const uint8_t pin : unit.pins) {
                stm32_gpio::setAnalog(stm32_gpio::fromCode(pin));
            }
            unit.used = false;
        } else {
            ++errors;
        }
    }
    m_host = -1;
    m_actual_hz = 0;
    for (auto &slot : m_slots) {
        slot.reset();
    }
    return errors;
}

bool SpiMaster::queue(size_t index, std::span<const uint8_t> tx, core_os::Err &error)
{
    if (m_host < 0 || index >= kSlots || !m_slots[index] || tx.empty() || tx.size() > kBufferBytes) {
        error = stm32_bus::kErrInvalidArg;
        return false;
    }
    stm32_spi::Master &driver = g_units[static_cast<size_t>(m_host)].driver;
    error = core_os::kOk;
    if (driver.slotBusy(index)) {
        return false; // its buffers still belong to the DMA
    }
    std::copy(tx.begin(), tx.end(), driver.txBuffer(index));
    int32_t err = stm32_spi::kOk;
    const bool queued = driver.queue(index, tx.size(), err);
    error = err;
    return queued;
}

SpiCompletion SpiMaster::poll(size_t index)
{
    if (m_host < 0 || index >= kSlots || !m_slots[index]) {
        return {false, stm32_bus::kErrInvalidArg, {}, {}};
    }
    const stm32_spi::Completion done = g_units[static_cast<size_t>(m_host)].driver.poll(index);
    if (done.pending) {
        return {};
    }
    if (done.error != stm32_spi::kOk) {
        // The slot is free again; the exchange carries no reply.
        return {false, done.error, {}, {}};
    }
    return {false, core_os::kOk, {done.rx, done.len},
            done.has_start ? std::optional<int64_t>{done.start_us} : std::nullopt};
}

} // namespace bus_master
