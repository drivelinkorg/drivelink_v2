#include "core_version.hpp"

#include "drivelink/error.hpp"
#include "drivelink/protocol/diag_codec.hpp"
#include "drivelink/protocol/ota_image.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace drivelink::detail
{
namespace
{
namespace p = protocol;
namespace defs = protocol::defs;
using p::wire::Reader;

constexpr CoreVersion kCurrent{p::core_wire::kVersion, p::diag_wire::kVersion, true, true, true, true, {}};

// v0.2.0 to v0.3.2 speak v12, and all of them are for the ESP32-S3 main. Its table of capabilities is not known.
constexpr p::PlatformIdentity kS3Main{static_cast<uint8_t>(hwcaps::McuKind::Esp32s3), 2,
                                      static_cast<uint16_t>(hwcaps::BoardId::Esp32s3Devkit), 0,
                                      static_cast<uint8_t>(hwcaps::LinkTransport::Uart)};
constexpr std::array kOlder{
    CoreVersion{12, 3, false, false, false, false, kS3Main},
};

[[noreturn]] void malformed(const char *what)
{
    throw Error(ErrorKind::Protocol, what);
}
std::string string(Reader &r)
{
    const auto n = r.readU16Le();
    if (!r.ok() || n > r.remaining()) { malformed("malformed device response"); }
    std::string out;
    out.reserve(n);
    for (unsigned i = 0; i < n; ++i) { out += static_cast<char>(r.readU8()); }
    return out;
}
std::vector<LoopInfo> loops(Reader &r)
{
    std::vector<LoopInfo> out;
    const auto n = r.readU8();
    if (n > 8) { malformed("malformed device response"); }
    for (unsigned i = 0; i < n; ++i)
    {
        LoopInfo loop;
        loop.id = r.readU8();
        if (loop.id == 255 || std::ranges::find(out, loop.id, &LoopInfo::id) != out.end()) { malformed("malformed device response"); }
        loop.name = string(r);
        loop.rate_hz = r.readU32Le();
        loop.flags = r.readU8();
        if (loop.flags & ~1U) { malformed("malformed device response"); }
        out.push_back(std::move(loop));
    }
    return out;
}
// Six bytes without a length before core v13.
bool readPlainDeviceId(Reader &r, p::DeviceId &id)
{
    std::array<uint8_t, 7> with_length{6};
    for (size_t i = 1; i < with_length.size(); ++i) { with_length.at(i) = r.readU8(); }
    Reader whole(with_length.data(), with_length.size());
    return r.ok() && p::readDeviceId(whole, id);
}
} // namespace

const CoreVersion &currentCore() { return kCurrent; }

const CoreVersion *findOlderCore(uint8_t version)
{
    const auto found = std::ranges::find(kOlder, version, &CoreVersion::core);
    return found == kOlder.end() ? nullptr : &*found;
}

bool knownDiag(uint8_t version)
{
    return version == kCurrent.diag || std::ranges::find(kOlder, version, &CoreVersion::diag) != kOlder.end();
}

DeviceInfo decodeInfo(std::span<const uint8_t> body, const CoreVersion &version)
{
    constexpr auto kWhat = "malformed device response";
    Reader r(body.data(), body.size());
    DeviceInfo info;
    info.protocol_version = r.readU8();
    if (info.protocol_version != version.core)
    {
        Error e(ErrorKind::Protocol, incompatibleCore(info.protocol_version));
        e.peer_version = info.protocol_version;
        throw e;
    }
    info.update_only = version.core != kCurrent.core;
    info.firmware_version = string(r);
    info.build_id = string(r);
    info.descriptor_hash = r.readU32Le();
    info.capture_capacity = r.readU32Le();
    info.max_payload = r.readU16Le();
    info.running_instances = r.readU8();
    info.flags = r.readU8();
    info.loops = loops(r);
    if (!(version.info_has_platform ? p::readDeviceId(r, info.device_id) : readPlainDeviceId(r, info.device_id))) { malformed(kWhat); }
    std::array<char, p::kDeviceNameBytes + 1> name{};
    if (!r.ok() || !p::readDeviceName(r, name)) { malformed(kWhat); }
    info.name = name.data();
    info.link_trial_ms = r.readU32Le();
    info.platform = version.platform;
    if (version.info_has_platform)
    {
        info.platform = p::readPlatformIdentity(r);
        p::ImageIdentity image;
        if (!r.ok() || !p::readImageIdentity(r, image)) { malformed(kWhat); }
        info.image = std::string(image.imageName());
        info.closed_groups = image.closed_groups;
    }
    if (!r.done()) { malformed(kWhat); }
    return info;
}

OtaStatus decodeOtaStatus(std::span<const uint8_t> body, const CoreVersion &version, uint16_t max_payload)
{
    Reader r(body.data(), body.size());
    OtaStatus s;
    s.state = r.readU8();
    s.running_slot = r.readU8();
    s.boot_slot = r.readU8();
    const auto pending = r.readU8();
    s.pending_confirm = pending != 0;
    s.size = r.readU32Le();
    s.offset = r.readU32Le();
    s.capacity = r.readU32Le();
    s.chunk_bytes = r.readU16Le();
    s.window = r.readU8();
    // Without the category an error is known by its raw code alone.
    std::optional<uint8_t> category;
    if (version.status_has_category) { category = r.readU8(); }
    s.backend_error = r.readI32Le();
    s.stage = r.readU8();
    for (auto &b : s.sha256) { b = r.readU8(); }
    for (auto &b : s.elf_sha256) { b = r.readU8(); }
    const bool unsupported = s.capacity == 0;
    const bool idle = s.state == 0, failed = s.state == 3;
    const bool bounds = s.state <= 3 && s.running_slot <= 1 && s.boot_slot <= 1 && pending <= 1 && s.offset <= s.size &&
                        category.value_or(0) <= 9 && s.stage <= 8;
    const bool capacity = !unsupported || failed || (idle && !s.size && s.boot_slot == s.running_slot && !pending);
    const bool limits = s.chunk_bytes && s.chunk_bytes <= p::kOtaChunkBytes && s.chunk_bytes + 10U <= max_payload &&
                        s.window && s.window <= p::kOtaWindow;
    const bool error = failed ? s.stage && category.value_or(1) && s.backend_error
                              : !s.stage && !category.value_or(0) && !s.backend_error;
    if (!r.done() || !bounds || !capacity || !limits || !error) { malformed("malformed OTA response"); }
    s.error_category = static_cast<defs::ErrorCategory>(
        category.value_or(static_cast<uint8_t>(failed ? defs::ErrorCategory::Fail : defs::ErrorCategory::Ok)));
    return s;
}

bool updateModeAllows(const CoreVersion &version, uint8_t family, uint8_t op)
{
    if (family == static_cast<uint8_t>(defs::Family::Ota)) { return true; }
    if (family != static_cast<uint8_t>(defs::Family::System)) { return false; }
    switch (static_cast<defs::SystemOp>(op))
    {
    case defs::SystemOp::GetInfo:
    case defs::SystemOp::Disarm:
    case defs::SystemOp::Reboot: return true;
    case defs::SystemOp::RebootToLoader: return version.reboot_to_loader;
    default: return false;
    }
}

std::string incompatibleCore(uint8_t peer)
{
    auto text = "incompatible core protocol v" + std::to_string(peer) + "; expected v" + std::to_string(kCurrent.core);
    if (peer > kCurrent.core) { text += "; update DriveLink first"; }
    else if (findOlderCore(peer)) { text += "; only a firmware update is possible"; }
    return text;
}

std::string notInUpdateMode(const CoreVersion &version)
{
    return "the device has core v" + std::to_string(version.core) + ": only a firmware update is possible, expected v" +
           std::to_string(kCurrent.core) + " for anything else";
}
} // namespace drivelink::detail
