// vdev's bus_master::SpiMaster: SPI units of the chosen board with a simulated aux on each chip
// select. The rules are listed with their sources in model_rules.hpp.
//
// A transfer takes its bytes' time at the real clock, after those that were queued before it on the unit. Nothing
// runs in between: the bus's loop calls in at least once per tick, and what is due then happens with the time it
// was due at.
#include "spi_master_sim.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

#include "boards/blackpill.hpp"
#include "boards/devkit.hpp"
#include "board_models.hpp"
#include "bus_master/spi.hpp"
#include "core_os/clock.hpp"
#include "drivelink/protocol/aux_link/transfer.hpp"
#include "sim_aux.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_spi/spi_math.hpp"
#include "target_config.hpp"

namespace {
namespace hw = drivelink::hwcaps;
using drivelink::protocol::aux_link::kMaxTransferBytes;
using mod_bus::sim::SimNode;
using vdev::models::errors;
using vdev::models::Family;
using vdev::models::family;
using vdev::spi::kMaxUnits;
using vdev::spi::kSlots;

constexpr uint32_t kEspMaxHz = 80'000'000; // spi_bus_add_device()'s limit, and the APB clock
constexpr size_t kStm32OpenBuses = 2;      // stm32/bus_master/src/spi.cpp's pool of DMA buffers
constexpr uint8_t kAuxMode = 0;            // both aux boards listen in SPI mode 0

/// ESP-IDF's rate for `hz` in whole kHz (spi_ll_master_cal_clock(), v5.5.2): of 80 MHz / (pre * n), the nearest,
/// which can be above `hz`.
uint32_t espActualHz(uint32_t hz)
{
    if (hz > kEspMaxHz / 4U * 3U) { return kEspMaxHz; }
    uint32_t best = 0;
    uint32_t best_error = UINT32_MAX;
    for (uint32_t n = 2; n <= 64U; ++n) {
        const uint32_t pre = std::clamp((kEspMaxHz / n + hz / 2U) / hz, 1U, 16U);
        const uint32_t rate = kEspMaxHz / (pre * n);
        const uint32_t error = rate > hz ? rate - hz : hz - rate;
        if (error <= best_error) {
            best_error = error;
            best = rate;
        }
    }
    return best / 1000U * 1000U;
}

/// The rate that the driver of `unit` makes of `hz`; 0 when it can't.
uint32_t actualHz(int unit, uint32_t hz)
{
    if (family() == Family::Esp32s3) { return hz == 0U || hz > kEspMaxHz ? 0U : espActualHz(hz); }
    const auto &clocks = target_stm32h723::kClockSummary;
    return stm32_spi::spiDivider(unit <= 3 ? clocks.spi123_hz : clocks.spi45_hz, hz).hz;
}

/// The aux board that answers a main of this family, as `slot`'s node.
drivelink::aux_common::Board auxBoard(uint8_t slot)
{
    drivelink::aux_common::Board board = family() == Family::Stm32h723 ? aux_f411::blackpill::blackpillSpi().board
                                                                       : aux_s3::devkit::devkitSpi().board;
    board.node_id_base = slot; // the link expects the chip select's number; a real aux gets it as a build setting
    return board;
}

bool existingUnit(uint8_t unit)
{
    return unit < kMaxUnits && vdev::models::hasUnit(hw::PeripheralKind::Spi, hw::PinFunction::SpiSclk, unit);
}

bool validPins(uint8_t unit, uint8_t sclk, uint8_t mosi, uint8_t miso)
{
    using vdev::models::inputPin;
    using vdev::models::outputPin;
    if (family() == Family::Esp32s3) { return outputPin(sclk) && outputPin(mosi) && inputPin(miso); }
    std::array<stm32_module_adapters::AltPin, 3> pins{{{.code = sclk, .fn = hw::PinFunction::SpiSclk},
                                                       {.code = mosi, .fn = hw::PinFunction::SpiMosi},
                                                       {.code = miso, .fn = hw::PinFunction::SpiMiso}}};
    return stm32_module_adapters::findAltFunctions(hw::PeripheralKind::Spi, unit, pins);
}

/// How many chip selects a unit has for bus.spi, 0 for a unit that the board doesn't have.
size_t chipSelects(uint8_t unit)
{
    if (!existingUnit(unit)) { return 0U; }
    if (family() == Family::Stm32h723) { return kSlots; }
    const hw::PeripheralPool *pool = hw::findPool(*vdev::models::board().mcu, hw::PeripheralKind::Spi);
    const size_t i = pool != nullptr ? size_t{unit} - pool->first_unit : 0U;
    return pool != nullptr && i < pool->unit_cs_limits.size() ? pool->unit_cs_limits[i] : 0U;
}

/// What other threads reach: which units are open, and the auxes on them.
struct UnitState {
    bool open = false;
    std::array<SimNode *, kSlots> auxes{};
};
std::mutex g_mutex; // guards g_units; no loop takes it
std::array<UnitState, kMaxUnits> g_units{};
std::array<std::array<std::atomic<bool>, kSlots>, kMaxUnits> g_unplugged{};

/// The aux on a chip select, if one is there and runs. Under the lock.
SimNode *runningAux(uint8_t unit, uint8_t slot)
{
    SimNode *aux = unit < kMaxUnits && slot < kSlots ? g_units[unit].auxes[slot] : nullptr;
    return aux != nullptr && aux->present.load() ? aux : nullptr;
}

} // namespace

