#pragma once

/// Core family AuxUpdate (core v15, docs/protocol/aux-update.md): the bodies
/// the host and the device exchange, and what an aux image's name says about
/// its link. Bodies are little-endian and decoded at their exact length; a
/// failed decode leaves its output unchanged.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/identity_codec.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "drivelink/protocol/wire_codec.hpp"

namespace drivelink::protocol::aux_update {

/// The most image bytes one WRITE carries.
inline constexpr uint16_t kChunkBytes = 512;

/// The link.aux instance whose aux is updated.
struct NodeRef {
    uint8_t type = 0;
    uint8_t instance = 0;
    bool operator==(const NodeRef &) const = default;
};

/// What the image's app descriptor says it is for.
struct Target {
    uint8_t mcu_kind = 0;
    uint16_t board_id = 0;
    std::array<char, kImageNameBytes> name{}; ///< NUL-padded
    std::string_view imageName() const
    {
        size_t n = 0;
        while (n < name.size() && name[n] != '\0') {
            ++n;
        }
        return {name.data(), n};
    }
    bool operator==(const Target &) const = default;
};

/// The body of BEGIN, and of RECOVER, whose image is the aux's bootloader.
struct Begin {
    NodeRef node;
    uint32_t size = 0;
    Sha256Digest sha256{};
    Target target;
    bool operator==(const Begin &) const = default;
};
inline constexpr size_t kBeginBytes = 57;

inline Target targetOf(const AppDescriptor &desc)
{
    Target target{desc.mcu_kind, desc.board_id, {}};
    const std::string_view name = desc.imageName();
    for (size_t i = 0; i < name.size() && i < target.name.size(); ++i) {
        target.name[i] = name[i];
    }
    return target;
}

inline bool writeBegin(wire::Writer &w, const Begin &begin)
{
    w.appendU8(begin.node.type);
    w.appendU8(begin.node.instance);
    w.appendU32Le(begin.size);
    w.appendBytes(begin.sha256.data(), begin.sha256.size());
    w.appendU8(begin.target.mcu_kind);
    w.appendU16Le(begin.target.board_id);
    for (const char c : begin.target.name) {
        w.appendU8(static_cast<uint8_t>(c));
    }
    return w.ok();
}

/// The rest of `r` as a BEGIN body. False on another length, a size of 0 or
/// an image name that is invalid or has bytes after its first NUL.
inline bool readBegin(wire::Reader &r, Begin &out)
{
    Begin begin;
    begin.node = {r.readU8(), r.readU8()};
    begin.size = r.readU32Le();
    for (uint8_t &b : begin.sha256) {
        b = r.readU8();
    }
    begin.target.mcu_kind = r.readU8();
    begin.target.board_id = r.readU16Le();
    for (char &c : begin.target.name) {
        c = static_cast<char>(r.readU8());
    }
    const size_t name_len = begin.target.imageName().size();
    for (size_t i = name_len; i < begin.target.name.size(); ++i) {
        if (begin.target.name[i] != '\0') {
            return false;
        }
    }
    if (!r.done() || begin.size == 0U || !validImageName(begin.target.imageName())) {
        return false;
    }
    out = begin;
    return true;
}

/// The answer to WRITE, and the body of its AuxUpdateOffset and
/// AuxUpdateFull rejections.
struct WriteAck {
    uint32_t next_offset = 0; ///< image bytes the device has taken
    uint16_t free = 0;        ///< bytes its buffer can take now
    bool operator==(const WriteAck &) const = default;
};
inline constexpr size_t kWriteAckBytes = 6;

inline void writeWriteAck(wire::Writer &w, const WriteAck &ack)
{
    w.appendU32Le(ack.next_offset);
    w.appendU16Le(ack.free);
}

inline bool readWriteAck(wire::Reader &r, WriteAck &out)
{
    const WriteAck ack{r.readU32Le(), r.readU16Le()};
    if (!r.done()) {
        return false;
    }
    out = ack;
    return true;
}

struct Status {
    defs::AuxUpdateKind kind = defs::AuxUpdateKind::Update;
    defs::AuxUpdateState state = defs::AuxUpdateState::Idle;
    defs::AuxUpdateError error = defs::AuxUpdateError::None;
    NodeRef node;
    uint32_t size = 0;
    uint32_t next_offset = 0; ///< image bytes the device has taken from the host
    uint32_t programmed = 0;  ///< image bytes the aux has acknowledged
    uint16_t free = 0;        ///< bytes the device's buffer can take now
    uint16_t chunk = 0;       ///< the most bytes one WRITE may carry
    uint8_t erase_done = 0;
    uint8_t erase_total = 0;
    uint8_t hold_reason = 0;   ///< the aux bootloader's aux_link::HoldReason, 0 before one
    uint32_t error_detail = 0; ///< see AuxUpdateError in docs/protocol/aux-update.md
    Sha256Digest sha256{};
    bool operator==(const Status &) const = default;
};
inline constexpr size_t kStatusBytes = 60;

/// The states between BEGIN and Done or Error: ARM is refused in them.
constexpr bool isActive(defs::AuxUpdateState state)
{
    return state >= defs::AuxUpdateState::Entering && state <= defs::AuxUpdateState::Starting;
}

inline void writeStatus(wire::Writer &w, const Status &s)
{
    w.appendU8(static_cast<uint8_t>(s.state));
    w.appendU8(static_cast<uint8_t>(s.error));
    w.appendU8(s.node.type);
    w.appendU8(s.node.instance);
    w.appendU32Le(s.size);
    w.appendU32Le(s.next_offset);
    w.appendU32Le(s.programmed);
    w.appendU16Le(s.free);
    w.appendU16Le(s.chunk);
    w.appendU8(s.erase_done);
    w.appendU8(s.erase_total);
    w.appendU8(s.hold_reason);
    w.appendU32Le(s.error_detail);
    w.appendBytes(s.sha256.data(), s.sha256.size());
    w.appendU8(static_cast<uint8_t>(s.kind));
}

/// False on another length, an unknown state, error or kind, or offsets past the size.
inline bool readStatus(wire::Reader &r, Status &out)
{
    Status s;
    const uint8_t state = r.readU8();
    const uint8_t error = r.readU8();
    s.node = {r.readU8(), r.readU8()};
    s.size = r.readU32Le();
    s.next_offset = r.readU32Le();
    s.programmed = r.readU32Le();
    s.free = r.readU16Le();
    s.chunk = r.readU16Le();
    s.erase_done = r.readU8();
    s.erase_total = r.readU8();
    s.hold_reason = r.readU8();
    s.error_detail = r.readU32Le();
    for (uint8_t &b : s.sha256) {
        b = r.readU8();
    }
    const uint8_t kind = r.readU8();
    if (!r.done() || kind > static_cast<uint8_t>(defs::AuxUpdateKind::Recovery) || state > static_cast<uint8_t>(defs::AuxUpdateState::Error) ||
        error > static_cast<uint8_t>(defs::AuxUpdateError::Chip) || s.next_offset > s.size ||
        s.programmed > s.next_offset) {
        return false;
    }
    s.state = static_cast<defs::AuxUpdateState>(state);
    s.error = static_cast<defs::AuxUpdateError>(error);
    s.kind = static_cast<defs::AuxUpdateKind>(kind);
    out = s;
    return true;
}

/// The aux link an image is built for, from the end of its name
/// (aux_controller/D-20, aux_controller/D-38).
struct ImageLink {
    bool i2c = false;
    uint32_t clock_hz = 0; ///< the I2C clock its timing assumes; 0 where any runs
    bool bootloader = false; ///< the aux's bootloader, which only a recovery takes (aux_controller/D-49)
    bool operator==(const ImageLink &) const = default;

