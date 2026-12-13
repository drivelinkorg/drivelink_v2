#include "drivelink/planning.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/wire_codec.hpp"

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
} // namespace drivelink
