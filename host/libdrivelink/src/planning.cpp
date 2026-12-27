#include "drivelink/planning.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/wire_codec.hpp"

#include <algorithm>

namespace drivelink
{
namespace
{
namespace hw = hwcaps;
namespace defs = protocol::defs;

bool isAuxBoard(const hw::Board &board)
{
    return board.link_transport == hw::LinkTransport::SpiSlave ||
           board.link_transport == hw::LinkTransport::I2cSlave;
}

// IEEE CRC-32, with the previous finalized CRC as the seed, as in the device's
// descriptor registry. The host processes only six bytes per registered type.
uint32_t registryEntryCrc(uint32_t previous, uint8_t id, uint32_t type_hash)
{
    std::array<uint8_t, 6> bytes{};
    protocol::wire::Writer entry(bytes.data(), bytes.size());
    entry.appendU8(id);
    entry.appendU32Le(type_hash);
    entry.appendU8(0); // Canonical generated descriptor. Overrides cannot be verified here.
    uint32_t crc = ~previous;
    for (const uint8_t byte : bytes)
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
        {
            crc = (crc >> 1U) ^ (crc & 1U ? 0xEDB88320U : 0U);
        }
    }
    return ~crc;
}
} // namespace

const hwcaps::Board *planningBoard(std::string_view name) noexcept
{
    for (const auto *board : hwcaps::kAllBoards)
    {
        if (name == hwcaps::nameOf(board->id)) { return board; }
    }
    return nullptr;
}

std::optional<hwcaps::LinkTransport> busLinkTransport(const PlanningType &bus) noexcept
{
    const auto has = [&bus](hw::PinFunction function) {
        return std::ranges::find(bus.pins, function, &PlanningPinNeed::function) != bus.pins.end();
    };
    const bool spi = has(hw::PinFunction::SpiSclk);
    const bool i2c = has(hw::PinFunction::I2cSda);
    if (spi == i2c) { return std::nullopt; }
    return spi ? hw::LinkTransport::SpiSlave : hw::LinkTransport::I2cSlave;
}

PinDrive pinDrive(const hw::Mcu &mcu, uint8_t pin, hw::PinFunction function, uint32_t spi_hz)
{
    PinDrive result;
    for (const auto &level : mcu.drive.levels)
    {
        if (pin == hw::kNoPin || hw::resolveDrive(mcu, pin, function, level.level, spi_hz))
        {
            result.levels.push_back(&level);
        }
    }
    result.automatic = hw::resolveDrive(mcu, pin, function, hw::DriveLevel::Auto, spi_hz);
    // The condition under which resolveDrive() uses the clock.
    result.follows_clock = hw::defaultPeripheralFor(mcu, function) == hw::PeripheralKind::Spi &&
                           std::ranges::any_of(mcu.drive.levels, [](const auto &level) { return level.rated_mhz != 0; });
    return result;
}

bool ratedBelowClock(const PinDrive &drive, const hw::DriveLevelDesc &level, uint32_t spi_hz) noexcept
{
    return drive.follows_clock && level.rated_mhz != 0 && spi_hz > level.rated_mhz * 1'000'000U;
}

std::expected<PlanningAuxBoard, ConfigValidationIssue> resolvePlanningAuxBoard(
    std::string_view node_label, std::optional<PlanningBoardIdentity> reported,
    std::optional<hwcaps::BoardId> declared)
{
    const std::string path = "planning.aux_boards." + std::string(node_label);
    if (reported && declared && reported->id != *declared)
    {
        return std::unexpected(ConfigValidationIssue{path, "declared board differs from the node's reported board"});
    }
    if (!reported && !declared)
    {
        return std::unexpected(ConfigValidationIssue{path, "no auxiliary board identity or declaration"});
    }
    const auto *board = hwcaps::findBoard(reported ? reported->id : *declared);
    if (!board || !isAuxBoard(*board))
    {
        return std::unexpected(ConfigValidationIssue{path, "unknown auxiliary board"});
    }
    if (reported && reported->hash != board->hash)
    {
        return std::unexpected(ConfigValidationIssue{path, "auxiliary board capability hash differs from the host table"});
    }
    return PlanningAuxBoard{board, reported.has_value()};
}

