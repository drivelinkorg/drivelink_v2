#include "drivelink/protocol/aux_link/update.hpp"

#include "drivelink/protocol/wire_codec.hpp"

namespace drivelink::protocol::aux_link {
namespace {

size_t finish(const wire::Writer &w) { return w.ok() ? w.size() : 0U; }

bool reportValid(const UpdateReport &r)
{
    return isUpdateStatus(static_cast<uint8_t>(r.status)) && isUpdateState(static_cast<uint8_t>(r.state)) &&
           isHoldReason(static_cast<uint8_t>(r.hold_reason)) && isUpdateError(static_cast<uint8_t>(r.error));
}

} // namespace

size_t encodeUpdateBegin(const UpdateBegin &begin, uint8_t *out, size_t capacity)
{
    if (out == nullptr || begin.size == 0U) {
        return 0;
    }
    wire::Writer w(out, capacity);
    w.appendU32Le(begin.size);
    w.appendBytes(begin.sha256.data(), begin.sha256.size());
    return finish(w);
}

bool decodeUpdateBegin(const uint8_t *data, size_t len, UpdateBegin &begin)
{
    wire::Reader r(data, len);
    UpdateBegin b;
    b.size = r.readU32Le();
    for (auto &byte : b.sha256) {
        byte = r.readU8();
    }
    if (!r.done() || b.size == 0U) {
        return false;
    }
    begin = b;
    return true;
}

size_t encodeUpdateWrite(uint32_t offset, const uint8_t *bytes, size_t len, uint8_t *out, size_t capacity)
{
    if (out == nullptr || bytes == nullptr || len == 0U || len > kMaxUpdateWriteBytes) {
        return 0;
    }
    wire::Writer w(out, capacity);
    w.appendU32Le(offset);
    w.appendBytes(bytes, len);
    return finish(w);
}

bool decodeUpdateWrite(const uint8_t *data, size_t len, UpdateWrite &write)
{
    if (data == nullptr || len < 5U || len > kMaxMessageBytes) {
        return false;
    }
    wire::Reader r(data, 4);
    write.offset = r.readU32Le();
    write.bytes = data + 4;
    write.len = len - 4U;
    return true;
}

size_t encodeUpdateAck(const UpdateAck &ack, uint8_t *out, size_t capacity)
{
    if (capacity < kUpdateAckBytes || encodeUpdateResult(ack.status, out, capacity) != 1U) {
        return 0;
    }
    wire::Writer w(out + 1, capacity - 1U);
    w.appendU32Le(ack.next_offset);
    return w.ok() ? kUpdateAckBytes : 0U;
}

bool decodeUpdateAck(const uint8_t *data, size_t len, UpdateAck &ack)
{
    UpdateStatus status = UpdateStatus::Accepted;
    if (len != kUpdateAckBytes || !decodeUpdateResult(data, 1, status)) {
        return false;
    }
    wire::Reader r(data + 1, len - 1U);
    ack = {status, r.readU32Le()};
    return true;
}

size_t encodeUpdateResult(UpdateStatus status, uint8_t *out, size_t capacity)
{
    if (out == nullptr || capacity < 1U || !isUpdateStatus(static_cast<uint8_t>(status))) {
        return 0;
    }
    out[0] = static_cast<uint8_t>(status);
    return 1;
}

bool decodeUpdateResult(const uint8_t *data, size_t len, UpdateStatus &status)
{
    if (data == nullptr || len != 1U || !isUpdateStatus(data[0])) {
        return false;
    }
    status = static_cast<UpdateStatus>(data[0]);
    return true;
}

size_t encodeUpdateReport(const UpdateReport &report, uint8_t *out, size_t capacity)
{
    if (out == nullptr || !reportValid(report)) {
        return 0;
    }
    wire::Writer w(out, capacity);
    w.appendU8(static_cast<uint8_t>(report.status));
    w.appendU8(static_cast<uint8_t>(report.state));
    w.appendU8(static_cast<uint8_t>(report.hold_reason));
    w.appendU32Le(report.size);
    w.appendU32Le(report.next_offset);
    w.appendU8(report.erase_done);
    w.appendU8(report.erase_total);
    w.appendU8(static_cast<uint8_t>(report.error));
    w.appendU32Le(report.flash_sr);
    return finish(w);
}

bool decodeUpdateReport(const uint8_t *data, size_t len, UpdateReport &report)
{
    wire::Reader r(data, len);
    UpdateReport p;
    p.status = static_cast<UpdateStatus>(r.readU8());
    p.state = static_cast<UpdateState>(r.readU8());
    p.hold_reason = static_cast<HoldReason>(r.readU8());
    p.size = r.readU32Le();
    p.next_offset = r.readU32Le();
    p.erase_done = r.readU8();
    p.erase_total = r.readU8();
    p.error = static_cast<UpdateError>(r.readU8());
    p.flash_sr = r.readU32Le();
    if (!r.done() || !reportValid(p)) {
        return false;
    }
    report = p;
    return true;
}

} // namespace drivelink::protocol::aux_link
