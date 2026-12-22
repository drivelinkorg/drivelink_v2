#include "drivelink/aux_bootloader/updater.hpp"

#include <algorithm>
#include <iterator>

#include "drivelink/aux_bootloader/boot_decision.hpp"
#include "fw_update/descriptor_check.hpp"

namespace drivelink::aux_bootloader {
namespace {

using aux_common::ProgramAnswer;
using link::UpdateState;
using link::UpdateStatus;

/// The app region as the shared descriptor check's reader.
class FlashReader final : public fw_update::ImageReader {
public:
    explicit FlashReader(fw_update::AppFlash &flash) : m_flash(flash) {}
    bool read(uint32_t offset, std::span<uint8_t> out) override { return m_flash.read(offset, out); }

private:
    fw_update::AppFlash &m_flash;
};

/// How many of the region's sectors, from its first, `size` bytes need.
uint32_t sectorsFor(const fw_update::SectoredFlash &flash, uint32_t size)
{
    uint32_t n = 0;
    while (n < flash.sectorCount() && flash.sectorStart(n) < size) {
        ++n;
    }
    return n;
}

/// Read [offset, offset + len) of `flash` through `scratch`, handing each
/// piece and its place to `use` (false stops). False on a read error too.
template <typename Use>
bool eachPiece(fw_update::AppFlash &flash, uint32_t offset, uint32_t len, std::span<uint8_t> scratch, Use use)
{
    uint32_t done = 0;
    while (done < len) {
        const uint32_t n = std::min(static_cast<uint32_t>(scratch.size()), len - done);
        const std::span<uint8_t> piece = scratch.first(n);
        if (!flash.read(offset + done, piece) || !use(piece, done)) {
            return false;
        }
        done += n;
    }
    return true;
}

} // namespace

bool imageSha256(fw_update::AppFlash &flash, uint32_t size, std::span<uint8_t> scratch, protocol::Sha256Digest &out)
{
    if (scratch.empty() || size > flash.capacity()) {
        return false;
    }
    protocol::Sha256 sha;
    const bool read = eachPiece(flash, 0, size, scratch, [&sha](std::span<const uint8_t> piece, uint32_t) {
        sha.update(piece);
        return true;
    });
    out = sha.final();
    return read;
}

Updater::Updater(fw_update::SectoredFlash &app, fw_update::SectoredFlash &records, const UpdaterConfig &config,
                 BootActions &actions)
    : m_app(app), m_records(records), m_log(records), m_config(config), m_actions(actions)
{
}

RecordState Updater::loadRecord(ImageRecord &newest)
{
    m_record = m_log.load(newest);
    return m_record;
}

link::HoldReason Updater::checkImage()
{
    ImageRecord newest;
    m_record = m_log.load(newest);
    protocol::Sha256Digest sha{};
    const bool image_ok = m_record == RecordState::Valid && imageSha256(m_app, newest.size, m_scratch, sha) &&
                          sha == newest.sha256 && vectorValid();
    return imageDecision(m_record, image_ok);
}

bool Updater::vectorValid()
{
    std::array<uint8_t, 8> table{};
    if (!m_app.read(0, table)) {
        return false;
    }
    const auto word = [&table](size_t at) {
        return static_cast<uint32_t>(table[at]) | static_cast<uint32_t>(table[at + 1U]) << 8 |
               static_cast<uint32_t>(table[at + 2U]) << 16 | static_cast<uint32_t>(table[at + 3U]) << 24;
    };
    return m_actions.vectorValid(word(0), word(4));
}

void Updater::hold(link::HoldReason reason, TimeUs now)
{
    m_report.hold_reason = reason;
    m_window_start = now;
}

ProgramAnswer Updater::handle(uint8_t request_id, const uint8_t *body, size_t len, std::span<uint8_t> out,
                              TimeUs /*now*/)
{
    link::UpdateBegin begin_req;
    link::UpdateWrite write_req;
    bool well_formed = false;
    switch (request_id) {
    case link::msg::kUpdateBeginRequest:
        well_formed = link::decodeUpdateBegin(body, len, begin_req);
        break;
    case link::msg::kUpdateWriteRequest:
        well_formed = link::decodeUpdateWrite(body, len, write_req);
        break;
    case link::msg::kEnterBootloaderRequest:
    case link::msg::kUpdateFinishRequest:
    case link::msg::kUpdateStatusRequest:
    case link::msg::kBootAppRequest:
        well_formed = link::decodeEmptyRequest(body, len);
        break;
    default:
        return ProgramAnswer::reject(link::RejectReason::WrongState);
    }
    if (!well_formed) {
        return ProgramAnswer::reject(link::RejectReason::Malformed);
    }
    if (m_report.hold_reason == link::HoldReason::Window && request_id != link::msg::kUpdateStatusRequest) {
        // DriveLink asked it to stay (ENTER_BOOTLOADER, or an update begun
        // without it): the window no longer starts the app.
        m_report.hold_reason = link::HoldReason::Requested;
    }

    UpdateStatus status = UpdateStatus::Busy;
    switch (request_id) {
    case link::msg::kEnterBootloaderRequest:
        return ProgramAnswer::respond(0);
    case link::msg::kUpdateStatusRequest:
        return ProgramAnswer::respond(link::encodeUpdateReport(m_report, out.data(), out.size()));
    case link::msg::kUpdateBeginRequest:
        status = busy() ? UpdateStatus::Busy : begin(begin_req);
        return ProgramAnswer::respond(link::encodeUpdateAck({status, m_report.next_offset}, out.data(), out.size()));
    case link::msg::kUpdateWriteRequest:
        status = busy() ? UpdateStatus::Busy : write(write_req);
        return ProgramAnswer::respond(link::encodeUpdateAck({status, m_report.next_offset}, out.data(), out.size()));
    case link::msg::kUpdateFinishRequest:
        status = busy() ? UpdateStatus::Busy : finish();
        break;
    default: // BOOT_APP
        status = busy() ? UpdateStatus::Busy : (m_record == RecordState::Valid ? UpdateStatus::Accepted : UpdateStatus::State);
        break;
    }
    const bool restart = request_id == link::msg::kBootAppRequest && status == UpdateStatus::Accepted;
    return ProgramAnswer::respond(link::encodeUpdateResult(status, out.data(), out.size()), restart);
}

void Updater::responseDelivered(uint8_t request_id, TimeUs /*now*/)
{
    if (request_id == link::msg::kBootAppRequest) {
        m_actions.restart();
    }
}

UpdateStatus Updater::begin(const link::UpdateBegin &req)
{
    if (req.size > m_app.capacity()) {
        return UpdateStatus::Image;
    }
    if (m_report.state == UpdateState::Receiving && req.size == m_report.size && req.sha256 == m_target) {
        return UpdateStatus::Accepted; // resume at next_offset
    }
    m_target = req.sha256;
    m_report.state = UpdateState::Erasing;
    m_report.size = req.size;
    m_report.next_offset = 0;
    m_report.erase_done = 0;
    m_report.erase_total = static_cast<uint8_t>(sectorsFor(m_app, req.size));
    m_report.error = link::UpdateError::None;
    m_report.flash_sr = 0;
    m_programmed = 0;
    m_erase_started = false;
    m_step = Step::Invalidate;
    return UpdateStatus::Accepted;
}

UpdateStatus Updater::write(const link::UpdateWrite &req)
{
    if (m_report.state != UpdateState::Receiving) {
        return UpdateStatus::State;
    }
    const uint32_t next = m_report.next_offset;
    const uint64_t end = uint64_t{req.offset} + req.len;
    if (req.offset < next && end <= next) {
        // A resend of bytes already taken (its answer was lost): acknowledged
        // only if they match what was programmed.
        const uint8_t *sent = req.bytes;
        const bool same = eachPiece(m_app, req.offset, static_cast<uint32_t>(req.len), m_scratch,
                                    [sent](std::span<const uint8_t> piece, uint32_t at) {
                                        return std::equal(piece.begin(), piece.end(), sent + at);
                                    });
        return same ? UpdateStatus::Accepted : UpdateStatus::Offset;
    }
    const bool last = end == m_report.size;
    if (req.offset != next || end > m_report.size || (!last && req.len % 4U != 0U)) {
        return UpdateStatus::Offset;
    }
    std::copy_n(req.bytes, req.len, m_write.begin());
    m_write_len = static_cast<uint32_t>(req.len);
    while (m_write_len % 4U != 0U) {
        m_write[m_write_len++] = 0xFF; // the image's last bytes, padded to a word
    }
    m_write_pos = 0;
    m_report.next_offset = static_cast<uint32_t>(end);
    m_report.state = UpdateState::Programming;
    m_step = Step::Program;
    return UpdateStatus::Accepted;
}

UpdateStatus Updater::finish()
{
    if (m_report.state == UpdateState::Installed) {
        return UpdateStatus::Accepted; // a resend after the checks passed
    }
    if (m_report.state != UpdateState::Receiving) {
        return UpdateStatus::State;
    }
    if (m_report.next_offset != m_report.size) {
        return UpdateStatus::Offset;
    }
    m_sha = protocol::Sha256{};
    m_hash_pos = 0;
    m_report.state = UpdateState::Verifying;
    m_step = Step::Hash;
    return UpdateStatus::Accepted;
}

void Updater::poll(TimeUs now)
{
    using StepFn = void (Updater::*)();
    static constexpr StepFn kSteps[] = {
        nullptr, // None
        &Updater::stepInvalidate, &Updater::stepRecordErase, &Updater::stepAppErase, &Updater::stepProgram,
        &Updater::stepHash,       &Updater::stepDescribe,    &Updater::stepRecord,
    };
    static_assert(std::size(kSteps) == static_cast<size_t>(Step::Record) + 1U);
    if (m_step != Step::None) {
        (this->*kSteps[static_cast<size_t>(m_step)])();
    } else if (m_report.hold_reason == link::HoldReason::Window &&
               aux_common::hasElapsed(now, m_window_start, kWindowUs)) {
        m_report.hold_reason = link::HoldReason::None;
        m_actions.launch();
    }
}

void Updater::fail(link::UpdateError error, uint32_t flash_sr)
{
    m_report.state = UpdateState::Error;
    m_report.error = error;
    m_report.flash_sr = flash_sr;
    m_step = Step::None;
}

void Updater::eraseRecords(Step after)
{
    if (!m_records.startErase(0)) {
        fail(link::UpdateError::Flash, m_records.errorFlags());
        return;
    }
    m_after = after;
    m_step = Step::RecordErase;
}

void Updater::stepInvalidate()
{
    if (m_record == RecordState::Invalidated) {
        m_step = Step::AppErase; // an earlier update already marked it
        return;
    }
    if (m_log.full()) {
        eraseRecords(Step::Invalidate);
        return;
    }
    if (!m_log.append(ImageRecord{})) {
        fail(link::UpdateError::Flash, m_records.errorFlags());
        return;
    }
    m_record = RecordState::Invalidated;
    m_step = Step::AppErase;
}

void Updater::stepRecordErase()
{
    switch (m_records.pollErase()) {
    case fw_update::SectoredFlash::EraseState::Busy:
        return;
    case fw_update::SectoredFlash::EraseState::Done: {
        ImageRecord newest;
        m_record = m_log.load(newest);
        if (m_log.full()) {
            // The sector still doesn't read erased: don't wear it out in a
            // loop. A new UPDATE_BEGIN tries again.
            fail(link::UpdateError::Flash, m_records.errorFlags());
            return;
        }
        m_step = m_after;
        return;
    }
    case fw_update::SectoredFlash::EraseState::Failed:
    case fw_update::SectoredFlash::EraseState::Idle:
        fail(link::UpdateError::Flash, m_records.errorFlags());
        return;
    }
}

void Updater::stepAppErase()
{
    if (m_report.erase_done == m_report.erase_total) {
        m_report.state = UpdateState::Receiving;
        m_step = Step::None;
        return;
    }
    if (!m_erase_started) {
        if (!m_app.startErase(m_report.erase_done)) {
            fail(link::UpdateError::Flash, m_app.errorFlags());
            return;
        }
        m_erase_started = true;
        return;
    }
    switch (m_app.pollErase()) {
    case fw_update::SectoredFlash::EraseState::Busy:
        return;
    case fw_update::SectoredFlash::EraseState::Done:
        m_erase_started = false;
        ++m_report.erase_done;
        return;
    case fw_update::SectoredFlash::EraseState::Failed:
    case fw_update::SectoredFlash::EraseState::Idle:
        m_erase_started = false;
        fail(link::UpdateError::Flash, m_app.errorFlags());
        return;
    }
}

void Updater::stepProgram()
{
    const uint32_t n = std::min(kProgramSlice, m_write_len - m_write_pos);
    if (!m_app.program(m_programmed, std::span<const uint8_t>(m_write).subspan(m_write_pos, n))) {
        fail(link::UpdateError::Flash, m_app.errorFlags());
        return;
    }
    m_write_pos += n;
    m_programmed += n;
    if (m_write_pos == m_write_len) {
        m_programmed = m_report.next_offset; // the last write's padding is not image
        m_report.state = UpdateState::Receiving;
        m_step = Step::None;
    }
}

void Updater::stepHash()
{
    const uint32_t n = std::min(kHashSlice, m_report.size - m_hash_pos);
    const auto chunk = std::span(m_scratch).first(n);
    if (!m_app.read(m_hash_pos, chunk)) {
        fail(link::UpdateError::Flash);
        return;
    }
    m_sha.update(chunk);
    m_hash_pos += n;
    if (m_hash_pos == m_report.size) {
        if (m_sha.final() != m_target) {
            fail(link::UpdateError::Hash);
            return;
        }
        m_step = Step::Describe;
    }
}

void Updater::stepDescribe()
{
    FlashReader reader(m_app);
    protocol::AppDescriptor desc;
    if (fw_update::checkTarget(reader, m_report.size, m_scratch, m_config.mcu_kind, m_config.board_id, desc) !=
            fw_update::TargetCheck::Ok ||
        !vectorValid()) {
        fail(link::UpdateError::Image);
        return;
    }
    m_step = Step::Record;
}

void Updater::stepRecord()
{
    if (m_log.full()) {
        eraseRecords(Step::Record);
        return;
    }
    if (!m_log.append(ImageRecord{m_report.size, m_target})) {
        fail(link::UpdateError::Flash, m_records.errorFlags());
        return;
    }
    m_record = RecordState::Valid;
    m_report.state = UpdateState::Installed;
    m_step = Step::None;
}

} // namespace drivelink::aux_bootloader
