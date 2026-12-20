#include "doctest.h"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/app_descriptor.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace hw = drivelink::hwcaps;
namespace p = drivelink::protocol;

namespace {
// The descriptor bytes written out by hand: magic, format 2, MCU, board
// (LE), hash (LE), the 32-byte version field at 16 and the 16-byte image
// name at 88. The rest is zero.
constexpr std::array<uint8_t, p::kAppDescriptorBytes> expectedBytes(uint8_t mcu, uint8_t board_lo, uint8_t board_hi,
                                                                   uint32_t hash, std::string_view version,
                                                                   std::string_view image)
{
    std::array<uint8_t, p::kAppDescriptorBytes> b{};
    const std::array<uint8_t, 16> header{'D', 'L', 'A', 'P', 'P', 0, '\r', '\n', 2, mcu, board_lo, board_hi,
                                         static_cast<uint8_t>(hash), static_cast<uint8_t>(hash >> 8),
                                         static_cast<uint8_t>(hash >> 16), static_cast<uint8_t>(hash >> 24)};
    for (size_t i = 0; i < header.size(); ++i) { b[i] = header[i]; }
    for (size_t i = 0; i < version.size(); ++i) { b[16 + i] = static_cast<uint8_t>(version[i]); }
    for (size_t i = 0; i < image.size(); ++i) { b[88 + i] = static_cast<uint8_t>(image[i]); }
    return b;
}

// The two boards' registry IDs, as the descriptor bytes below write them.
static_assert(static_cast<uint8_t>(hw::McuKind::Esp32s3) == 0x01 &&
              static_cast<uint16_t>(hw::BoardId::Esp32s3Devkit) == 0x0001);
static_assert(static_cast<uint8_t>(hw::McuKind::Stm32h723) == 0x03 &&
              static_cast<uint16_t>(hw::BoardId::WeactMiniStm32h723) == 0x0004);

// A board's fields, as the target's app_descriptor.cpp passes them. The
// capability hash is generated from the board's hwcaps file, so the
// expected bytes read it from there too.
constexpr p::AppDescriptorFields boardFields(hw::McuKind mcu, hw::BoardId board, uint32_t hash,
                                             std::string_view version, std::string_view image)
{
    return {static_cast<uint8_t>(mcu), static_cast<uint16_t>(board), hash, version, image};
}
} // namespace

TEST_CASE("app descriptor placeholder: the S3 devkit r8-xip image, its version left for the stamping tool") {
    constexpr auto bytes = p::appDescriptorPlaceholder(
        boardFields(hw::McuKind::Esp32s3, hw::BoardId::Esp32s3Devkit, hw::kBoardEsp32s3DevkitHash, {}, "esp32s3-r8-xip"));
    CHECK(bytes == expectedBytes(0x01, 0x01, 0x00, hw::kBoardEsp32s3DevkitHash, {}, "esp32s3-r8-xip"));
}

TEST_CASE("app descriptor placeholder: the WeAct H723 image with its version compiled in") {
    constexpr auto bytes = p::appDescriptorPlaceholder(boardFields(
        hw::McuKind::Stm32h723, hw::BoardId::WeactMiniStm32h723, hw::kBoardWeactMiniStm32h723Hash, "0.3.2", "stm32h723"));
    CHECK(bytes == expectedBytes(0x03, 0x04, 0x00, hw::kBoardWeactMiniStm32h723Hash, "0.3.2", "stm32h723"));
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
