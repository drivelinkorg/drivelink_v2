#include "doctest.h"
#include "drivelink/protocol/app_descriptor.hpp"

#include <array>
#include <cstdint>

namespace p = drivelink::protocol;

namespace {
// The descriptor bytes written out by hand: magic, format 2, MCU, board
// (LE), hash (LE), the 32-byte version field at 16 and the 16-byte image
// name at 88. The rest is zero.
constexpr std::array<uint8_t, p::kAppDescriptorBytes> withHeader(uint8_t mcu, uint8_t board_lo, uint8_t board_hi,
                                                                std::array<uint8_t, 4> hash_le)
{
    std::array<uint8_t, p::kAppDescriptorBytes> b{};
    const std::array<uint8_t, 16> header{'D', 'L', 'A', 'P', 'P', 0, '\r', '\n', 2, mcu, board_lo, board_hi,
                                         hash_le[0], hash_le[1], hash_le[2], hash_le[3]};
    for (size_t i = 0; i < header.size(); ++i) { b[i] = header[i]; }
    return b;
}
} // namespace

TEST_CASE("app descriptor placeholder: an S3 image, its version left for the stamping tool") {
    constexpr auto bytes = p::appDescriptorPlaceholder(
        {.mcu_kind = 0x01, .board_id = 0x0102, .hwcaps_hash = 0xA1B2C3D4, .image = "r8-xip"});
    auto expected = withHeader(0x01, 0x02, 0x01, {0xD4, 0xC3, 0xB2, 0xA1});
    const std::array<uint8_t, 6> name{'r', '8', '-', 'x', 'i', 'p'};
    for (size_t i = 0; i < name.size(); ++i) { expected[88 + i] = name[i]; }
    CHECK(bytes == expected);
}

TEST_CASE("app descriptor placeholder: an H723 image with its version compiled in") {
    constexpr auto bytes = p::appDescriptorPlaceholder(
        {.mcu_kind = 0x02, .board_id = 0x0201, .hwcaps_hash = 0x01020304, .version = "0.3.2", .image = "stm32h723"});
    auto expected = withHeader(0x02, 0x01, 0x02, {0x04, 0x03, 0x02, 0x01});
    const std::array<uint8_t, 5> version{'0', '.', '3', '.', '2'};
    for (size_t i = 0; i < version.size(); ++i) { expected[16 + i] = version[i]; }
    const std::array<uint8_t, 9> name{'s', 't', 'm', '3', '2', 'h', '7', '2', '3'};
    for (size_t i = 0; i < name.size(); ++i) { expected[88 + i] = name[i]; }
    CHECK(bytes == expected);
}

TEST_CASE("app descriptor placeholder: a full-length version and name fill their fields") {
    constexpr std::string_view version = "0123456789abcdef0123456789abcde"; // 31 bytes
    constexpr std::string_view image = "abcdefghijklmnop";                  // 16 bytes
    constexpr auto bytes = p::appDescriptorPlaceholder({.mcu_kind = 1, .board_id = 1, .version = version, .image = image});
    for (size_t i = 0; i < version.size(); ++i) { CHECK(bytes[16 + i] == static_cast<uint8_t>(version[i])); }
    CHECK(bytes[16 + 31] == 0); // the version's NUL
    for (size_t i = 0; i < image.size(); ++i) { CHECK(bytes[88 + i] == static_cast<uint8_t>(image[i])); }
}

TEST_CASE("app descriptor placeholder: an over-long version or a bad name leaves the field zero") {
    constexpr auto bytes = p::appDescriptorPlaceholder(
        {.mcu_kind = 1, .board_id = 1, .version = "0123456789abcdef0123456789abcdef", .image = "bad name"});
    for (size_t i = 16; i < p::kAppDescriptorBytes; ++i) { CHECK(bytes[i] == 0); }
}
