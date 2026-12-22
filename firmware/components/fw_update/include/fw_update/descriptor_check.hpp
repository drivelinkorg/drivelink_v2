#pragma once

/// The app descriptor target check that both loaders run before they accept
/// an image (aux_controller/D-30): the H723 loader's update engine and the aux F411
/// bootloader. It scans the image's first kAppDescriptorScanBytes for the one
/// DriveLink app descriptor (protocol/app_descriptor.hpp) and checks its MCU
/// kind and board ID against the loader's own.

#include "drivelink/protocol/app_descriptor.hpp"

#include <cstdint>
#include <span>

namespace fw_update {

/// Reads an image a chunk at a time (app flash, an external store).
class ImageReader {
public:
    virtual bool read(uint32_t offset, std::span<uint8_t> out) = 0;

protected:
    ~ImageReader() = default;
};

/// What checkTarget() finds, in the order it checks.
enum class TargetCheck : uint8_t {
    Ok = 0,
    NoDescriptor, ///< a read error, or not exactly one valid descriptor in the first 4 KB
    WrongMcu,     ///< built for another MCU kind
    WrongBoard,   ///< built for another board
};

/// The descriptor in [0, min(size, 4 KB)) of `image`, read through `scratch`
/// (any nonzero size). False on a read error or no single valid descriptor.
bool scanDescriptor(ImageReader& image, uint32_t size, std::span<uint8_t> scratch,
                    drivelink::protocol::AppDescriptor& out);

/// scanDescriptor(), then the MCU kind and the board ID. `out` holds the
/// descriptor whenever one was found.
TargetCheck checkTarget(ImageReader& image, uint32_t size, std::span<uint8_t> scratch, uint8_t mcu_kind,
                        uint16_t board_id, drivelink::protocol::AppDescriptor& out);

}  // namespace fw_update
