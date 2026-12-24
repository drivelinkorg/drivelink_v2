// The F411 image descriptor (aux_controller/D-30): right after the vector table, inside the
// first 4 KB the bootloader's check scans. The bootloader image has one too,
// for a recovery (aux_controller/D-49). The build compiles in the MCU,
// the board of the image's link, its capability hash, the version and the
// image name; tools/stamp_h723_descriptor.py (--mcu stm32f411) fills the
// build ID and the ELF SHA-256 in the .bin before it is flashed or sent.

#include <string_view>

#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/app_descriptor.hpp"

#if !defined(DRIVELINK_F411_LINK_IMAGE) || !defined(DRIVELINK_F411_IMAGE_NAME)
#error "CMakeLists.txt names the image's link and image name"
#endif

namespace {

/// The descriptor's compiled-in fields. The SPI images run the SPI board,
/// the I2C ones (400 and 100 kHz) the I2C board: the bootloader of each bus
/// takes only its own (boot_spi, boot_i2c).
constexpr drivelink::protocol::AppDescriptorFields fields()
{
    using drivelink::hwcaps::BoardId;
    const bool spi = DRIVELINK_F411_LINK_IMAGE == 0;
    drivelink::protocol::AppDescriptorFields f;
    f.mcu_kind = static_cast<uint8_t>(drivelink::hwcaps::McuKind::Stm32f411);
    f.board_id = static_cast<uint16_t>(spi ? BoardId::WeactBlackpillF411AuxSpi : BoardId::WeactBlackpillF411AuxI2c);
    f.hwcaps_hash = spi ? drivelink::hwcaps::kBoardWeactBlackpillF411AuxSpiHash
                        : drivelink::hwcaps::kBoardWeactBlackpillF411AuxI2cHash;
    f.version = DRIVELINK_F411_VERSION;
    f.image = DRIVELINK_F411_IMAGE_NAME;
    return f;
}

static_assert(drivelink::protocol::validImageName(fields().image));
static_assert(!fields().version.empty() && fields().version.size() < 32, "the descriptor holds a 31-byte version");

} // namespace

extern "C" constinit const auto drivelink_app_descriptor __attribute__((section(".app_descriptor"), used)) =
    drivelink::protocol::appDescriptorPlaceholder(fields());
