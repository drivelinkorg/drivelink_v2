#pragma once

#include "drivelink/protocol/identity_codec.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include <algorithm>

namespace drivelink::protocol {

inline constexpr std::array<uint8_t, 8> kAppMagic{'D', 'L', 'A', 'P', 'P', 0, '\r', '\n'};
// Format 2 (V6): format 1's 88 bytes followed by the image name.
inline constexpr uint8_t kAppDescriptorVersion = 2;
inline constexpr size_t kAppDescriptorScanBytes = 4096;
inline constexpr size_t kAppDescriptorBytes = 104;
inline constexpr size_t kAppImageNameBytes = kImageNameBytes;
inline constexpr size_t kAppImageNameOffset = 88;

/// Writes `name` into the descriptor's 16-byte field, NUL-padded.
constexpr bool writeImageNameField(std::span<uint8_t, kAppImageNameBytes> field, std::string_view name)
{
    if (!validImageName(name)) { return false; }
    std::ranges::fill(field, 0);
    for (size_t i = 0; i < name.size(); ++i) { field[i] = static_cast<uint8_t>(name[i]); }
    return true;
}

/// What a firmware build compiles into its app descriptor; the rest is
/// stamped into the .bin after the build (the build ID, the ELF SHA-256, and
/// the version when it is empty here).
struct AppDescriptorFields {
    uint8_t mcu_kind = 0;
    uint16_t board_id = 0;
    uint32_t hwcaps_hash = 0;
    /// At most 31 bytes; empty leaves the field for the stamping tool.
    std::string_view version{};
    /// 1 to 16 printable ASCII bytes (`validImageName`).
    std::string_view image{};
};

/// The compiled-in descriptor of a firmware image (format 2): magic, format,
/// MCU, board and capability hash (little-endian), the version and the
/// NUL-padded image name, every other byte zero. Callers check the version
/// length and the image name with a `static_assert` (`validImageName`); a
/// version over 31 bytes or an invalid name leaves its field zero.
constexpr std::array<uint8_t, kAppDescriptorBytes> appDescriptorPlaceholder(const AppDescriptorFields &fields)
{
    constexpr size_t kVersionOffset = 16;
    constexpr size_t kVersionMax = 31;
    std::array<uint8_t, kAppDescriptorBytes> bytes{};
    std::ranges::copy(kAppMagic, bytes.begin());
    bytes[8] = kAppDescriptorVersion;
    bytes[9] = fields.mcu_kind;
    bytes[10] = static_cast<uint8_t>(fields.board_id);
    bytes[11] = static_cast<uint8_t>(fields.board_id >> 8);
    for (size_t i = 0; i < 4; ++i) { bytes[12 + i] = static_cast<uint8_t>(fields.hwcaps_hash >> (8 * i)); }
    if (fields.version.size() <= kVersionMax) {
        for (size_t i = 0; i < fields.version.size(); ++i) {
            bytes[kVersionOffset + i] = static_cast<uint8_t>(fields.version[i]);
        }
    }
    (void)writeImageNameField(std::span<uint8_t, kAppImageNameBytes>(bytes.data() + kAppImageNameOffset, kAppImageNameBytes),
                              fields.image);
    return bytes;
}

struct AppDescriptor {
    uint8_t mcu_kind = 0;
    uint16_t board_id = 0;
    uint32_t hwcaps_hash = 0;
    std::array<char, 33> version{};
    std::array<uint8_t, 8> build_id{};
    Sha256Digest elf_sha256{};
    std::array<char, kAppImageNameBytes + 1> image{};
    std::string_view imageName() const { return image.data(); }
};

inline bool readAppDescriptor(std::span<const uint8_t> bytes, AppDescriptor &out)
{
    if (bytes.size() != kAppDescriptorBytes || !std::ranges::equal(bytes.first(kAppMagic.size()), kAppMagic)) {
        return false;
    }
    wire::Reader reader(bytes.data() + kAppMagic.size(), bytes.size() - kAppMagic.size());
    if (reader.readU8() != kAppDescriptorVersion) { return false; }
    AppDescriptor desc;
    desc.mcu_kind = reader.readU8();
    desc.board_id = reader.readU16Le();
    desc.hwcaps_hash = reader.readU32Le();
    for (size_t i = 0; i < desc.version.size() - 1; ++i) { desc.version[i] = static_cast<char>(reader.readU8()); }
    for (auto &byte : desc.build_id) { byte = reader.readU8(); }
    for (auto &byte : desc.elf_sha256) { byte = reader.readU8(); }
    // The image name, NUL-padded: no byte after the first NUL is set.
    bool padding = false;
    for (size_t i = 0; i < kAppImageNameBytes; ++i) {
        const auto byte = reader.readU8();
        if (padding && byte) { return false; }
        padding = padding || !byte;
        desc.image[i] = static_cast<char>(byte);
    }
    if (!reader.done() || !validImageName(desc.imageName()) || !desc.mcu_kind || !desc.board_id || !desc.version[0] || desc.version[31] ||
        desc.elf_sha256 == Sha256Digest{} || !std::ranges::equal(desc.build_id, std::span(desc.elf_sha256).first<8>())) {
        return false;
    }
    out = desc;
    return true;
}

inline bool findAppDescriptor(std::span<const uint8_t> image, AppDescriptor &out)
{
    const auto prefix = image.first(std::min(image.size(), kAppDescriptorScanBytes));
    const auto first = std::ranges::search(prefix, kAppMagic);
    if (first.empty() || !std::ranges::search(std::ranges::subrange(first.begin() + 1, prefix.end()), kAppMagic).empty()) {
        return false;
    }
    const auto offset = static_cast<size_t>(first.begin() - prefix.begin());
    return prefix.size() - offset >= kAppDescriptorBytes && readAppDescriptor(prefix.subspan(offset, kAppDescriptorBytes), out);
}

/// Streaming equivalent of `findAppDescriptor()` over sequential WRITE chunks
/// in the first `kAppDescriptorScanBytes` bytes, avoiding a 4 KiB scratch buffer.
class AppDescriptorScanner {
public:
    void reset() noexcept
    {
        m_pos = 0;
        m_match = 0;
        m_magic_count = 0;
        m_desc_len = 0;
        m_desc_buf.fill(0);
    }