namespace vdev::spi {

bool plugAux(unsigned unit, unsigned slot, bool plugged)
{
    if (unit >= kMaxUnits || slot >= std::min<size_t>(kSlots, chipSelects(static_cast<uint8_t>(unit)))) { return false; }
    g_unplugged[unit][slot].store(!plugged);
    return true;
}

void plugEveryAux(bool plugged)
{
    for (unsigned unit = 0; unit < kMaxUnits; ++unit) {
        for (unsigned slot = 0; slot < kSlots; ++slot) { (void)plugAux(unit, slot, plugged); }
    }
}

bool simChannel(uint8_t unit, uint8_t slot, uint8_t channel, mod_bus::sim::SimChannelState &state)
{
    const std::lock_guard lock(g_mutex);
    const SimNode *aux = runningAux(unit, slot);
    return aux != nullptr && aux->hal.state(channel, state);
}

bool setSimEncoder(uint8_t unit, uint8_t slot, uint8_t channel, int32_t count)
{
    const std::lock_guard lock(g_mutex);
    SimNode *aux = runningAux(unit, slot);
    return aux != nullptr && aux->hal.setCount(channel, count);
}

} // namespace vdev::spi

namespace bus_master {

struct SpiMaster::Slot {
    enum class State : uint8_t { Idle, Queued, Sent };

    Slot(uint8_t slot, uint8_t pin, uint8_t mode)
        : aux(auxBoard(slot), family() == Family::Stm32h723 ? "f411_spi" : "s3_spi", false), cs_pin(pin),
          listens(mode == kAuxMode)
    {
    }

    SimNode aux;
    uint8_t cs_pin;
    bool listens; ///< the aux understands the bus's SPI mode
    State state = State::Idle;
    size_t length = 0;
    int64_t start_us = 0; ///< the chip select goes low
    int64_t end_us = 0;
    std::array<uint8_t, kMaxTransferBytes> tx{};
    std::array<uint8_t, kMaxTransferBytes> rx{};

