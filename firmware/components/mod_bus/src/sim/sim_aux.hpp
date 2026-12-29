#pragma once

// A simulated aux (native builds only): the aux firmware's common code (aux_common's LinkSlave)
// with its bootloader (sim_aux_program.hpp) on a simulated HAL. bus.sim has one for each node, on
// a board of its own; vdev's bus.spi has one for each chip select, on a real board of hwcaps.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "bus_sim.hpp"
#include "drivelink/aux_common/board.hpp"
#include "drivelink/aux_common/hal.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "mod_bus/bus.hpp"
#include "sim_aux_program.hpp"

namespace mod_bus::sim {

namespace ac = drivelink::aux_common;
namespace hw = drivelink::hwcaps;
namespace link = drivelink::protocol::aux_link;

/// bus.sim's board with that transport, as hwcaps describes one and as its aux at `node_id` has it.
const hw::Board &simHardware(link::Transport transport);
ac::Board simBoard(link::Transport transport, uint8_t node_id);

/// The simulated HAL: it keeps what the aux drives and what its encoders read.
class SimHal final : public ac::Hal {
public:
    /// `link_pins`: the board's own, whose drive level setPinDrive() sets. They outlive this.
    explicit SimHal(std::span<const uint8_t> link_pins) : m_link_pins(link_pins) {}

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
        if (const size_t i = linkPinIndex(pin); i < m_link_drives.size()) {
            m_link_drives[i].store(static_cast<uint8_t>(level.level));
        }
    }
    uint8_t linkDrive(uint8_t pin) const
    {
        const size_t i = linkPinIndex(pin);
        return i < m_link_drives.size() ? m_link_drives[i].load() : uint8_t{0};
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

    /// Its place among the link pins, or past the end for another pin.
    size_t linkPinIndex(uint8_t pin) const
    {
        const auto found = std::ranges::find(m_link_pins, pin);
        return found != m_link_pins.end() ? static_cast<size_t>(found - m_link_pins.begin()) : m_link_drives.size();
    }

    std::span<const uint8_t> m_link_pins;
    std::array<std::atomic<uint8_t>, 4> m_link_drives{}; ///< an SPI link has the most pins, four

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
    /// An aux on `aux_board` with this build's firmware version, whose images carry the name `image`.
    /// Without `can_update` it takes no firmware update over its link.
    SimNode(const ac::Board &aux_board, std::string_view image, bool can_update = true);

    ac::Board board;
    SimHal hal;
    SimAuxProgram program;
    std::optional<ac::LinkSlave> slave; ///< empty while the aux is absent (the loop's)
    std::atomic<bool> present{false};   ///< `slave` is there, for simChannel()
    bool updatable;
    bool powered = false;  ///< its present_mask bit, as last applied (the loop's)
    bool nrst_low = false; ///< the node holds it in reset
    bool in_rom = false;   ///< it runs its ROM bootloader
    uint16_t boots = 0;
    ExchangeStatus status = ExchangeStatus::Idle;
    std::array<uint8_t, kMaxExchangeBytes> rx{};
    size_t rx_len = 0;
    int64_t start_us = 0;
    ac::TimeUs serviced_us = 0;

    /// The aux's own timers (watchdog, reversals, the control deadlines since the last call).
    void serviceTimers(ac::LinkSlave &aux, ac::TimeUs now);
    /// Slices of bootloader flash work.
    void serviceFlash(ac::LinkSlave &aux, ac::TimeUs now);
    /// One exchange, which started at `at_us`: `reply` gets what the aux had ready. False, with
    /// `reply` untouched, while nobody answers.
    bool exchange(std::span<const uint8_t> tx, std::span<uint8_t> reply, int64_t at_us);
    /// Off, or held in reset: nothing answers.
    void stop();
    /// Out of a reset (`power`: a power-up or NRST), into the ROM bootloader
    /// when `boot0` is high. Without a bootloader nothing starts.
    void boot(bool boot0, int64_t now_us, bool power);
};

inline ac::TimeUs auxTime(int64_t now_us) { return static_cast<ac::TimeUs>(static_cast<uint64_t>(now_us)); }

} // namespace mod_bus::sim
