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
#include <atomic>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>

#include "core/instance.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "drivelink/aux_common/board.hpp"
#include "drivelink/aux_common/hal.hpp"
#include "drivelink/aux_common/identity.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "mod_bus/bus.hpp"
#include "sim_aux_program.hpp"

namespace mod_bus::sim {
namespace {

namespace defs = drivelink::protocol::defs;
namespace d = defs::bus_sim;
namespace ac = drivelink::aux_common;
namespace hw = drivelink::hwcaps;
namespace link = drivelink::protocol::aux_link;

/// The `transport` param's values.
enum class SimTransport : uint8_t { Spi = 1, I2c = 2 };

constexpr size_t kMaxNodes = 16;
constexpr uint8_t kI2cFirstNode = 0x08;
/// The simulated aux's delay from an exchange's start to its handling (and
/// its encoder sample).
constexpr uint32_t kProcDelayUs = 50;
// Bound real-time work after a delayed DriveLink tick. A longer gap is
// serviced at the current time and counted by common as missed deadlines.
constexpr unsigned kMaxControlDeadlinesPerPoll = 64;
/// Slices of bootloader flash work per tick: the real one's loop runs freely
/// between exchanges.
constexpr unsigned kMaxFlashPollsPerTick = 16;

// ---- The simulated board -------------------------------------------------------

constexpr std::array<uint8_t, 4> kSpiPins{35, 36, 37, 38};
constexpr std::array<uint8_t, 2> kI2cPins{35, 36};
constexpr auto kPins = [] {
    std::array<hw::PinDesc, kLastPin - kFirstPin + 1U + 5U> pins{};
    for (uint8_t pin = kFirstPin; pin <= kLastPin; ++pin) {
        pins[pin - kFirstPin] = {pin, "", pin == kUnsafePin ? hw::pin_flag::kUnsafeAtReset : hw::pin_flag::kNone};
    }
    for (uint8_t pin = 35; pin <= 39; ++pin) {
        pins[kLastPin - kFirstPin + 1U + pin - 35U] = {pin, "", hw::pin_flag::kReserved};
    }
    return pins;
}();
constexpr std::array kPools{
    hw::PeripheralPool{hw::PeripheralKind::Mcpwm, 0, 6},
    hw::PeripheralPool{hw::PeripheralKind::Ledc, 0, 8, 0, 4},
    hw::PeripheralPool{hw::PeripheralKind::Pcnt, 0, 4},
};
constexpr std::array kDriveLevels{
    hw::DriveLevelDesc{.level = hw::DriveLevel::Low, .register_value = 0},
    hw::DriveLevelDesc{.level = hw::DriveLevel::Medium, .register_value = 1},
    hw::DriveLevelDesc{.level = hw::DriveLevel::High, .register_value = 2},
    hw::DriveLevelDesc{.level = hw::DriveLevel::VeryHigh, .register_value = 3},
};
/// The pins without very_high.
constexpr std::array kDrivePins{
    hw::DrivePin{kWeakPin, hw::DriveLevel::Medium, hw::DriveLevel::High},
    hw::DrivePin{kSpiPins[0], hw::DriveLevel::Medium, hw::DriveLevel::High},
    hw::DrivePin{kSpiPins[1], hw::DriveLevel::Medium, hw::DriveLevel::High},
    hw::DrivePin{kSpiPins[3], hw::DriveLevel::Medium, hw::DriveLevel::High},
};
constexpr std::array kSpiLinkPins{
    hw::LinkPin{hw::PinFunction::SpiNss, kSpiPins[0]}, hw::LinkPin{hw::PinFunction::SpiSclk, kSpiPins[1]},
    hw::LinkPin{hw::PinFunction::SpiMosi, kSpiPins[2]}, hw::LinkPin{hw::PinFunction::SpiMiso, kSpiPins[3]}};
constexpr std::array kI2cLinkPins{hw::LinkPin{hw::PinFunction::I2cSda, kI2cPins[0]},
                                  hw::LinkPin{hw::PinFunction::I2cScl, kI2cPins[1]}};
constexpr hw::Mcu kSimMcu{.kind = hw::McuKind::Esp32s3, .gpio_matrix = true, .pins = kPins, .pools = kPools,
                          .drive = {.levels = kDriveLevels, .default_level = hw::DriveLevel::Medium, .pins = kDrivePins}};
constexpr hw::Board kSimSpi{.id = static_cast<hw::BoardId>(0xF010), .mcu = &kSimMcu,
                            .link_transport = hw::LinkTransport::SpiSlave, .hash = 0xF0100001,
                            .link_pins = kSpiLinkPins};
constexpr hw::Board kSimI2c{.id = static_cast<hw::BoardId>(0xF011), .mcu = &kSimMcu,
                            .link_transport = hw::LinkTransport::I2cSlave, .hash = 0xF0110001,
                            .link_pins = kI2cLinkPins};

ac::Board simBoard(link::Transport transport, uint8_t node_id)
{
    ac::Board b;
    b.transport = transport;
    b.node_id_base = node_id;
    if (transport == link::Transport::Spi) {
        b.transport_pins = kSpiPins;
    } else {
        b.transport_pins = kI2cPins;
    }
    b.driver_enable_pin = 39;
    b.hardware = transport == link::Transport::Spi ? &kSimSpi : &kSimI2c;
    b.max_channels = static_cast<uint8_t>(link::kMaxChannels);
    b.limits = {1000, 40000, 40, 400, 1000, 125, 1000};
    return b;
}

/// The simulated HAL: it keeps what the aux drives and what its encoders read.
class SimHal final : public ac::Hal {
public:
    SimHal() = default;

