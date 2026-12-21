#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "sdkconfig.h"

#include <string_view>

namespace {
namespace hw = drivelink::hwcaps;
namespace protocol = drivelink::protocol;

// The image name comes from this configuration (sdkconfig.defaults or its fragment).
constexpr std::string_view kImageName = CONFIG_DRIVELINK_IMAGE_NAME;
static_assert(protocol::validImageName(kImageName), "CONFIG_DRIVELINK_IMAGE_NAME: 1 to 16 printable ASCII bytes");
} // namespace

// ESP-IDF puts this immediately after esp_app_desc_t in the first image segment.
// stamp_app_descriptor.py fills the version and ELF-derived fields in the .bin;
// the magic, format, MCU, board, hash and image name are compiled in.
extern "C" constinit const auto drivelink_app_descriptor __attribute__((section(".rodata_custom_desc"))) =
    protocol::appDescriptorPlaceholder({.mcu_kind = static_cast<uint8_t>(hw::McuKind::Esp32s3),
                                        .board_id = static_cast<uint16_t>(hw::BoardId::Esp32s3Devkit),
                                        .hwcaps_hash = hw::kBoardEsp32s3DevkitHash,
                                        .image = kImageName});
