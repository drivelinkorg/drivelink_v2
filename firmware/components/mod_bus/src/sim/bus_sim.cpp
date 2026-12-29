// bus.sim: a simulated aux bus (native builds only). Each attached node gets
// its own aux - aux_common's LinkSlave on a built-in ESP32-S3-like board -
// which answers exchanges as a real one would: replies prepared before the
// request arrives, SPI padding and zero filler, I2C concatenation, a missing
// I2C address not acknowledged. The aux has the F411's bootloader over a flash
// in RAM, so a firmware update runs its whole path (sim_aux_program.hpp), and
// its ROM bootloader, reached over the bus's BOOT0 and the node's NRST.

#include "bus_sim.hpp"

#include <algorithm>
#include <array>
#include <mutex>
#include <cstdio>
#include <memory>

#include "core/instance.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "drivelink/aux_common/board.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "mod_bus/bus.hpp"
#include "sim_aux.hpp"

namespace mod_bus::sim {
namespace {

namespace defs = drivelink::protocol::defs;
namespace d = defs::bus_sim;

/// The `transport` param's values.
enum class SimTransport : uint8_t { Spi = 1, I2c = 2 };

constexpr size_t kMaxNodes = 16;
constexpr uint8_t kI2cFirstNode = 0x08;
/// The simulated aux's delay from an exchange's start to its handling (and
/// its encoder sample).
constexpr uint32_t kProcDelayUs = 50;

class BusSim;

/// The running bus.sim instances in start order, for simChannel() and
/// setSimEncoder(), which other threads call (vdev's plant). The lock also
/// covers each instance's node table while attach, detach or the destructor
/// changes it; none of those runs in a loop tick, so the loop never takes it.
std::mutex s_sims_mutex;
constexpr size_t kMaxSims = 8;
std::array<BusSim *, kMaxSims> s_sims{};
size_t s_sim_count = 0;

class BusSim final : public core::Instance, public Bus, public RomAccess {
public:
    BusSim() = default;
    BusSim(const BusSim &) = delete;
    BusSim &operator=(const BusSim &) = delete;

    ~BusSim() override
    {
        const std::lock_guard<std::mutex> lock(s_sims_mutex);
        for (size_t i = 0; i < s_sim_count; ++i) {
            if (s_sims[i] == this) {
                std::copy(s_sims.begin() + static_cast<std::ptrdiff_t>(i + 1U),
                          s_sims.begin() + static_cast<std::ptrdiff_t>(s_sim_count),
                          s_sims.begin() + static_cast<std::ptrdiff_t>(i));
                s_sims[--s_sim_count] = nullptr;
                break;
            }
        }
        // Unlisted under the lock: no other thread reaches the nodes now.
    }

    bool start(core::InstanceContext &ctx) override
    {
        const bool bound = ctx.bindParam(d::kTransport, &m_transport) &&
                           ctx.bindParam(d::kPresentMask, &m_present_mask) &&
                           ctx.bindParam(d::kLossPermille, &m_loss_permille) &&
                           ctx.bindSignal(d::kExchanges, &m_exchanges) && ctx.bindSignal(d::kDropped, &m_dropped);
        if (!bound) {
            return false;
        }
        const std::lock_guard<std::mutex> lock(s_sims_mutex);
        if (s_sim_count < kMaxSims) {
            s_sims[s_sim_count++] = this;
        }
        return true;
    }

    void tick(const core::TickContext &t) override
    {
        // Apply present_mask: a cleared bit removes the aux, a set bit boots
        // a fresh one. Then the auxes' own timers (watchdog, reversals).
        for (size_t i = 0; i < kMaxNodes; ++i) {
            SimNode *node = m_nodes[i].get();
            if (node == nullptr) {
                continue;
            }
            const bool want = (m_present_mask & (1U << i)) != 0U;
            if (want != node->powered) {
                node->powered = want;
                node->stop();
                if (want && !node->nrst_low) {
                    node->boot(m_boot0, t.now_us, true);
                }
            }
            if (node->slave) {
                ac::LinkSlave &aux = *node->slave;
                node->serviceTimers(aux, auxTime(t.now_us));
                node->serviceFlash(aux, auxTime(t.now_us));
                if (node->program.resetRequested()) {
                    node->boot(m_boot0, t.now_us, false);
                }
            }
        }
    }

    void *queryInterface(uint32_t id) override { return id == kBusInterface ? static_cast<Bus *>(this) : nullptr; }

    // ---- Recovery: BOOT0 and every aux's ROM bootloader ----

    RomAccess *romAccess() override { return this; }
    bool boot0Wired() const override { return true; }
    const RomChip *simulatedChip() const override { return &kSimRomChip; }
    size_t romBlockBytes() const override { return 256; }

