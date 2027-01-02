#pragma once
#include "drivelink/protocol/sha256.hpp"
#include "drivelink/update/version.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The package record (packaging/channels/README.md): what a package is and what it fits.
namespace drivelink::update {
enum class Kind
{
    App,
    Firmware
};
enum class Method
{
    SerialRom,
    Dfu,
    Ota,
    AuxUpdate,
    AuxRecover
};
const char *methodName(Method method) noexcept; // `serial_rom`, `dfu`, ... as in the record

// An MCU or a board, with its permanent ID of hwcaps.
struct NamedId
{
    uint16_t id = 0;
    std::string name;
    std::string title; // may be empty
    bool operator==(const NamedId &) const = default;
};
struct AuxBus
{
    bool i2c = false;
    uint32_t clock_hz = 0; // 0: any
    bool operator==(const AuxBus &) const = default;
};
struct FirmwareTarget
{
    bool aux = false;
    NamedId mcu;
    std::vector<NamedId> boards;
    std::string image, description;
    std::optional<AuxBus> bus; // of an aux
    bool operator==(const FirmwareTarget &) const = default;
};
struct System
{
    std::string os;      // `windows` or `ubuntu`
    std::string release; // of Ubuntu
    std::string arch;    // `amd64` or `arm64`
    std::string name() const { return os + release + "-" + arch; } // as the app's package is named
    bool operator==(const System &) const = default;
};
struct RecordFile
{
    std::string name, role;
    std::optional<uint32_t> address; // in flash, for firmware
    uint32_t size = 0;
    protocol::Sha256Digest sha256{};
    bool operator==(const RecordFile &) const = default;
};
// Protocol versions, as far as the program has them.
struct Speaks
{
    std::optional<uint8_t> core, agent, aux_link, diag, app_descriptor;
    bool operator==(const Speaks &) const = default;
};
struct Needs
{
    std::optional<uint8_t> loader_boot_abi; // the lowest that the H723's loader must have
    std::optional<uint8_t> flash_mb;
    std::string psram; // `octal`, `quad` or empty
    bool operator==(const Needs &) const = default;
};
struct StoredFormat
{
    uint8_t writes = 0;
    std::vector<uint8_t> reads;
    bool operator==(const StoredFormat &) const = default;
};
struct Stores
{
    StoredFormat layout, instances;
    bool operator==(const Stores &) const = default;
};

struct PackageRecord
{
    Kind kind = Kind::Firmware;
    std::string name, version, commit, built;
    Channel channel = Channel::Dev;
    bool public_allowed = false;
    std::string not_public_reason;
    FirmwareTarget target; // of firmware
    System system;         // of the app
    std::vector<RecordFile> files;
    std::vector<Method> methods;
    Speaks speaks;
    Needs needs;
    std::optional<Stores> stores; // of a main controller's firmware
    bool operator==(const PackageRecord &) const = default;

    const RecordFile *file(std::string_view role) const; // the first with this role, or nullptr
};

// Reads and checks a package.json. Throws UpdateError: Newer for a record that needs a newer DriveLink,
// Record for a wrong one.
PackageRecord parseRecord(std::string_view json);
} // namespace drivelink::update
