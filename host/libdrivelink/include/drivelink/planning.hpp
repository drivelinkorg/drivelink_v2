#pragma once

#include "drivelink/config.hpp"
#include "drivelink/hwcaps/claims.hpp"
#include "drivelink/hwcaps/drive.hpp"

namespace drivelink
{
// Matches the structural interface of hwcaps::claimsFor.
struct PlanningPinNeed
{
    uint16_t param_id = 0;
    hwcaps::PinFunction function = hwcaps::PinFunction::None;
    uint8_t group = hwcaps::kNoGroup;
    uint16_t unit_param_id = hwcaps::kNoParamId;
    uint16_t sub_unit_param_id = hwcaps::kNoParamId;
    bool required = true;
    std::optional<uint8_t> spi_slot = {};
    uint16_t drive_param_id = hwcaps::kNoParamId; // an output pin's drive setting
};

struct PlanningSpiAttachment
{
    uint16_t bus_param_id;
    uint16_t slot_param_id;
};

// The drive setting of a node's own link pin, which its board fixes
// (hwcaps::linkPin) and no pin parameter names.
struct PlanningLinkDrive
{
    uint16_t param_id = 0;
    hwcaps::PinFunction function = hwcaps::PinFunction::None;
};

struct PlanningType
{
    ModelType config;
    uint32_t hash = 0;
    std::vector<PlanningPinNeed> pins;
    uint16_t frequency_param_id = hwcaps::kNoParamId;
    // A type's needs are all local or all on the node named by this ref.
    uint16_t remote_node_param_id = hwcaps::kNoParamId;
    std::optional<PlanningSpiAttachment> spi_attachment = {};
    std::vector<PlanningLinkDrive> link_drives = {};
    // The signal with the clock an SPI bus really runs at. 0 there means not known.
    uint16_t clock_signal_id = hwcaps::kNoParamId;
};

struct PlanningCatalogue
{
    uint32_t common_hash = 0;
    std::map<uint8_t, PlanningType> types;
    bool has_pin_requirements = false;
};

const hwcaps::Board *planningBoard(std::string_view name) noexcept;

// The link transport an auxiliary board needs on this bus type, from its pin
// functions. Nothing when the pins name neither or both transports, as on a
// virtual bus without pin metadata: the bus then accepts either.
std::optional<hwcaps::LinkTransport> busLinkTransport(const PlanningType &bus) noexcept;

// What a pin's drive setting can be and what `auto` picks for it. The entries
// carry the chip's ratings or currents and belong to its table.
struct PinDrive
{
    std::vector<const hwcaps::DriveLevelDesc *> levels; // lowest first
    const hwcaps::DriveLevelDesc *automatic = nullptr;
    // `auto` and the ratings depend on the SPI clock for this pin.
    bool follows_clock = false;
};

// `spi_hz` is the clock the bus reports (`clock_signal_id`), 0 while it isn't
// known: `auto` is then the pin's default level. An unset pin (hwcaps::kNoPin)
// has every level of the chip and no `automatic`.
PinDrive pinDrive(const hwcaps::Mcu &mcu, uint8_t pin, hwcaps::PinFunction function, uint32_t spi_hz = 0);

// True when a level of a pin that follows the clock is rated below it, which the
// device allows (pin_drive/D-17). Never for a chip without ratings.
bool ratedBelowClock(const PinDrive &drive, const hwcaps::DriveLevelDesc &level, uint32_t spi_hz) noexcept;

struct PlanningBoardIdentity
{
    hwcaps::BoardId id = hwcaps::BoardId::Unknown;
    uint32_t hash = 0;
};

struct PlanningAuxBoard
{
    const hwcaps::Board *board = nullptr;
    bool verified = false;
};

// Caller resolves identity for the desired node, with nullopt for unavailable
// HELLO data. A declared board with verified=false requires a planning warning.
std::expected<PlanningAuxBoard, ConfigValidationIssue> resolvePlanningAuxBoard(
    std::string_view node_label, std::optional<PlanningBoardIdentity> reported,
    std::optional<hwcaps::BoardId> declared = {});

// Use a complete live snapshot. Return the verified main board on success.
std::expected<const hwcaps::Board *, ConfigValidationIssue> verifyPlanningDevice(
    const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot,
    std::optional<hwcaps::BoardId> declared = {});

// A live mismatch can disprove a declaration for a node that still uses the
// same bus and address. Absence of a mismatch does not verify a board.
// `effective` is a full layout, with its instances, as exportConfig() returns it.
ConfigIssues knownPlanningAuxMismatches(const DeviceSnapshot &snapshot, const DeviceConfig &effective);
} // namespace drivelink
