#include "sim_aux.hpp"

#include <cstdio>

#include "core_os/boot_info.hpp"
#include "drivelink/aux_common/identity.hpp"

namespace mod_bus::sim {
namespace {

// Bound real-time work after a delayed DriveLink tick. A longer gap is
// serviced at the current time and counted by common as missed deadlines.
constexpr unsigned kMaxControlDeadlinesPerPoll = 64;
/// Slices of bootloader flash work per tick: the real one's loop runs freely
/// between exchanges.
constexpr unsigned kMaxFlashPollsPerTick = 16;
/// The simulated aux's delay from an exchange's start to its handling (and
/// its encoder sample).
constexpr uint32_t kProcDelayUs = 50;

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

/// This build's firmware version, which every simulated aux runs too.
std::array<char, 24> versionText()
{
    const core_os::FirmwareVersion version = core_os::firmwareVersion();
    std::array<char, 24> text{};
    std::snprintf(text.data(), text.size(), "%u.%u.%u", unsigned{version.major}, unsigned{version.minor},
                  unsigned{version.patch});
    return text;
}

} // namespace

const hw::Board &simHardware(link::Transport transport)
{
    return transport == link::Transport::Spi ? kSimSpi : kSimI2c;
}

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

SimNode::SimNode(const ac::Board &aux_board, std::string_view image, bool can_update)
    : board(aux_board), hal(board.transport_pins),
      program(static_cast<uint8_t>(board.hardware->mcu->kind), static_cast<uint16_t>(board.hardware->id), image,
              versionText().data()),
      updatable(can_update)
{
}

void SimNode::serviceTimers(ac::LinkSlave &aux, ac::TimeUs now)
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

void SimNode::serviceFlash(ac::LinkSlave &aux, ac::TimeUs now)
{
    for (unsigned i = 0; i < kMaxFlashPollsPerTick && program.busy(); ++i) {
        (void)aux.poll(now);
    }
}

bool SimNode::exchange(std::span<const uint8_t> tx, std::span<uint8_t> reply, int64_t at_us)
{
    if (!slave) { return false; }
    ac::LinkSlave &aux = *slave;
    const ac::TimeUs start = auxTime(at_us);
    serviceTimers(aux, start);
    // The reply was prepared before this exchange: read it first. Past the
    // prepared bytes SPI clocks zeros and I2C reads filler.
    const ac::PreparedReply prepared = aux.preparedReply();
    const size_t n = std::min(prepared.tx.size(), reply.size());
    std::copy_n(prepared.tx.begin(), n, reply.begin());
    std::ranges::fill(reply.subspan(n), board.transport == link::Transport::Spi ? uint8_t{0} : uint8_t{0xFF});
    aux.onTransfer(tx.first(std::min(tx.size(), prepared.rx_capacity)), start, true, start + kProcDelayUs);
    serviced_us = start + kProcDelayUs;
    return true;
}

void SimNode::stop()
{
    present.store(false);
    slave.reset();
    hal.reset();
    in_rom = false;
}

void SimNode::boot(bool boot0, int64_t now_us, bool power)
{
    if (boot0) {
        stop();
        program.bootRom(board.transport == link::Transport::Spi);
        in_rom = true;
        return;
    }
    if (!program.hasBootloader()) {
        stop();
        return;
    }
    // A fresh aux: a new session id on every boot, outputs off.
    ++boots;
    program.boot(power, auxTime(now_us));
    ac::SlaveIdentity id;
    ac::Version version;
    (void)ac::parseVersion(program.app().version.data(), version);
    id.fw_major = version.major;
    id.fw_minor = version.minor;
    id.fw_patch = version.patch;
    id.build_id = 0x51A0C0DEU;
    id.mcu = static_cast<link::McuKind>(board.hardware->mcu->kind);
    id.unique_id_len = 2;
    id.unique_id = {0x51, board.node_id_base};
    id.session_id = static_cast<uint16_t>((board.node_id_base << 8U) | (boots & 0xFFU));
    present.store(false);
    hal.reset();
    slave.reset();
    ac::LinkSlave &aux = slave.emplace(board, id, hal, updatable ? &program.handler() : nullptr);
    serviced_us = auxTime(now_us);
    (void)aux.init(serviced_us);
    present.store(true);
}

} // namespace mod_bus::sim