    core_os::Err setBoot0(bool high) override
    {
        m_boot0 = high;
        return core_os::kOk;
    }

    void resetLine(uint8_t node_id, bool held) override
    {
        SimNode *node = this->node(node_id);
        if (node == nullptr || node->nrst_low == held) {
            return;
        }
        node->nrst_low = held;
        node->stop();
        if (!held && node->powered) {
            node->boot(m_boot0, core_os::nowUs(), true);
        }
    }

    bool startRom(std::span<const uint8_t> tx, size_t rx_len) override
    {
        SimNode *node = this->node(claimant());
        const bool spi = framing() == Framing::Spi;
        if (!claimed() || node == nullptr || tx.size() > kMaxExchangeBytes || rx_len > kMaxExchangeBytes ||
            (spi ? tx.empty() || tx.size() != rx_len : tx.empty() == (rx_len == 0U))) {
            return false;
        }
        ++m_exchanges;
        const std::span rx = std::span(node->rx).first(rx_len);
        std::fill(rx.begin(), rx.end(), uint8_t{0});
        bool done = spi; // SPI clocks zeros when nobody is there
        if (node->in_rom) {
            SimStm32Rom &rom = node->program.rom();
            if (spi) {
                std::transform(tx.begin(), tx.end(), rx.begin(), [&rom](uint8_t b) { return rom.clock(b); });
            } else {
                done = tx.empty() ? rom.read(rx) : rom.write(tx);
            }
        }
        node->rx_len = done ? rx_len : 0U;
        node->status = done ? ExchangeStatus::Done : ExchangeStatus::Failed;
        return true;
    }

    Exchange pollRom() override { return poll(claimant()); }

    // ---- Bus ----

    const hw::Board *simulatedBoard() const override
    {
        return &simHardware(transportOf(framing()));
    }

    Framing framing() const override { return m_transport == SimTransport::I2c ? Framing::I2c : Framing::Spi; }