    void update(std::span<const uint8_t> bytes) noexcept
    {
        static_assert([]() constexpr {
            for (size_t i = 1; i < kAppMagic.size(); ++i) {
                if (kAppMagic[i] == kAppMagic[0]) { return false; }
            }
            return true;
        }());
        if (m_pos >= kAppDescriptorScanBytes || bytes.empty()) { return; }
        const size_t n = std::min(bytes.size(), kAppDescriptorScanBytes - m_pos);
        for (const uint8_t b : bytes.first(n)) {
            ++m_pos;
            if (m_magic_count == 1U && m_desc_len < kAppDescriptorBytes) {
                m_desc_buf[m_desc_len++] = b;
            }
            if (b == kAppMagic[m_match]) {
                if (++m_match == kAppMagic.size()) {
                    m_match = 0;
                    if (m_magic_count < 2U) { ++m_magic_count; }
                    if (m_magic_count == 1U) {
                        std::ranges::copy(kAppMagic, m_desc_buf.begin());
                        m_desc_len = static_cast<uint8_t>(kAppMagic.size());
                    }
                }
            } else {
                m_match = (b == kAppMagic[0]) ? 1U : 0U;
            }
        }
    }

    bool finish(AppDescriptor &out) const noexcept
    {
        return m_magic_count == 1U && m_desc_len == kAppDescriptorBytes && readAppDescriptor(m_desc_buf, out);
    }

private:
    uint16_t m_pos = 0;
    uint8_t m_match = 0;
    uint8_t m_magic_count = 0;
    uint8_t m_desc_len = 0;
    std::array<uint8_t, kAppDescriptorBytes> m_desc_buf{};
};

} // namespace drivelink::protocol
