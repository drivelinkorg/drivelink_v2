#include "drivelink/aux_bootloader/shared_block.hpp"

#include <array>

#include "fw_update/crc32.hpp"

namespace drivelink::aux_bootloader {
namespace {

uint32_t handoffCrc(const Handoff &h)
{
    const std::array<uint32_t, 6> words{h.magic, h.rcc_csr, h.flags, h.sha_us, h.image_size, h.version};
    std::array<uint8_t, words.size() * 4U> bytes{};
    for (size_t i = 0; i < words.size(); ++i) {
        for (size_t b = 0; b < 4U; ++b) {
            bytes[i * 4U + b] = static_cast<uint8_t>(words[i] >> (8U * b));
        }
    }
    return fw_update::crc32Final(fw_update::crc32Update(fw_update::kCrc32Init, bytes));
}

bool isRequest(uint32_t value)
{
    return value == static_cast<uint32_t>(Request::Enter) || value == static_cast<uint32_t>(Request::Launch);
}

} // namespace

void setRequest(SharedBlock &block, Request request)
{
    block.request = static_cast<uint32_t>(request);
    block.request_check = ~static_cast<uint32_t>(request);
}

Request takeRequest(SharedBlock &block)
{
    const uint32_t value = block.request;
    const bool valid = isRequest(value) && block.request_check == ~value;
    setRequest(block, Request::None);
    return valid ? static_cast<Request>(value) : Request::None;
}

void writeHandoff(SharedBlock &block, const Handoff &handoff)
{
    Handoff h = handoff;
    h.magic = kHandoffMagic;
    h.crc = handoffCrc(h);
    block.handoff = h;
}

bool readHandoff(const SharedBlock &block, Handoff &out)
{
    const Handoff h = block.handoff;
    if (h.magic != kHandoffMagic || h.crc != handoffCrc(h)) {
        return false;
    }
    out = h;
    return true;
}

void clearHandoff(SharedBlock &block) { block.handoff = Handoff{}; }

} // namespace drivelink::aux_bootloader
