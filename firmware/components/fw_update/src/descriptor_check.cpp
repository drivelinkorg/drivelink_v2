#include "fw_update/descriptor_check.hpp"

#include <algorithm>

namespace fw_update {

using drivelink::protocol::AppDescriptor;
using drivelink::protocol::AppDescriptorScanner;
using drivelink::protocol::kAppDescriptorScanBytes;

bool scanDescriptor(ImageReader& image, uint32_t size, std::span<uint8_t> scratch, AppDescriptor& out) {
    if (scratch.empty()) {
        return false;
    }
    AppDescriptorScanner scanner;
    scanner.reset();
    const uint32_t limit = std::min<uint32_t>(kAppDescriptorScanBytes, size);
    for (uint32_t offset = 0; offset < limit;) {
        const auto chunk = scratch.first(std::min<size_t>(scratch.size(), limit - offset));
        if (!image.read(offset, chunk)) {
            return false;
        }
        scanner.update(chunk);
        offset += static_cast<uint32_t>(chunk.size());
    }
    return scanner.finish(out);
}

TargetCheck checkTarget(ImageReader& image, uint32_t size, std::span<uint8_t> scratch, uint8_t mcu_kind,
                        uint16_t board_id, AppDescriptor& out) {
    if (!scanDescriptor(image, size, scratch, out)) {
        return TargetCheck::NoDescriptor;
    }
    if (out.mcu_kind != mcu_kind) {
        return TargetCheck::WrongMcu;
    }
    return out.board_id == board_id ? TargetCheck::Ok : TargetCheck::WrongBoard;
}

}  // namespace fw_update