std::expected<const hwcaps::Board *, ConfigValidationIssue> verifyPlanningDevice(
    const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot,
    std::optional<hwcaps::BoardId> declared)
{
    if (!snapshot.connected || !snapshot.ready || snapshot.reloading ||
        !snapshot.types.contains(defs::kSystemTypeId) || !snapshot.types.contains(defs::kLoopTypeId))
    {
        return std::unexpected(ConfigValidationIssue{"device", "planning needs a complete connected registry"});
    }
    const auto *board = snapshot.info.matchingBoard();
    if (!board || isAuxBoard(*board))
    {
        return std::unexpected(ConfigValidationIssue{"planning.board", "unknown main board or capability hash mismatch"});
    }
    if (declared && *declared != board->id)
    {
        return std::unexpected(ConfigValidationIssue{"planning.board", "declared board differs from the connected board"});
    }

    uint32_t hash = catalogue.common_hash;
    for (const auto &[id, discovered] : snapshot.types)
    {
        const auto type = catalogue.types.find(id);
        if (type == catalogue.types.end() || type->second.config.descriptor.name != discovered.descriptor.name)
        {
            return std::unexpected(ConfigValidationIssue{"device.types",
                "planning catalogue does not describe " + discovered.descriptor.name});
        }
        hash = registryEntryCrc(hash, id, type->second.hash);
    }
    if (hash != snapshot.info.descriptor_hash)
    {
        return std::unexpected(ConfigValidationIssue{"device.descriptor_hash",
            "planning catalogue does not match the discovered registry"});
    }
    return board;
}
ConfigIssues knownPlanningAuxMismatches(const DeviceSnapshot &snapshot, const DeviceConfig &effective)
{
    // A latched diagnostic can disprove compatibility without subscribing to
    // HELLO telemetry. Only use it when the same node and bus stay configured.
    constexpr auto mismatch = defs::diag::codes::link_aux::kBoardMismatch;
    const auto isMismatch = [&](const DiagEntry &diag) {
        // NOLINTNEXTLINE(clang-analyzer-core.UndefinedBinaryOperatorResult): `mismatch` is a complete constant
        return diag.source == static_cast<uint8_t>(mismatch.source) && diag.code == mismatch.code && (diag.state & DiagEntry::kActive);
    };
    if (std::ranges::none_of(snapshot.diagnostics, isMismatch)) { return {}; }
    const auto live = exportConfig(snapshot, {.all_params = true});
    if (!live) { return live.error(); }
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): exportConfig() always fills the instances
    const auto &live_nodes = *live->instances;
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): every caller passes a full layout, which has them
    const auto &new_nodes = *effective.instances;

    const auto sameValue = [](const ConfigParams &params, const std::string &key, const ConfigValue &old) {
        const auto current = params.find(key);
        return current != params.end() && current->second.value == old.value;
    };
    const auto aux_type = std::ranges::find_if(snapshot.types, [](const auto &entry) {
        return entry.second.descriptor.name == "link.aux";
    });
    if (aux_type == snapshot.types.end()) { return {}; }

    ConfigIssues issues;
    for (const auto &diag : snapshot.diagnostics)
    {
        if (!isMismatch(diag)) { continue; }
        const auto running = snapshot.configured.find({aux_type->first, diag.instance});
        if (running == snapshot.configured.end()) { continue; }
        const auto &label = running->second.instance.label;
        const auto old_node = live_nodes.find(label);
        const auto new_node = new_nodes.find(label);
        if (old_node == live_nodes.end() || new_node == new_nodes.end() ||
            new_node->second.type != old_node->second.type) { continue; }

        const auto bus = old_node->second.params.find("bus");
        const auto address = old_node->second.params.find("node_id");
        if (bus == old_node->second.params.end() || address == old_node->second.params.end() ||
            !sameValue(new_node->second.params, bus->first, bus->second) ||
            !sameValue(new_node->second.params, address->first, address->second)) { continue; }
        const auto *bus_label = std::get_if<std::string>(&bus->second.value);
        if (!bus_label) { continue; }
        const auto old_bus = live_nodes.find(*bus_label);
        const auto new_bus = new_nodes.find(*bus_label);
        if (old_bus == live_nodes.end() || new_bus == new_nodes.end() ||
            old_bus->second.type != new_bus->second.type ||
            !std::ranges::all_of(old_bus->second.params, [&](const auto &param) {
                return sameValue(new_bus->second.params, param.first, param.second);
            })) { continue; }
        issues.push_back({"planning.aux_boards." + label, "the connected controller reports an auxiliary board mismatch"});
    }
    return issues;
}
} // namespace drivelink
