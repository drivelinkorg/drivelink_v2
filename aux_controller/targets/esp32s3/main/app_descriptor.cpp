// The DriveLink descriptor of an ESP32-S3 aux image (distribution/D-31): data that lets a
// file show its board and bus. Nothing in the aux reads it.

#include <string_view>

#include "boards/devkit.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "sdkconfig.h"

namespace {
namespace hw = drivelink::hwcaps;
namespace protocol = drivelink::protocol;

// The names say the link, as the F411's do (protocol::aux_update::imageLink).
#if CONFIG_AUX_S3_BOARD_DEVKIT_I2C
constexpr hw::BoardId kBoard = hw::BoardId::Esp32s3AuxDevkitI2c;
constexpr uint32_t kBoardHash = hw::kBoardEsp32s3AuxDevkitI2cHash;
// Any other clock of the Kconfig range is a build of one's own, which stands for no known link.
constexpr std::string_view kImageName = CONFIG_AUX_S3_I2C_CLOCK_HZ == aux_s3::devkit::kI2cMaxClockHz ? "s3aux_i2c"
    : CONFIG_AUX_S3_I2C_CLOCK_HZ == aux_s3::devkit::kI2cMinClockHz                                   ? "s3aux_i2c_100khz"
                                                                                                     : "s3aux_i2c_custom";
#else
constexpr hw::BoardId kBoard = hw::BoardId::Esp32s3AuxDevkitSpi;
constexpr uint32_t kBoardHash = hw::kBoardEsp32s3AuxDevkitSpiHash;
constexpr std::string_view kImageName = "s3aux_spi";
#endif
static_assert(protocol::validImageName(kImageName));
} // namespace

// ESP-IDF puts this right after esp_app_desc_t in the first image segment, and
// tools/stamp_app_descriptor.py fills the version and the ELF-derived fields in the .bin.
extern "C" constinit const auto drivelink_app_descriptor __attribute__((section(".rodata_custom_desc"))) =
    protocol::appDescriptorPlaceholder({.mcu_kind = static_cast<uint8_t>(hw::McuKind::Esp32s3),
                                        .board_id = static_cast<uint16_t>(kBoard),
                                        .hwcaps_hash = kBoardHash,
                                        .image = kImageName});