    bool motorOpen(uint8_t channel, const ac::ResolvedChannel &resolved) override
    {
        setDrives(channel, resolved);
        return open(channel, resolved.config.cls);
    }
    void motorWrite(uint8_t channel, uint16_t magnitude, bool reverse) override
    {
        m_channels[channel].magnitude.store(magnitude);
        m_channels[channel].reverse.store(reverse);
    }
    void motorClose(uint8_t channel) override { close(channel); }
    bool encoderOpen(uint8_t channel, const ac::ResolvedChannel &resolved) override
    {
        // motorOpen already initialized both sides of a closed-loop channel.
        return resolved.config.cls == link::ChannelClass::ClosedLoop || open(channel, link::ChannelClass::Encoder);
    }
    int32_t encoderRead(uint8_t channel) override
    {
        const auto &c = m_channels[channel];
        if (c.cls.load() != static_cast<uint8_t>(link::ChannelClass::ClosedLoop) || m_sample_span == 0U) {
            return c.count.load();
        }
        const auto offset = std::min(ac::sinceUs(m_sample_us, m_sample_start), m_sample_span);
        const int64_t delta = static_cast<int64_t>(c.end_count) - c.start_count;
        return static_cast<int32_t>(c.start_count + delta * offset / m_sample_span);
    }
    void encoderClose(uint8_t channel) override { close(channel); }
    bool servoOpen(uint8_t channel, const ac::ResolvedChannel &resolved) override
    {
        setDrives(channel, resolved);
        return open(channel, link::ChannelClass::Servo);
    }
    void servoWrite(uint8_t channel, uint16_t pulse_us) override { m_channels[channel].pulse.store(pulse_us); }
    void servoClose(uint8_t channel) override { close(channel); }
    void setDriverEnable(bool on) override { m_enable.store(on); }
    void setPinDrive(uint8_t pin, const hw::DriveLevelDesc &level) override
    {
        if (pin >= kFirstLinkPin && static_cast<size_t>(pin - kFirstLinkPin) < m_link_drives.size()) {
            m_link_drives[pin - kFirstLinkPin].store(static_cast<uint8_t>(level.level));
        }
    }
    uint8_t linkDrive(uint8_t pin) const
    {
        return pin >= kFirstLinkPin && static_cast<size_t>(pin - kFirstLinkPin) < m_link_drives.size()
                   ? m_link_drives[pin - kFirstLinkPin].load()
                   : uint8_t{0};
    }
    uint8_t readStraps() override { return 0; }