    /// Plugs the aux in or out, as the scenario says.
    void follow(bool plugged, int64_t now)
    {
        if (plugged == aux.powered) { return; }
        aux.powered = plugged;
        if (plugged) {
            aux.boot(false, now, true);
        } else {
            aux.stop();
        }
    }
    /// The queued transfer, once its time has come.
    void exchange()
    {
        const auto reply = std::span(rx).first(length);
        if (!listens || !aux.exchange(std::span(tx).first(length), reply, start_us)) {
            std::ranges::fill(reply, uint8_t{0});
        }
        state = State::Sent;
    }
};

const size_t SpiMaster::kHeapBytes = kSlots * sizeof(Slot);

SpiMaster::SpiMaster() = default;
SpiMaster::~SpiMaster() { (void)close(); }

core_os::Err SpiMaster::open(uint8_t unit, uint8_t sclk, uint8_t mosi, uint8_t miso, size_t slots, uint32_t hz)
{
    const bool stm32 = family() == Family::Stm32h723;
    if (stm32 && m_host >= 0) { return errors().taken; }
    if (!existingUnit(unit) || slots > chipSelects(unit) || !validPins(unit, sclk, mosi, miso)) {
        return errors().invalid_arg;
    }
    const std::lock_guard lock(g_mutex);
    if (stm32) {
        // The driver looks for free buffers first, then at the clock, then at the unit.
        if (std::ranges::count_if(g_units, &UnitState::open) >= static_cast<std::ptrdiff_t>(kStm32OpenBuses)) {
            return errors().no_memory;
        }
        if (::actualHz(unit, hz) == 0U) { return errors().invalid_arg; }
    }
    if (std::exchange(g_units[unit].open, true)) { return errors().taken; }
    m_host = unit;
    m_clock_hz = hz;
    m_actual_hz = stm32 ? ::actualHz(unit, hz) : 0U; // the S3 knows it once a chip select is there
    return core_os::kOk;
}

core_os::Err SpiMaster::add(size_t index, uint8_t pin, uint8_t mode)
{
    if (m_host < 0 || index >= kSlots || !vdev::models::outputPin(pin) || mode > 3U || ::actualHz(m_host, m_clock_hz) == 0U ||
        m_slots[index]) {
        return errors().invalid_arg;
    }
    if (family() == Family::Stm32h723 &&
        std::ranges::any_of(m_slots, [pin](const auto &slot) { return slot && slot->cs_pin == pin; })) {
        return errors().taken;
    }
    m_actual_hz = ::actualHz(m_host, m_clock_hz);
    auto slot = std::make_unique<Slot>(static_cast<uint8_t>(index), pin, mode);
    slot->follow(!g_unplugged[static_cast<size_t>(m_host)][index].load(), core_os::nowUs());
    const std::lock_guard lock(g_mutex);
    g_units[static_cast<size_t>(m_host)].auxes[index] = &slot->aux;
    m_slots[index] = std::move(slot);
    return core_os::kOk;
}

unsigned SpiMaster::close()
{
    if (m_host < 0) { return 0; }
    {
        const std::lock_guard lock(g_mutex);
        g_units[static_cast<size_t>(m_host)] = {};
    }
    for (auto &slot : m_slots) { slot.reset(); }
    m_host = -1;
    m_actual_hz = 0;
    return 0;
}

// The bus asks for this once per tick, which is when the auxes' own clocks go on as well.
uint32_t SpiMaster::dmaErrors() const
{
    const int64_t now = core_os::nowUs();
    for (size_t i = 0; i < m_slots.size(); ++i) {
        if (!m_slots[i]) { continue; }
        Slot &slot = *m_slots[i];
        if (slot.state == Slot::State::Queued && now >= slot.start_us) { slot.exchange(); }
        slot.follow(!g_unplugged[static_cast<size_t>(m_host)][i].load(), now);
        if (slot.aux.slave) { slot.aux.serviceTimers(*slot.aux.slave, mod_bus::sim::auxTime(now)); }
    }
    return 0;
}

bool SpiMaster::queue(size_t index, std::span<const uint8_t> tx, core_os::Err &error, uint32_t max_hz)
{
    if (m_host < 0 || index >= kSlots || !m_slots[index] || tx.empty() || tx.size() > kMaxTransferBytes) {
        error = errors().invalid_arg;
        return false;
    }
    error = core_os::kOk;
    const int64_t now = core_os::nowUs();
    Slot &slot = *m_slots[index];
    // The H723's driver takes the next transfer as soon as the last has ended, read or not.
    const bool ended = slot.state != Slot::State::Idle && now >= slot.end_us && family() == Family::Stm32h723;
    if (slot.state != Slot::State::Idle && !ended) { return false; }
    if (slot.state == Slot::State::Queued) { slot.exchange(); }
    const uint32_t hz = max_hz != 0U && max_hz < m_clock_hz ? ::actualHz(m_host, max_hz) : m_actual_hz;
    if (hz == 0U) {
        error = errors().invalid_arg;
        return false;
    }
    std::ranges::copy(tx, slot.tx.begin());
    slot.length = tx.size();
    slot.start_us = now;
    for (const auto &other : m_slots) { // one transfer at a time
        if (other && other->state != Slot::State::Idle) { slot.start_us = std::max(slot.start_us, other->end_us); }
    }
    slot.end_us = slot.start_us + static_cast<int64_t>((uint64_t{tx.size()} * 8'000'000U + hz - 1U) / hz);
    slot.state = Slot::State::Queued;
    if (slot.start_us == now) { slot.exchange(); }
    return true;
}

SpiCompletion SpiMaster::poll(size_t index)
{
    if (m_host < 0 || index >= kSlots || !m_slots[index]) { return {false, errors().invalid_arg, {}, {}}; }
    Slot &slot = *m_slots[index];
    if (slot.state == Slot::State::Idle || core_os::nowUs() < slot.end_us) { return {}; }
    if (slot.state == Slot::State::Queued) { slot.exchange(); }
    slot.state = Slot::State::Idle;
    return {false, core_os::kOk, std::span(slot.rx).first(slot.length), slot.start_us};
}

} // namespace bus_master
