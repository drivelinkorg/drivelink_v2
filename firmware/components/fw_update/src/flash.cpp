#include "fw_update/flash.hpp"

#include "fw_update/crc32.hpp"

#include <algorithm>
#include <array>

namespace fw_update {

bool AppFlash::crc32(uint32_t size, uint32_t& out) {
    if (size > capacity()) {
        return false;
    }
    std::array<uint8_t, 256> chunk{};
    uint32_t state = kCrc32Init;
    for (uint32_t offset = 0; offset < size;) {
        const uint32_t n = std::min<uint32_t>(chunk.size(), size - offset);
        if (!read(offset, std::span(chunk).first(n))) {
            return false;
        }
        state = crc32Update(state, std::span(chunk).first(n));
        offset += n;
    }
    out = crc32Final(state);
    return true;
}

bool SectoredFlash::eraseSector(uint32_t index) {
    if (!startErase(index)) {
        return false;
    }
    EraseState state = EraseState::Busy;
    while (state == EraseState::Busy) {
        state = pollErase();
    }
    return state == EraseState::Done;
}

}  // namespace fw_update