    // The plant runs on the desktop clock. Spread its measured count change
    // over the virtual sample interval so a slow bus does not look like an
    // encoder that jumps once per exchange and then stalls.
    void sampleWindow(ac::TimeUs start, ac::TimeUs end)
    {
        m_sample_start = start;
        m_sample_span = ac::sinceUs(end, start);
        for (auto &c : m_channels) {
            if (c.cls.load() == static_cast<uint8_t>(link::ChannelClass::ClosedLoop)) {
                c.start_count = c.end_count;
                c.end_count = c.count.load();
            }
        }
    }

    void sampleAt(ac::TimeUs now) { m_sample_us = now; }

    bool state(uint8_t channel, SimChannelState &out) const
    {
        if (channel >= m_channels.size()) {
            return false;
        }
        const Channel &c = m_channels[channel];
        out.open = c.open.load();
        out.cls = c.cls.load();
        out.motor_magnitude = c.magnitude.load();
        out.motor_reverse = c.reverse.load();
        out.driver_enabled = m_enable.load();
        out.servo_pulse_us = c.pulse.load();
        out.encoder_count = c.count.load();
        out.drives = {c.drives[0].load(), c.drives[1].load()};
        return true;
    }

    /// A fresh aux: every channel closed and off.
    void reset()
    {
        for (Channel &c : m_channels) {
            c.open.store(false);
            c.cls.store(0);
            c.magnitude.store(0);
            c.reverse.store(false);
            c.pulse.store(0);
            c.count.store(0);
            c.start_count = 0;
            c.end_count = 0;
            c.drives[0].store(0);
            c.drives[1].store(0);
        }
        for (auto &drive : m_link_drives) {
            drive.store(0);
        }
        m_enable.store(false);
        m_sample_span = 0;
    }

    bool setCount(uint8_t channel, int32_t count)
    {
        if (channel >= m_channels.size()) {
            return false;
        }
        m_channels[channel].count.store(count);
        return true;
    }

private:
    struct Channel {
        std::atomic<bool> open{false};
        std::atomic<uint8_t> cls{0}; ///< link::ChannelClass of the last open, 0 for none
        std::atomic<uint16_t> magnitude{0};
        std::atomic<bool> reverse{false};
        std::atomic<uint16_t> pulse{0};
        std::atomic<int32_t> count{0};
        std::array<std::atomic<uint8_t>, 2> drives{}; ///< hw::DriveLevel of the output pins
        int32_t start_count = 0; // sample window belongs to the bus loop
        int32_t end_count = 0;
    };

    bool open(uint8_t channel, link::ChannelClass cls)
    {
        Channel &c = m_channels[channel];
        c.cls.store(static_cast<uint8_t>(cls));
        c.start_count = c.end_count = c.count.load();
        c.open.store(true);
        c.magnitude.store(0);
        c.pulse.store(0);
        return true;
    }

    void setDrives(uint8_t channel, const ac::ResolvedChannel &resolved)
    {
        for (size_t i = 0; i < m_channels[channel].drives.size(); ++i) {
            const hw::DriveLevelDesc *level = resolved.drives[i];
            m_channels[channel].drives[i].store(level != nullptr ? static_cast<uint8_t>(level->level) : uint8_t{0});
        }
    }

    void close(uint8_t channel) { m_channels[channel].open.store(false); }

    static constexpr uint8_t kFirstLinkPin = kSpiPins[0];
    std::array<std::atomic<uint8_t>, kSpiPins.size()> m_link_drives{};

    std::array<Channel, link::kMaxChannels> m_channels{};
    std::atomic<bool> m_enable{false};
    ac::TimeUs m_sample_start = 0;
    ac::TimeUs m_sample_us = 0;
    uint32_t m_sample_span = 0;
};

/// One simulated aux and its node's last exchange. Allocated at attach; the
/// aux itself is built and removed in place, so present_mask changes never
/// allocate in the loop.
struct SimNode {
    SimNode(link::Transport transport, uint8_t node_id, std::string_view version)
        : board(simBoard(transport, node_id)),
          program(static_cast<uint8_t>(board.hardware->mcu->kind), static_cast<uint16_t>(board.hardware->id),
                  transport == link::Transport::Spi ? "sim_spi" : "sim_i2c", version)
    {
    }

