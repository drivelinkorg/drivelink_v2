#pragma once

/// The bootloader's update state machine and program handler (aux_controller/D-27, aux_controller/D-29,
/// aux_controller/D-30; docs/protocol/aux-link.md "Bootloader and updates"). LinkSlave
/// calls it with the six bootloader and update requests; it answers each at
/// once and runs the flash work in bounded slices from poll(), so the link
/// keeps being served through a sector erase:
///
///     UPDATE_BEGIN  -> Erasing: the invalidating record, then the sectors the size needs
///     UPDATE_WRITE  -> Programming: the bytes, a slice per poll, then Receiving
///     UPDATE_FINISH -> Verifying: SHA-256 of the read-back, the app descriptor
///                      (fw_update::checkTarget), the vector table, the record -> Installed
///     BOOT_APP      -> once acked, BootActions::restart(): the next boot checks the image and starts it
///
/// A request that arrives while work runs is answered Busy. A flash error,
/// a bad hash or an image this board can't start ends in Error with the
/// record left invalid; a new UPDATE_BEGIN starts over. Pure C++20 (aux
/// CLAUDE.md): no platform header, no allocation, bounded work per call.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/aux_bootloader/record.hpp"
#include "drivelink/aux_common/program_handler.hpp"
#include "drivelink/protocol/aux_link/update.hpp"
#include "fw_update/flash.hpp"

namespace drivelink::aux_bootloader {

using aux_common::TimeUs;

/// What the bootloader's target does for it.
class BootActions {
public:
    BootActions() = default;
    BootActions(const BootActions &) = delete;
    BootActions &operator=(const BootActions &) = delete;

    /// BOOT_APP's answer was acked: reset, so the next boot checks the
    /// installed image and starts it from a clean reset.
    virtual void restart() = 0;
    /// The reset window ran out without ENTER_BOOTLOADER: start the app (it
    /// checked out before the window opened).
    virtual void launch() = 0;
    /// Whether the app's initial stack pointer and reset vector lie in the
    /// target's RAM and app region (aux_controller/D-33).
    virtual bool vectorValid(uint32_t initial_sp, uint32_t reset_pc) const = 0;

protected:
    ~BootActions() = default;
};

struct UpdaterConfig {
    uint8_t mcu_kind = 0;  ///< the hwcaps MCU kind an image's descriptor must name
    uint16_t board_id = 0; ///< the hwcaps board ID it must name (the bootloader's own)
};

/// The SHA-256 of the first `size` bytes of `flash`, read through `scratch`.
bool imageSha256(fw_update::AppFlash &flash, uint32_t size, std::span<uint8_t> scratch,
                 protocol::Sha256Digest &out);

class Updater final : public aux_common::ProgramHandler {
public:
    /// Bytes programmed per poll(): 32 words, about 0.5 ms (3.2 ms at most, DS10314 Table 45).
    static constexpr uint32_t kProgramSlice = 128;
    /// Bytes hashed per poll() while verifying.
    static constexpr uint32_t kHashSlice = 1024;

    Updater(fw_update::SectoredFlash &app, fw_update::SectoredFlash &records, const UpdaterConfig &config,
            BootActions &actions);

    /// Read the record log (at boot, before the image check).
    RecordState loadRecord(ImageRecord &newest);
    /// The boot's image check: the newest record, the SHA-256 of the image it
    /// names (about 10 ms per 64 KB at 96 MHz) and its vector table. None: start it.
    link::HoldReason checkImage();
    /// Why the bootloader holds: a reason from the boot decision, or Window
    /// (opened at `now`; poll() launches the app once it runs out, unless a
    /// request other than UPDATE_STATUS came first: that holds Requested).
    void hold(link::HoldReason reason, TimeUs now);

    link::HoldReason holdReason() const { return m_report.hold_reason; }
    link::UpdateState state() const { return m_report.state; }
    const link::UpdateReport &report() const { return m_report; }
    bool busy() const { return m_step != Step::None; }

    link::Program program() const override { return link::Program::Bootloader; }
    aux_common::ProgramAnswer handle(uint8_t request_id, const uint8_t *body, size_t len, std::span<uint8_t> out,
                                     TimeUs now) override;
    void responseDelivered(uint8_t request_id, TimeUs now) override;
    void poll(TimeUs now) override;

private:
    enum class Step : uint8_t {
        None,
        Invalidate,  ///< append the invalidating record
        RecordErase, ///< erase the full record sector, then m_after
        AppErase,    ///< erase the next app sector
        Program,     ///< program the next slice of m_write
        Hash,        ///< hash the next slice of the image
        Describe,    ///< check the app descriptor and the vector table
        Record,      ///< append the installed image's record
    };

    // The four update requests, well formed and not Busy: the status to answer.
    link::UpdateStatus begin(const link::UpdateBegin &req);
    link::UpdateStatus write(const link::UpdateWrite &req);
    link::UpdateStatus finish();

    void stepInvalidate();
    void stepRecordErase();
    void stepAppErase();
    void stepProgram();
    void stepHash();
    void stepDescribe();
    void stepRecord();
    void fail(link::UpdateError error, uint32_t flash_sr = 0);
    void eraseRecords(Step after);
    /// The app region starts with a vector table the target can start.
    bool vectorValid();

    fw_update::SectoredFlash &m_app;
    fw_update::SectoredFlash &m_records;
    RecordLog m_log;
    UpdaterConfig m_config;
    BootActions &m_actions;

    link::UpdateReport m_report;
    protocol::Sha256Digest m_target{};
    RecordState m_record = RecordState::None;
    Step m_step = Step::None;
    Step m_after = Step::None;
    bool m_erase_started = false;
    uint32_t m_programmed = 0; ///< bytes programmed so far (next_offset once Programming ends)
    TimeUs m_window_start = 0;

    std::array<uint8_t, link::kMaxUpdateWriteBytes + 4U> m_write{};
    uint32_t m_write_len = 0;
    uint32_t m_write_pos = 0;
    protocol::Sha256 m_sha;
    uint32_t m_hash_pos = 0;
    std::array<uint8_t, kHashSlice> m_scratch{};
};

} // namespace drivelink::aux_bootloader
