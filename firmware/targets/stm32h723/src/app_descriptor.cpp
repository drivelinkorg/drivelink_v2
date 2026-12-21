// The H723 app descriptor (multi_controller/D-116): right after the vector table, inside the
// first 4 KB that findAppDescriptor() scans. The build compiles in the MCU,
// board, capability hash, version and image name; tools/stamp_h723_descriptor.py fills
// the build ID and the ELF SHA-256 in the .bin before it is flashed.

#include "app_descriptor.hpp"

#include <string_view>

#include "drivelink/hwcaps/gen/boards.hpp"

namespace {
namespace hw = drivelink::hwcaps;
namespace protocol = drivelink::protocol;

// The one STM32H723 image (design §6).
constexpr std::string_view kImageName = "stm32h723";
static_assert(protocol::validImageName(kImageName));

constexpr std::string_view kVersion = DRIVELINK_H723_VERSION;
static_assert(!kVersion.empty() && kVersion.size() < 32, "the descriptor holds a 31-byte version");
} // namespace

extern "C" constinit const auto drivelink_app_descriptor
    __attribute__((section(".app_descriptor"), used)) =
        protocol::appDescriptorPlaceholder({.mcu_kind = static_cast<uint8_t>(hw::McuKind::Stm32h723),
                                            .board_id = static_cast<uint16_t>(hw::BoardId::WeactMiniStm32h723),
                                            .hwcaps_hash = hw::kBoardWeactMiniStm32h723Hash,
                                            .version = kVersion,
                                            .image = kImageName});

namespace target_stm32h723 {

bool readAppDescriptor(protocol::AppDescriptor &out)
{
    // Read the flash copy: the stamped fields are not in the compiled constant.
    std::array<uint8_t, protocol::kAppDescriptorBytes> bytes{};
    const volatile uint8_t *flash = drivelink_app_descriptor.data();
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = flash[i];
    }
    return protocol::readAppDescriptor(bytes, out);
}

} // namespace target_stm32h723