    uint32_t clockHz() const override { return framing() == Framing::I2c ? 400'000U : 10'000'000U; }

    bool attach(uint8_t node_id) override
    {
        const int index = indexOf(node_id);
        if (index < 0 || m_nodes[static_cast<size_t>(index)]) {
            return false;
        }
        const core_os::FirmwareVersion version = core_os::firmwareVersion();
        std::array<char, 24> text{};
        std::snprintf(text.data(), text.size(), "%u.%u.%u", unsigned{version.major}, unsigned{version.minor},
                      unsigned{version.patch});
        auto node = std::make_unique<SimNode>(transportOf(framing()), node_id, text.data());
        if (ac::checkBoard(node->board) != ac::BoardError::None) {
            return false;
        }
        if ((m_present_mask & (1U << index)) != 0U) {
            node->powered = true;
            node->boot(m_boot0, core_os::nowUs(), true);
        }
        const std::lock_guard<std::mutex> lock(s_sims_mutex);
        m_nodes[static_cast<size_t>(index)] = std::move(node);
        return true;
    }

    void detach(uint8_t node_id) override
    {
        const int index = indexOf(node_id);
        if (index >= 0) {
            const std::lock_guard<std::mutex> lock(s_sims_mutex);
            m_nodes[static_cast<size_t>(index)].reset();
        }
    }

    bool start(uint8_t node_id, std::span<const uint8_t> tx, size_t rx_len) override
    {
        const int index = indexOf(node_id);
        if (index < 0 || !m_nodes[static_cast<size_t>(index)] || tx.empty() || tx.size() > kMaxExchangeBytes ||
            rx_len > kMaxExchangeBytes) {
            return false;
        }
        SimNode &node = *m_nodes[static_cast<size_t>(index)];
        const bool spi = framing() == Framing::Spi;
        const int64_t now = core_os::nowUs();
        ++m_exchanges;
        node.start_us = now;
        node.rx_len = rx_len;

        m_loss_acc += m_loss_permille;
        const bool dropped = m_loss_acc >= 1000U;
        if (dropped) {
            m_loss_acc -= 1000U;
            ++m_dropped;
        }
        if (dropped || !node.slave) {
            // Nobody answers: SPI clocks zeros; an I2C address is not acknowledged.
            std::fill_n(node.rx.begin(), rx_len, uint8_t{0});
            node.status = spi ? ExchangeStatus::Done : ExchangeStatus::Failed;
            if (!spi) {
                node.rx_len = 0;
            }
            return true;
        }

        ac::LinkSlave &slave = *node.slave;
        const ac::TimeUs start = auxTime(now);
        node.serviceTimers(slave, start);
        // The reply was prepared before this exchange: read it first. Past the
        // prepared bytes SPI clocks zeros and I2C reads filler.
        const ac::PreparedReply prepared = slave.preparedReply();
        const size_t n = std::min(prepared.tx.size(), rx_len);
        std::copy_n(prepared.tx.begin(), n, node.rx.begin());
        std::fill(node.rx.begin() + static_cast<std::ptrdiff_t>(n),
                  node.rx.begin() + static_cast<std::ptrdiff_t>(rx_len), spi ? uint8_t{0} : uint8_t{0xFF});
        const size_t received = std::min(tx.size(), prepared.rx_capacity);
        slave.onTransfer(tx.first(received), start, true, start + kProcDelayUs);
        node.serviced_us = start + kProcDelayUs;
        node.status = ExchangeStatus::Done;
        return true;
    }

    Exchange poll(uint8_t node_id) override
    {
        Exchange e;
        const int index = indexOf(node_id);
        if (index < 0 || !m_nodes[static_cast<size_t>(index)]) {
            return e;
        }
        const SimNode &node = *m_nodes[static_cast<size_t>(index)];
        e.status = node.status;
        e.start_us = node.start_us;
        e.have_start = node.status != ExchangeStatus::Idle;
        if (node.status == ExchangeStatus::Done) {
            e.rx = {node.rx.data(), node.rx_len};
        }
        return e;
    }

    uint32_t exchangeTimeUs(size_t tx_bytes, size_t rx_bytes) const override
    {
        // As the real buses estimate it (README.md "Loop budget"): SPI at 10 MHz,
        // full duplex, about 26 µs of driver cost; I2C at 400 kHz, nine bits
        // a byte plus the addresses and starts, 33 µs before the first bit.
        if (framing() == Framing::Spi) {
            const size_t bytes = std::max(tx_bytes, rx_bytes);
            return static_cast<uint32_t>(26U + (bytes * 8U + 9U) / 10U);
        }
        const size_t bits = (tx_bytes + rx_bytes + 2U) * 9U + 3U;
        return static_cast<uint32_t>(33U + (bits * 5U + 1U) / 2U);
    }

    // ---- For tests and vdev (under s_sims_mutex) ----

    SimNode *node(uint8_t node_id)
    {
        const int index = indexOf(node_id);
        return index >= 0 ? m_nodes[static_cast<size_t>(index)].get() : nullptr;
    }

private:
    int indexOf(uint8_t node_id) const
    {
        const uint8_t first = framing() == Framing::I2c ? kI2cFirstNode : uint8_t{0};
        if (node_id < first || node_id >= first + kMaxNodes) {
            return -1;
        }
        return node_id - first;
    }

    SimTransport m_transport = SimTransport::Spi;
    uint16_t m_present_mask = 0xFFFF;
    uint16_t m_loss_permille = 0;
    uint32_t m_exchanges = 0;
    uint32_t m_dropped = 0;
    uint32_t m_loss_acc = 0;
    bool m_boot0 = false;
    std::array<std::unique_ptr<SimNode>, kMaxNodes> m_nodes{};
};

core::Instance *make(const core::InstanceConfig &) { return new BusSim(); }

} // namespace

const core::ModuleType kBusSimType{d::kDesc, make};

namespace {

/// The aux at `node_id` on the first running bus.sim, if present. The
/// caller holds s_sims_mutex; the loop may still boot or remove the aux, but
/// its HAL (all atomics) stays.
SimNode *presentNode(uint8_t node_id)
{
    SimNode *node = s_sim_count > 0U ? s_sims[0]->node(node_id) : nullptr;
    return node != nullptr && node->present.load() ? node : nullptr;
}

} // namespace

bool simChannel(uint8_t node_id, uint8_t channel, SimChannelState &state)
{
    const std::lock_guard<std::mutex> lock(s_sims_mutex);
    SimNode *node = presentNode(node_id);
    return node != nullptr && node->hal.state(channel, state);
}

uint8_t simLinkDrive(uint8_t node_id, hw::PinFunction fn)
{
    const std::lock_guard<std::mutex> lock(s_sims_mutex);
    const SimNode *node = presentNode(node_id);
    return node != nullptr ? node->hal.linkDrive(hw::linkPin(*node->board.hardware, fn)) : uint8_t{0};
}

bool setSimEncoder(uint8_t node_id, uint8_t channel, int32_t count)
{
    const std::lock_guard<std::mutex> lock(s_sims_mutex);
    SimNode *node = presentNode(node_id);
    return node != nullptr && node->hal.setCount(channel, count);
}

} // namespace mod_bus::sim