    /// This image is what a job of `kind` writes to an aux on this bus.
    constexpr bool fits(defs::AuxUpdateKind kind, bool bus_is_i2c, uint32_t bus_hz) const
    {
        return bootloader == (kind == defs::AuxUpdateKind::Recovery) && i2c == bus_is_i2c &&
               (clock_hz == 0U || clock_hz == bus_hz);
    }
};

/// `<mcu>_spi`, `<mcu>_i2c` (400 kHz) or `<mcu>_i2c_100khz` for an app,
/// `<mcu>_boot_spi` or `<mcu>_boot_i2c` (either clock) for a bootloader; empty
/// for any other name, which nothing accepts.
constexpr std::optional<ImageLink> imageLink(std::string_view name)
{
    const auto named = [name](std::string_view suffix) { return name.size() > suffix.size() && name.ends_with(suffix); };
    if (named("_boot_spi")) {
        return ImageLink{false, 0, true};
    }
    if (named("_boot_i2c")) {
        return ImageLink{true, 0, true};
    }
    if (named("_spi")) {
        return ImageLink{false, 0};
    }
    if (named("_i2c")) {
        return ImageLink{true, 400'000};
    }
    if (named("_i2c_100khz")) {
        return ImageLink{true, 100'000};
    }
    return std::nullopt;
}

} // namespace drivelink::protocol::aux_update
