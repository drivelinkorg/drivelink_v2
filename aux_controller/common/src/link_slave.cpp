#include "drivelink/aux_common/link_slave.hpp"

#include <cstring>

#include "drivelink/hwcaps/drive.hpp"

namespace drivelink::aux_common {

namespace {

size_t maxSize(size_t a, size_t b) { return a > b ? a : b; }

FrameLimits frameLimitsOf(const SlaveIdentity &identity)
{
    return {identity.max_command_bytes, identity.max_state_bytes};
}

/// The pin function behind a LinkRole's wire value, or None.
hwcaps::PinFunction roleFunction(uint8_t role)
{
    switch (static_cast<link::LinkRole>(role)) {
    case link::LinkRole::Miso:
        return hwcaps::PinFunction::SpiMiso;
    case link::LinkRole::Sda:
        return hwcaps::PinFunction::I2cSda;
    case link::LinkRole::Scl:
        return hwcaps::PinFunction::I2cScl;
    }
    return hwcaps::PinFunction::None;
}

} // namespace

LinkSlave::LinkSlave(const Board &board, const SlaveIdentity &identity, Hal &hal, ProgramHandler *program)
    : m_board(board), m_identity(identity), m_hal(hal), m_program(program), m_bank(hal)
{
}

BoardError LinkSlave::init(TimeUs now)
{
    m_ready = false;
    m_bank.stop();
    const BoardError err = checkBoard(m_board);
    if (err != BoardError::None) {
        return err;
    }
    if (!frameLimitsValid(frameLimitsOf(m_identity))) {
        return BoardError::FrameLimits;
    }
    const uint8_t straps = m_hal.readStraps();
    m_node_id = drivelink::aux_common::nodeId(m_board, straps);

    m_mailbox.reset();
    m_active_layout.clear();
    m_active_epoch = 0;
    m_wire_layout.clear();
    m_wire_epoch = 0;
    m_pending_switch = false;
    m_has_staged_plan = false;
    m_staged_param_mask = 0;
    m_control_id = 0;
    m_notify_id = 0;
    m_drives.count = 0; // the link pins get their levels at the first new-session command
    m_completed_params.fill({});
    m_completed_resets.fill({});
    m_last_cyc_seq = 0;
    m_last_mbx_seq = 0;
    m_prev_cyclic_start = 0;
    m_have_prev_cyclic_start = false;
    m_expect_packed = false;
    m_counters = link::Counters{};
    m_unexpected_packed = 0;
    m_mailbox_base = m_mailbox.counters();
    m_trips_base = m_bank.watchdogTrips();

    m_ready = true;
    encodeIdleMailboxReply();
    buildCyclicReply(now);
    rebuildPreparedTransfer();
    return BoardError::None;
}

link::Counters LinkSlave::counters() const
{
    link::Counters c = m_counters;
    c.mailbox_duplicates = m_mailbox.counters().duplicates - m_mailbox_base.duplicates;
    c.watchdog_trips = m_bank.watchdogTrips() - m_trips_base;
    return c;
}

SlaveStats LinkSlave::stats() const
{
    SlaveStats s;
    s.unexpected_packed = m_unexpected_packed;
    s.mailbox_out_of_order = m_mailbox.counters().out_of_order - m_mailbox_base.out_of_order;
    s.mailbox_dropped = m_mailbox.counters().dropped - m_mailbox_base.dropped;
    return s;
}

void LinkSlave::onTransfer(std::span<const uint8_t> rx, TimeUs exchange_start, bool have_start, TimeUs now)
{
    if (!m_ready) {
        return;
    }
    m_bank.poll(now);

    const bool expected_packed = m_expect_packed;
    m_prev_cyclic_start = exchange_start;
    m_have_prev_cyclic_start = have_start;

    const CyclicOutcome cyc = processCyclic(rx, now);
    const link::Layout &mbx_layout = cyc.valid ? cyc.matched_layout : m_wire_layout;
    const TransferGeometry mbx_geom = transferGeometry(m_board.transport, mbx_layout);

    if (expected_packed) {
        if (!cyc.reset_mailbox) {
            if (rx.size() >= mbx_geom.rxBytes(true)) {
                processMailbox(rx.subspan(mbx_geom.rx_mailbox_offset, link::kMailboxFrameBytes), now);
            } else {
                ++m_counters.mailbox_errors;
            }
        }
    } else {
        size_t max_unpacked = mbx_geom.rx_cyclic_bytes;
        if (!cyc.valid && m_pending_switch) {
            max_unpacked =
                maxSize(max_unpacked, transferGeometry(m_board.transport, m_active_layout).rx_cyclic_bytes);
        }
        if (rx.size() > max_unpacked) {
            // Unexpected packed transfer (README.md "Bad frames"): decode cyclic only,
            // ignore trailing bytes, count it, and keep mailbox state intact.
            ++m_unexpected_packed;
        }
    }

    if (cyc.reset_mailbox) {
        encodeIdleMailboxReply();
    }
    m_expect_packed = cyc.next_packed;
    if (m_expect_packed) {
        buildMailboxReply();
    }
    buildCyclicReply(now);
    rebuildPreparedTransfer();
}

void LinkSlave::onCyclic(std::span<const uint8_t> rx, TimeUs exchange_start, bool have_start, TimeUs now)
{
    if (!m_ready) {
        return;
    }
    m_bank.poll(now);
    m_prev_cyclic_start = exchange_start;
    m_have_prev_cyclic_start = have_start;
    const CyclicOutcome cyc = processCyclic(rx, now);
    if (cyc.reset_mailbox) {
        encodeIdleMailboxReply();
    }
    m_expect_packed = false;
    buildCyclicReply(now);
    rebuildPreparedTransfer();
}

void LinkSlave::onMailbox(std::span<const uint8_t> rx, TimeUs now)
{
    if (!m_ready) {
        return;
    }
    m_bank.poll(now);
    processMailbox(rx, now);
    buildMailboxReply();
    buildCyclicReply(now);
    rebuildPreparedTransfer();
}

bool LinkSlave::poll(TimeUs now)
{
    if (!m_ready) {
        return false;
    }
    const bool was_tripped = m_bank.watchdogTripped();
    const uint16_t old_faults = m_bank.faultMask();
    m_bank.poll(now);
    if (m_program != nullptr) {
        m_program->poll(now);
    }
    const bool completed = serviceControl(now);
    if (completed || m_bank.watchdogTripped() != was_tripped || m_bank.faultMask() != old_faults) {
        // Keep the already-prepared mailbox fragment. The next exchange
        // collects it before preparing one for the response just queued.
        buildCyclicReply(now);
        rebuildPreparedTransfer();
        return true;
    }
    return false;
}

PreparedReply LinkSlave::preparedReply() const
{
    PreparedReply r;
    if (!m_ready) {
        return r;
    }
    r.tx = {m_tx_buf.data(), m_tx_len};
    r.rx_capacity = m_rx_capacity;
    r.packed = m_expect_packed;
    return r;
}

LinkSlave::CyclicOutcome LinkSlave::processCyclic(std::span<const uint8_t> rx, TimeUs now)
{
    CyclicOutcome out;
    link::FrameHeader header;
    link::CyclicCommand cmd;
    link::FrameError err = link::FrameError::Short;

    enum class MatchKind : uint8_t {
        None,
        SwitchToActive,
        Active,
        PreSwitchWire,
        EpochMismatch,
        Empty,
    };
    MatchKind match = MatchKind::None;

    if (m_pending_switch) {
        // Try the newly started layout first; only switch if its epoch matches
        // the newly started epoch.
        link::FrameHeader h_new;
        link::CyclicCommand c_new;
        const link::FrameError err_new =
            link::decodeCommand(m_active_layout, m_node_id, rx.data(), rx.size(), h_new, c_new);
        if (err_new == link::FrameError::None && c_new.epoch == m_active_epoch) {
            header = h_new;
            cmd = c_new;
            out.matched_layout = m_active_layout;
            match = MatchKind::SwitchToActive;
        } else {
            // Until it switches, DriveLink sends the wire layout (L_old, or the
            // empty image): when nothing decodes, that attempt's error counts.
            if (!m_wire_layout.empty()) {
                err = link::decodeCommand(m_wire_layout, m_node_id, rx.data(), rx.size(), header, cmd);
                if (err == link::FrameError::None) {
                    out.matched_layout = m_wire_layout;
                    match = (cmd.epoch == m_wire_epoch) ? MatchKind::PreSwitchWire : MatchKind::EpochMismatch;
                }
            }
            if (match == MatchKind::None) {
                const link::FrameError err_empty =
                    link::decodeCommand(link::Layout{}, m_node_id, rx.data(), rx.size(), header, cmd);
                if (err_empty == link::FrameError::None) {
                    out.matched_layout.clear();
                    match = MatchKind::Empty;
                } else if (m_wire_layout.empty()) {
                    err = err_empty;
                }
            }
            if (match == MatchKind::None && err_new == link::FrameError::None) {
                header = h_new;
                cmd = c_new;
                out.matched_layout = m_active_layout;
                match = MatchKind::EpochMismatch;
            }
        }
    } else if (m_active_epoch != 0U) {
        link::Image image = link::Image::Configured;
        err = link::decodeRequest(m_active_layout, m_node_id, rx.data(), rx.size(), header, cmd, image);
        if (err == link::FrameError::None) {
            if (image == link::Image::Empty) {
                out.matched_layout.clear();
                match = MatchKind::Empty;
            } else {
                out.matched_layout = m_active_layout;
                match = (cmd.epoch == m_active_epoch) ? MatchKind::Active : MatchKind::EpochMismatch;
            }
        }
    } else {
        err = link::decodeCommand(link::Layout{}, m_node_id, rx.data(), rx.size(), header, cmd);
        if (err == link::FrameError::None) {
            out.matched_layout.clear();
            match = MatchKind::Empty;
        }
    }

    if (match == MatchKind::None) {
        if (err == link::FrameError::Crc) {
            ++m_counters.cyclic_crc_errors;
        } else {
            ++m_counters.cyclic_header_errors;
        }
        return out;
    }

    out.valid = true;
    m_last_cyc_seq = header.seq;
    if (match == MatchKind::EpochMismatch) {
        // Built for another configuration: counted and its SEQ echoed, but it
        // is not a valid command, so it neither feeds the watchdog
        // (aux-link.md "Watchdog") nor drives anything.
        ++m_counters.cyclic_epoch_mismatches;
    } else {
        ++m_counters.cyclic_good;
        m_bank.feed(now, cmd.arm_gen);
    }
    out.next_packed = (cmd.flags & link::command_flag::kMailboxFollows) != 0U;

    if ((cmd.flags & link::command_flag::kNewSession) != 0U) {
        m_mailbox.reset();
        m_last_mbx_seq = 0;
        m_has_staged_plan = false;
        m_staged_param_mask = 0;
        m_control_id = 0;
        m_notify_id = 0;
        // HELLO always runs at the default levels (pin_drive/D-22).
        m_drives.count = 0;
        applyLinkDrives();
        out.reset_mailbox = true;
        if (m_active_epoch != 0U) {
            // DriveLink started a new session (it rebooted) while this aux
            // holds a started configuration, switched or not: drop it, so the
            // new session neither inherits its channels nor its watchdog latch.
            dropConfig();
            return out;
        }
    }

    switch (match) {
    case MatchKind::SwitchToActive:
        m_wire_layout = m_active_layout;
        m_wire_epoch = m_active_epoch;
        m_pending_switch = false;
        m_bank.apply(cmd, now);
        break;
    case MatchKind::Active:
        m_bank.apply(cmd, now);
        break;
    case MatchKind::Empty:
        // One-time transition: drop config only once a configured wire layout
        // has run (m_wire_epoch != 0 covers both running and mid-reconfig
        // DriveLink reboot, without dropping during first START bring-up).
        if (m_wire_epoch != 0U) {
            dropConfig();
        }
        break;
    case MatchKind::PreSwitchWire:
    case MatchKind::EpochMismatch:
    case MatchKind::None:
        break;
    }

    return out;
}

void LinkSlave::processMailbox(std::span<const uint8_t> rx, TimeUs now)
{
    link::FrameHeader header;
    link::Fragment frag;
    const link::FrameError err =
        link::decodeMailbox(rx.data(), rx.size(), link::Kind::MailboxRequest, m_node_id, header, frag);
    if (err != link::FrameError::None) {
        ++m_counters.mailbox_errors;
        return;
    }
    ++m_counters.mailbox_good;
    m_last_mbx_seq = header.seq;
    m_mailbox.incoming(frag);
    if (m_notify_id != 0U && !m_mailbox.sending()) {
        // The master acked the response's last fragment.
        const uint8_t id = m_notify_id;
        m_notify_id = 0;
        if (id == link::msg::kPinDriveRequest) {
            applyLinkDrives();
        } else {
            m_program->responseDelivered(id, now);
        }
    }
    dispatchMailbox(now);
}

void LinkSlave::dispatchMailbox(TimeUs now)
{
    if (!m_mailbox.hasMessage() || m_mailbox.sending() || m_control_id != 0U) {
        return;
    }
    const uint8_t id = m_mailbox.messageId();
    const uint8_t *body = m_mailbox.message();
    const size_t len = m_mailbox.messageBytes();

    switch (id) {
    case link::msg::kHelloRequest:
    case link::msg::kCountersRequest:
        if (!link::decodeEmptyRequest(body, len)) {
            sendRejected(id, link::RejectReason::Malformed);
        } else if (id == link::msg::kHelloRequest) {
            handleHello();
        } else {
            handleCounters();
        }
        break;
    case link::msg::kPinDriveRequest:
        // Never the program handler's: it must not end the reset window.
        handlePinDrive(body, len);
        break;
    case link::msg::kConfigureRequest:
    case link::msg::kStartRequest:
    case link::msg::kSetClosedLoopParamsRequest:
    case link::msg::kResetIntegratorsRequest:
        if (bootloader()) {
            // A bootloader runs no channels.
            sendRejected(id, link::RejectReason::WrongState);
        } else if (id == link::msg::kConfigureRequest) {
            handleConfigure(body, len);
        } else if (id == link::msg::kStartRequest) {
            handleStart(body, len, now);
        } else {
            handleControlRequest(id, body, len);
        }
        break;
    default:
        if (link::msg::isProgramRequest(id)) {
            handleProgram(id, body, len, now);
        } else {
            sendUnsupported(id);
        }
        break;
    }
    m_mailbox.release();
}

void LinkSlave::handleHello()
{
    link::Hello &h = m_scratch_hello;
    h = link::Hello{};
    h.link_version = link::kVersion;
    h.fw_major = m_identity.fw_major;
    h.fw_minor = m_identity.fw_minor;
    h.fw_patch = m_identity.fw_patch;
    h.build_id = m_identity.build_id;
    h.mcu = static_cast<link::McuKind>(m_board.hardware->mcu->kind);
    h.unique_id_len = m_identity.unique_id_len <= link::kMaxUniqueIdBytes
                          ? m_identity.unique_id_len
                          : static_cast<uint8_t>(link::kMaxUniqueIdBytes);
    for (size_t i = 0; i < h.unique_id_len; ++i) {
        h.unique_id[i] = m_identity.unique_id[i];
    }
    h.transport = m_board.transport;
    h.program = m_program != nullptr ? m_program->program() : link::Program::App;
    h.max_channels = bootloader() ? uint8_t{0} : m_board.max_channels;
    h.max_command_bytes = m_identity.max_command_bytes;
    h.max_state_bytes = m_identity.max_state_bytes;
    h.board_id = static_cast<uint16_t>(m_board.hardware->id);
    h.hwcaps_hash = m_board.hardware->hash;

    sendResponse(link::msg::kHelloResponse, link::encodeHello(h, m_resp_buf.data(), m_resp_buf.size()));
}

void LinkSlave::handleConfigure(const uint8_t *body, size_t len)
{
    // Only an accepted CONFIGURE holds a plan for START; any other answer
    // drops the one held.
    m_has_staged_plan = false;
    m_staged_param_mask = 0;
    if (!admit(link::msg::kConfigureRequest,
               link::decodeConfigureRequest(body, len, m_scratch_configure) && configureNodeValid(m_scratch_configure))) {
        return;
    }
    // Frames carry no length: the epoch alone tells an old layout's commands
    // from a new one's, so a running or started epoch is never reused.
    const uint16_t epoch = m_scratch_configure.epoch;
    if (epoch == m_wire_epoch || epoch == m_active_epoch) {
        sendRejected(link::msg::kConfigureRequest, link::RejectReason::WrongState);
        return;
    }
    link::ConfigureResponse resp = checkConfigure(m_board, m_scratch_configure, m_scratch_plan, m_checker);
    checkFrameLimits(m_scratch_configure, frameLimitsOf(m_identity), resp);
    if (resp.accepted()) {
        m_staged_plan = m_scratch_plan;
        m_has_staged_plan = true;
    }
    sendResponse(link::msg::kConfigureResponse,
                 link::encodeConfigureResponse(resp, m_resp_buf.data(), m_resp_buf.size()));
}

void LinkSlave::handleStart(const uint8_t *body, size_t len, TimeUs now)
{
    link::StartRequest req;
    if (!admit(link::msg::kStartRequest, link::decodeStartRequest(body, len, req))) {
        return;
    }

    link::StartResponse resp;
    resp.epoch = req.epoch;
    if (m_has_staged_plan) {
        // A newly accepted CONFIGURE always wins over an earlier START.
        if (m_staged_plan.epoch != req.epoch) {
            resp.result = link::StartResult::EpochMismatch;
        } else if (!haveStagedParams()) {
            sendRejected(link::msg::kStartRequest, link::RejectReason::WrongState);
            return;
        } else {
            resolveDrives(m_board, m_drives, m_staged_plan);
            m_bank.start(m_staged_plan, now, m_staged_params);
            m_active_layout = m_staged_plan.layout();
            m_active_epoch = m_staged_plan.epoch;
            m_has_staged_plan = false;
            m_completed_params.fill({});
            m_completed_resets.fill({});
            for (uint8_t i = 0; i < m_staged_plan.count; ++i) {
                if ((m_staged_param_mask & (1U << i)) != 0U) {
                    m_completed_params[i] = m_staged_params[i].address;
                }
            }
            m_pending_switch = true;
            resp.result = link::StartResult::Ok;
        }
    } else if (m_active_epoch != 0U && req.epoch == m_active_epoch) {
        // A retried START for the configuration already started, switched to
        // or not (its first answer was lost or late): Ok, nothing changes.
        resp.result = link::StartResult::Ok;
    } else {
        resp.result = link::StartResult::NotConfigured;
    }

    sendResponse(link::msg::kStartResponse, link::encodeStartResponse(resp, m_resp_buf.data(), m_resp_buf.size()));
}

bool LinkSlave::haveStagedParams() const
{
    for (uint8_t i = 0; i < m_staged_plan.count; ++i) {
        if (m_staged_plan.channels[i].config.cls == link::ChannelClass::ClosedLoop &&
            (m_staged_param_mask & (1U << i)) == 0U) {
            return false;
        }
    }
    return true;
}

void LinkSlave::handleControlRequest(uint8_t id, const uint8_t *body, size_t len)
{
    const bool gains = id == link::msg::kSetClosedLoopParamsRequest;
    link::ClosedLoopParams request;
    const bool valid = gains ? link::decodeClosedLoopParams(body, len, request)
                             : link::decodeClosedLoopAddress(body, len, request.address);
    if (!valid) {
        sendRejected(id, link::RejectReason::Malformed);
        return;
    }
    const auto &address = request.address;
    const uint8_t channel = address.channel;
    const auto bit = static_cast<uint16_t>(1U << channel);
    if (gains && m_has_staged_plan && address.epoch == m_staged_plan.epoch && channel < m_staged_plan.count &&
        m_staged_plan.channels[channel].config.cls == link::ChannelClass::ClosedLoop) {
        if ((m_staged_param_mask & bit) == 0U || m_staged_params[channel].address != address) {
            m_staged_params[channel] = request;
            m_staged_param_mask = static_cast<uint16_t>(m_staged_param_mask | bit);
        }
        acknowledgeControl(id, address);
        return;
    }
    if (address.epoch != m_active_epoch || channel >= m_active_layout.size() ||
        m_active_layout.at(channel) != link::ChannelClass::ClosedLoop) {
        sendRejected(id, link::RejectReason::WrongState);
        return;
    }
    const auto &completed = gains ? m_completed_params[channel] : m_completed_resets[channel];
    if (completed == address) {
        acknowledgeControl(id, address);
    } else if (m_pending_switch) {
        sendRejected(id, link::RejectReason::WrongState);
    } else {
        m_control_request = request;
        m_control_id = id;
    }
}

void LinkSlave::acknowledgeControl(uint8_t id, const link::ClosedLoopAddress &address)
{
    const size_t n = link::encodeClosedLoopAddress(address, m_resp_buf.data(), m_resp_buf.size());
    (void)m_mailbox.send(link::msg::responseTo(id), m_resp_buf.data(), n);
}

bool LinkSlave::serviceControl(TimeUs now)
{
    if (m_control_id == 0U) {
        (void)m_bank.serviceControl(now);
        return false;
    }
    const bool gains = m_control_id == link::msg::kSetClosedLoopParamsRequest;
    const auto &address = m_control_request.address;
    const ChannelBank::ControlUpdate update{address.channel, gains ? &m_control_request : nullptr};
    if (!m_bank.serviceControl(now, &update)) {
        return false;
    }
    auto &completed = gains ? m_completed_params : m_completed_resets;
    completed[address.channel] = address;
    acknowledgeControl(m_control_id, address);
    m_control_id = 0;
    return true;
}

void LinkSlave::handleProgram(uint8_t id, const uint8_t *body, size_t len, TimeUs now)
{
    if (m_program == nullptr) {
        sendUnsupported(id);
        return;
    }
    if (id == link::msg::kEnterBootloaderRequest && !bootloader() && m_active_epoch != 0U &&
        m_bank.anyMotorReleased()) {
        // As CONFIGURE: only while every motor is forced, so the reset into
        // the bootloader never cuts a driven output.
        sendRejected(id, link::RejectReason::WrongState);
        return;
    }
    const ProgramAnswer answer = m_program->handle(id, body, len, m_resp_buf, now);
    if (answer.kind == ProgramAnswer::Kind::Rejected) {
        sendRejected(id, answer.reason);
        return;
    }
    const size_t n = answer.len <= m_resp_buf.size() ? answer.len : 0U;
    if (m_mailbox.send(link::msg::responseTo(id), m_resp_buf.data(), n) && answer.notify_delivery) {
        m_notify_id = id;
    }
}

void LinkSlave::handlePinDrive(const uint8_t *body, size_t len)
{
    if (!admit(link::msg::kPinDriveRequest, link::decodePinDriveRequest(body, len, m_scratch_drives))) {
        return;
    }
    link::PinDriveResponse resp;
    for (uint8_t i = 0; i < m_scratch_drives.count; ++i) {
        const link::DriveResult result = checkDrive(m_scratch_drives.entries[i]);
        if (result != link::DriveResult::Ok) {
            resp = {result, i};
            break;
        }
    }
    sendResponse(link::msg::kPinDriveResponse,
                 link::encodePinDriveResponse(resp, m_resp_buf.data(), m_resp_buf.size()));
    if (resp.result == link::DriveResult::Ok) {
        m_drives = m_scratch_drives;
        // The answer goes out at the old level: the link pins change once
        // the master has it.
        m_notify_id = link::msg::kPinDriveRequest;
    }
}

link::DriveResult LinkSlave::checkDrive(const link::PinDrive &entry) const
{
    // A fixed level depends on the pin alone, so any output function serves
    // to look a channel pin's up.
    uint8_t pin = kNoPin;
    if (entry.target == link::DriveTarget::LinkRole) {
        pin = hwcaps::linkPin(*m_board.hardware, roleFunction(entry.id));
    } else if (!bootloader() && hwcaps::isModulePinAllowed(*m_board.hardware, entry.id)) {
        pin = entry.id;
    }
    if (pin == kNoPin) {
        return link::DriveResult::UnknownTarget;
    }
    const auto *level = hwcaps::resolveDrive(*m_board.hardware->mcu, pin, hwcaps::PinFunction::GpioOut,
                                             static_cast<hwcaps::DriveLevel>(entry.level), 0U);
    return level != nullptr ? link::DriveResult::Ok : link::DriveResult::LevelMissing;
}

void LinkSlave::applyLinkDrives()
{
    for (const link::LinkRole role : {link::LinkRole::Miso, link::LinkRole::Sda, link::LinkRole::Scl}) {
        const auto id = static_cast<uint8_t>(role);
        const hwcaps::PinFunction fn = roleFunction(id);
        const uint8_t pin = hwcaps::linkPin(*m_board.hardware, fn);
        auto setting = hwcaps::DriveLevel::Auto;
        for (size_t i = 0; i < m_drives.count; ++i) {
            const link::PinDrive &entry = m_drives.entries[i];
            if (entry.target == link::DriveTarget::LinkRole && entry.id == id) {
                setting = static_cast<hwcaps::DriveLevel>(entry.level);
            }
        }
        // nullptr for a role this link lacks.
        const auto *level = hwcaps::resolveDrive(*m_board.hardware->mcu, pin, fn, setting, 0U);
        if (level != nullptr) {
            m_hal.setPinDrive(pin, *level);
        }
    }
}

void LinkSlave::handleCounters()
{
    const link::Counters c = counters();
    sendResponse(link::msg::kCountersResponse, link::encodeCounters(c, m_resp_buf.data(), m_resp_buf.size()));
}

void LinkSlave::sendRejected(uint8_t request_id, link::RejectReason reason)
{
    const link::Rejected rej{request_id, reason};
    sendResponse(link::msg::kRejected, link::encodeRejected(rej, m_resp_buf.data(), m_resp_buf.size()));
}

bool LinkSlave::admit(uint8_t request_id, bool decoded)
{
    if (!decoded) {
        sendRejected(request_id, link::RejectReason::Malformed);
        return false;
    }
    if (m_bank.anyMotorReleased()) {
        sendRejected(request_id, link::RejectReason::WrongState);
        return false;
    }
    return true;
}

void LinkSlave::sendResponse(uint8_t message_id, size_t n)
{
    if (n > 0U) {
        (void)m_mailbox.send(message_id, m_resp_buf.data(), n);
    }
}

void LinkSlave::sendUnsupported(uint8_t request_id)
{
    sendResponse(link::msg::kUnsupported,
                 link::encodeUnsupported(request_id, m_resp_buf.data(), m_resp_buf.size()));
}

void LinkSlave::dropConfig()
{
    m_bank.stop();
    m_active_layout.clear();
    m_active_epoch = 0;
    m_wire_layout.clear();
    m_wire_epoch = 0;
    m_pending_switch = false;
    m_has_staged_plan = false;
    m_staged_param_mask = 0;
    m_control_id = 0;
}

void LinkSlave::buildCyclicReply(TimeUs now)
{
    // Every field is set or cleared here: the state still holds the last reply.
    link::CyclicState &state = m_scratch_state;
    state.session_id = m_identity.session_id;
    state.epoch = m_wire_epoch;

    uint8_t status = 0;
    if (m_bank.watchdogTripped()) {
        status = static_cast<uint8_t>(status | link::status_flag::kWatchdogTripped);
    }
    if (m_wire_epoch == 0U) {
        status = static_cast<uint8_t>(status | link::status_flag::kUnconfigured);
    }
    if (m_mailbox.wantsExchange()) {
        status = static_cast<uint8_t>(status | link::status_flag::kMailboxPending);
    }
    state.status = status;
    state.fault_mask = 0;
    state.channels.fill(link::ChannelState{});

    // While a switch is pending the wire layout's channels are closed (or it
    // is empty): their fields and fault bits read 0, and DriveLink ignores
    // them until it switches (docs/protocol/aux-link.md, START).
    if (!m_pending_switch && m_wire_epoch != 0U) {
        state.fault_mask = m_bank.faultMask();
        m_bank.readState(state);
        const uint32_t offset = m_have_prev_cyclic_start ? sinceUs(now, m_prev_cyclic_start) : 0U;
        for (size_t i = 0; i < m_wire_layout.size(); ++i) {
            if (m_wire_layout.at(i) == link::ChannelClass::Encoder) {
                state.channels[i].sample_offset_us = offset;
            }
        }
    }

    m_cyc_reply_len =
        link::encodeState(m_wire_layout, m_node_id, m_last_cyc_seq, state, m_cyc_reply.data(), m_cyc_reply.size());
}

void LinkSlave::buildMailboxReply()
{
    const link::Fragment frag = m_mailbox.outgoing();
    const link::FrameHeader header{link::Kind::MailboxReply, m_node_id, m_last_mbx_seq};
    m_mbx_reply_len = link::encodeMailbox(m_mbx_reply.data(), m_mbx_reply.size(), header, frag);
}

void LinkSlave::encodeIdleMailboxReply()
{
    const link::Fragment idle;
    const link::FrameHeader header{link::Kind::MailboxReply, m_node_id, 0};
    m_mbx_reply_len = link::encodeMailbox(m_mbx_reply.data(), m_mbx_reply.size(), header, idle);
}

void LinkSlave::rebuildPreparedTransfer()
{
    const std::span<const uint8_t> cyc{m_cyc_reply.data(), m_cyc_reply_len};
    const std::span<const uint8_t> mbx = m_expect_packed ? std::span<const uint8_t>{m_mbx_reply.data(), m_mbx_reply_len}
                                                         : std::span<const uint8_t>{};
    m_tx_len = packReply(m_board.transport, m_wire_layout, cyc, mbx, m_tx_buf.data(), m_tx_buf.size());

    size_t rx_cap = transferGeometry(m_board.transport, m_wire_layout).rxBytes(true);
    if (m_pending_switch) {
        rx_cap = maxSize(rx_cap, transferGeometry(m_board.transport, m_active_layout).rxBytes(true));
    }
    m_rx_capacity = rx_cap; // at most kMaxTransferBytes, the size of m_tx_buf

    // A driver may clock the buffer up to rx_capacity: past the reply it must
    // read zeros, never an older reply's still-valid mailbox frame.
    if (m_rx_capacity > m_tx_len) {
        std::memset(m_tx_buf.data() + m_tx_len, 0, m_rx_capacity - m_tx_len);
    }
}

} // namespace drivelink::aux_common