    ac::Board board;
    SimHal hal;
    SimAuxProgram program;
    std::optional<ac::LinkSlave> slave; ///< empty while the aux is absent (the loop's)
    std::atomic<bool> present{false};   ///< `slave` is there, for simChannel()
    bool powered = false;  ///< its present_mask bit, as last applied (the loop's)
    bool nrst_low = false; ///< the node holds it in reset
    bool in_rom = false;   ///< it runs its ROM bootloader
    uint16_t boots = 0;
    ExchangeStatus status = ExchangeStatus::Idle;
    std::array<uint8_t, kMaxExchangeBytes> rx{};
    size_t rx_len = 0;
    int64_t start_us = 0;
    ac::TimeUs serviced_us = 0;

    void serviceTimers(ac::LinkSlave &aux, ac::TimeUs now)
    {
        if (!ac::hasElapsed(now, serviced_us, 0)) {
            return;
        }
        auto deadline = aux.channels().nextControlDeadline(serviced_us);
        if (deadline) {
            hal.sampleWindow(serviced_us, now);
        }
        for (unsigned i = 0; i < kMaxControlDeadlinesPerPoll; ++i) {
            if (!deadline || !ac::hasElapsed(now, *deadline, 0)) {
                break;
            }
            serviced_us = *deadline;
            hal.sampleAt(serviced_us);
            (void)aux.poll(serviced_us);
            deadline = aux.channels().nextControlDeadline(serviced_us);
        }
        serviced_us = now;
        hal.sampleAt(now);
        (void)aux.poll(now);
    }

    void serviceFlash(ac::LinkSlave &aux, ac::TimeUs now)
    {
        for (unsigned i = 0; i < kMaxFlashPollsPerTick && program.busy(); ++i) {
            (void)aux.poll(now);
        }
    }
};

ac::TimeUs auxTime(int64_t now_us) { return static_cast<ac::TimeUs>(static_cast<uint64_t>(now_us)); }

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
                stop(*node);
                if (want && !node->nrst_low) {
                    boot(*node, t.now_us, true);
                }
            }
            if (node->slave) {
                ac::LinkSlave &aux = *node->slave;
                node->serviceTimers(aux, auxTime(t.now_us));
                node->serviceFlash(aux, auxTime(t.now_us));
                if (node->program.resetRequested()) {
                    boot(*node, t.now_us, false);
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
        stop(*node);
        if (!held && node->powered) {
            boot(*node, core_os::nowUs(), true);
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
        return framing() == Framing::Spi ? &kSimSpi : &kSimI2c;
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
            boot(*node, core_os::nowUs(), true);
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

    /// Off, or held in reset: nothing answers.
    static void stop(SimNode &node)
    {
        node.present.store(false);
        node.slave.reset();
        node.hal.reset();
        node.in_rom = false;
    }

    /// Out of a reset (`power`: a power-up or NRST), into the ROM bootloader
    /// when BOOT0 is high. Without a bootloader nothing starts.
    void boot(SimNode &node, int64_t now_us, bool power)
    {
        if (m_boot0) {
            stop(node);
            node.program.bootRom(framing() == Framing::Spi);
            node.in_rom = true;
            return;
        }
        if (!node.program.hasBootloader()) {
            stop(node);
            return;
        }
        // A fresh aux: a new session id on every boot, outputs off.
        ++node.boots;
        node.program.boot(power, auxTime(now_us));
        ac::SlaveIdentity id;
        ac::Version version;
        (void)ac::parseVersion(node.program.app().version.data(), version);
        id.fw_major = version.major;
        id.fw_minor = version.minor;
        id.fw_patch = version.patch;
        id.build_id = 0x51A0C0DEU;
        id.mcu = link::McuKind::Esp32s3;
        id.unique_id_len = 2;
        id.unique_id = {0x51, node.board.node_id_base};
        id.session_id = static_cast<uint16_t>((node.board.node_id_base << 8U) | (node.boots & 0xFFU));
        node.present.store(false);
        node.hal.reset();
        node.slave.reset();
        node.slave.emplace(node.board, id, node.hal, &node.program.handler());
        node.serviced_us = auxTime(now_us);
        (void)node.slave->init(node.serviced_us);
        node.present.store(true);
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
