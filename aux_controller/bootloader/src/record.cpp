#include "drivelink/aux_bootloader/record.hpp"

#include <algorithm>

#include "drivelink/protocol/wire_codec.hpp"
#include "fw_update/crc32.hpp"

namespace drivelink::aux_bootloader {
namespace {

constexpr size_t kCrcOffset = kRecordBytes - 4U;

bool erased(std::span<const uint8_t> bytes)
{
    return std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0xFFU; });
}

} // namespace

std::array<uint8_t, kRecordBytes> encodeRecord(const ImageRecord &record)
{
    std::array<uint8_t, kRecordBytes> bytes{};
    protocol::wire::Writer w(bytes.data(), bytes.size());
    w.appendU32Le(kRecordMagic);
    w.appendU8(kRecordFormat);
    w.appendU8(0);
    w.appendU8(0);
    w.appendU8(0);
    w.appendU32Le(record.size);
    w.appendBytes(record.sha256.data(), record.sha256.size());
    w.appendU32Le(fw_update::crc32(std::span(bytes).first(kCrcOffset)));
    return bytes;
}

bool decodeRecord(std::span<const uint8_t, kRecordBytes> bytes, ImageRecord &out)
{
    protocol::wire::Reader r(bytes.data(), bytes.size());
    const uint32_t magic = r.readU32Le();
    const uint8_t format = r.readU8();
    const uint8_t pad[3] = {r.readU8(), r.readU8(), r.readU8()};
    ImageRecord rec;
    rec.size = r.readU32Le();
    for (auto &b : rec.sha256) {
        b = r.readU8();
    }
    const uint32_t crc = r.readU32Le();
    if (!r.done() || magic != kRecordMagic || format != kRecordFormat || pad[0] != 0U || pad[1] != 0U ||
        pad[2] != 0U || crc != fw_update::crc32(bytes.first(kCrcOffset))) {
        return false;
    }
    out = rec;
    return true;
}

RecordState RecordLog::load(ImageRecord &newest)
{
    // The next record goes after the last slot in use, so a slot left free
    // before a damaged one (an erase cut short) is never written.
    RecordState state = RecordState::None;
    m_next = 0;
    std::array<uint8_t, kRecordBytes> slot{};
    for (uint32_t offset = 0; offset < capacity(); offset += kRecordBytes) {
        if (!m_flash.read(offset, slot)) {
            m_next = capacity();
            return RecordState::None;
        }
        if (erased(slot)) {
            continue;
        }
        m_next = offset + kRecordBytes;
        ImageRecord rec;
        if (decodeRecord(slot, rec)) {
            newest = rec;
            state = rec.size == 0U ? RecordState::Invalidated : RecordState::Valid;
        }
    }
    return state;
}

bool RecordLog::append(const ImageRecord &record)
{
    if (full()) {
        return false;
    }
    const auto bytes = encodeRecord(record);
    const uint32_t offset = m_next;
    m_next += kRecordBytes;
    return m_flash.program(offset, bytes);
}

} // namespace drivelink::aux_bootloader
