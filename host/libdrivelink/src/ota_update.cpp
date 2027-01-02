#include "drivelink/ota.hpp"
#include "core_version.hpp"
#include "ota_internal.hpp"
#include "drivelink/protocol/ota_image.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <algorithm>
#include <string_view>
#include <thread>

namespace drivelink {
namespace p=protocol;
namespace {
// esp_app_desc_t follows the first segment header: version at 16, project 48,
// time 80, date 96, IDF version 112, ELF SHA-256 144 (all from its start).
constexpr size_t kAppDesc=32;
std::string descText(const Bytes &bytes,size_t offset,size_t length) {
    std::string text;
    for (size_t i=0;i<length;++i) {
        const auto c=bytes[kAppDesc+offset+i];
        if (!c) { break; }
        text.push_back(c<0x20 || c==0x7f ? '?' : static_cast<char>(c));
    }
    return text;
}
bool sameImage(const OtaCandidate &candidate,const OtaStatus &status) {
    return status.elf_sha256==candidate.elf_sha256 && status.running_slot!=candidate.previous_slot &&
           status.running_slot==status.boot_slot && status.state==0;
}
}
std::string OtaImage::buildId() const { return hex(elf_sha256).substr(0,16); }
OtaImage describeOtaImage(Bytes bytes) {
    OtaImage image;
    p::AppDescriptor desc;
    if (!p::otaImageDescriptor(bytes,desc)) {
        throw Error(ErrorKind::Usage,"expected a complete DriveLink application image with a format-"+
                    std::to_string(p::kAppDescriptorVersion)+" app descriptor");
    }
    image.elf_sha256=desc.elf_sha256;
    image.platform={desc.mcu_kind,0,desc.board_id,desc.hwcaps_hash,0};
    image.sha256=p::sha256(bytes);
    image.version=desc.version.data();
    image.image=std::string(desc.imageName());
    if (desc.mcu_kind==static_cast<uint8_t>(hwcaps::McuKind::Esp32s3)) {
        image.project=descText(bytes,48,32);
        image.time=descText(bytes,80,16);image.date=descText(bytes,96,16);image.idf_version=descText(bytes,112,32);
    }
    image.bytes=std::move(bytes);
    return image;
}
OtaImage loadOtaImage(const std::string &utf8_path) { return describeOtaImage(readOtaImage(utf8_path)); }
std::string otaImageWarning(const OtaImage &image,const DeviceInfo &info) {
    if (info.image.empty() || image.image==info.image) { return {}; }
    return "the file is the "+image.image+" image but the device runs "+info.image+
           "; an image that does not suit the board fails at boot and rolls back";
}

OtaBoot classifyOtaBoot(const OtaCandidate &candidate,const DeviceInfo &info,const OtaStatus &status) {
    // REBOOT was accepted but the old slot still runs with the image prepared
    // or failed: the commit (boot selection) did not complete.
    if (status.running_slot==candidate.previous_slot && (status.state==2 || status.state==3)) { return OtaBoot::NotCommitted; }
    if (sameImage(candidate,status) && info.build_id==hex(candidate.elf_sha256).substr(0,16) &&
        info.platform.mcu_kind==candidate.platform.mcu_kind && info.platform.board_id==candidate.platform.board_id &&
        info.platform.hwcaps_hash==candidate.platform.hwcaps_hash) {
        if (!status.pending_confirm) { return OtaBoot::Confirmed; }
        return OtaBoot::Confirmable;
    }
    // The bootloader went back to the previous, confirmed slot.
    if (status.running_slot==candidate.previous_slot && status.running_slot==status.boot_slot && status.state==0 &&
        !status.pending_confirm && status.elf_sha256!=candidate.elf_sha256) {
        return OtaBoot::RolledBack;
    }
    return OtaBoot::Mismatch;
}
std::string otaHoldReason(OtaHold hold) {
    switch (hold) {
    case OtaHold::LayoutInvalid: return "new image invalidated the saved layout";
    case OtaHold::ConfigLost: return "new image could not load the saved configuration and runs the factory layout";
    case OtaHold::ModuleFailed: return "a module that ran before fails in the new image";
    }
    return {};
}
std::string otaHoldName(OtaHold hold) {
    switch (hold) {
    case OtaHold::LayoutInvalid: return "layout_invalid";
    case OtaHold::ConfigLost: return "config_lost";
    case OtaHold::ModuleFailed: return "module_failed";
    }
    return {};
}
OtaHealth readOtaHealth(Client &client,const DeviceInfo &info) {
    OtaHealth health{info.layoutInvalid(),info.configLoaded(),false,info.running_instances};
    if (info.update_only) { return health; }
    constexpr uint8_t kRunning=0,kFailed=1; // core::InstanceState on the wire (core.md, LIST_INSTANCES)
    health.listed=true;
    for (const auto &instance:client.instances()) {
        if (instance.state==kRunning) { health.running.emplace_back(instance.type,instance.instance); }
        if (instance.state==kFailed) { health.failed.emplace_back(instance.type,instance.instance); }
    }
    return health;
}
namespace {
// Whether the running image couldn't load the saved configuration at its boot.
bool configLoadFailed(Client &client,const DeviceInfo &info) {
    if (info.update_only) { return false; }
    constexpr auto lost=p::defs::diag::codes::core::kConfigLoadFailed;
    const auto entries=client.diagEntries();
    return std::ranges::any_of(entries,[&](const DiagEntry &entry) {
        return entry.source==static_cast<uint8_t>(lost.source) && entry.code==lost.code && (entry.state&DiagEntry::kOccurred);
    });
}
bool moduleFailed(const OtaHealth &before,const OtaHealth &after) {
    // An older device couldn't say which ones ran.
    if (!before.listed) { return !after.failed.empty() && after.running_instances<before.running_instances; }
    return std::ranges::any_of(after.failed,[&](const auto &id) { return std::ranges::find(before.running,id)!=before.running.end(); });
}
}
std::vector<OtaHold> otaHolds(const OtaHealth &before,const OtaHealth &after) {
    std::vector<OtaHold> holds;
    if (after.layout_invalid && !before.layout_invalid) { holds.push_back(OtaHold::LayoutInvalid); }
    // The flag alone misses a configuration that was saved and never loaded by a restart. What the old image had reported
    // doesn't matter: a configuration can have been saved since (distribution/D-57).
    if (after.config_failed || (before.config_loaded && !after.config_loaded)) { holds.push_back(OtaHold::ConfigLost); }
    if (moduleFailed(before,after)) { holds.push_back(OtaHold::ModuleFailed); }
    return holds;
}
bool updatesCore(uint8_t core) {
    return core==detail::currentCore().core||detail::findOlderCore(core)!=nullptr;
}
std::string otaOlderWarning(const DeviceInfo &info) {
    if (!info.update_only) { return {}; }
    return "the device has core v"+std::to_string(info.protocol_version)+
           ": its configuration cannot be backed up here; after the update its motors, encoders and servos need their hardware "
           "units set, and a BNO055 needs its I2C bus added";
}
std::string otaBootProblem(OtaBoot verdict,const std::vector<OtaHold> &holds) {
    switch (verdict) {
    case OtaBoot::HeldBack: {
        std::string reasons;
        for (const auto hold:holds) { reasons+=(reasons.empty()?"":"; ")+otaHoldReason(hold); }
        return reasons+"; not automatically confirmed; inspect diagnostics and run ota-confirm to keep it or reboot to roll back";
    }
    case OtaBoot::NotCommitted:
        return "OTA reboot was accepted but commit did not complete; inspect ota-status, abort if boot_slot equals running_slot, otherwise reset for rollback";
    case OtaBoot::RolledBack:
    case OtaBoot::Mismatch:
        return "running image/slot does not match uploaded candidate; not confirmed";
    case OtaBoot::Confirmable:
    case OtaBoot::Confirmed:
        break;
    }
    return {};
}
OtaReboot requestOtaReboot(Client &client) {
    try { client.system(static_cast<uint8_t>(p::defs::SystemOp::Reboot));return OtaReboot::Accepted; }
    catch (const Error &e) {
        if (!settledByStatus(e) && e.kind!=ErrorKind::Connection && !e.boot_changed) { throw; }
        return OtaReboot::Uncertain;
    }
}
OtaConfirmation confirmOtaCandidate(Client &client,const OtaCandidate &candidate,bool confirm,
                                    const std::function<bool()> &cancelled,bool allow_held) {
    OtaConfirmation out;
    out.info=client.info();out.status=client.otaStatus();
    out.verdict=classifyOtaBoot(candidate,out.info,out.status);
    if (out.verdict==OtaBoot::Confirmable && !allow_held) {
        auto health=readOtaHealth(client,out.info);
        health.config_failed=configLoadFailed(client,out.info);
        out.holds=otaHolds(candidate.before,health);
        if (!out.holds.empty()) { out.verdict=OtaBoot::HeldBack; }
    }
    if (out.verdict!=OtaBoot::Confirmable && out.verdict!=OtaBoot::Confirmed) { return out; }
    if (confirm && out.status.pending_confirm) {
        if (cancelled && cancelled()) { throw Error(ErrorKind::Usage,"candidate left unconfirmed"); }
        try { (void)client.otaConfirm(); }
        catch (const Error &e) { if (!settledByStatus(e)) { throw; } }
        // CONFIRM is idempotent; STATUS settles a lost or malformed reply
        // without resending.
        out.status=client.otaStatus();
        if (out.status.pending_confirm) {
            // CONFIRM was sent and its outcome is unknown (marked for callers).
            Error error(ErrorKind::Timeout,"confirmation uncertain; inspect ota-status and use ota-confirm");
            error.family=static_cast<uint8_t>(p::defs::Family::Ota);error.op=static_cast<uint8_t>(p::defs::OtaOp::Confirm);
            error.has_request_context=true;error.outcome_unknown=true;throw error;
        }
        if (!sameImage(candidate,out.status)) { throw Error(ErrorKind::Protocol,"running image changed during confirmation; inspect ota-status"); }
        out.verdict=OtaBoot::Confirmed;
    }
    out.confirmed=!out.status.pending_confirm;
    return out;
}
namespace {
// Whether a failed attempt to reach the rebooted device is worth another: no link, no
// answer, a Boot in between, or an agent that hasn't got the device back yet.
bool stillAway(const Error &e) {
    return e.kind==ErrorKind::Connection || e.kind==ErrorKind::Timeout || e.boot_changed ||
           (e.kind==ErrorKind::Rejected && e.result==static_cast<uint8_t>(p::defs::Result::Busy) &&
            e.detail==static_cast<uint8_t>(p::defs::Detail::DeviceOffline));
}
}
std::chrono::milliseconds otaInstallAllowance(const p::PlatformIdentity &platform) {
    return std::chrono::seconds(platform.mcu_kind==static_cast<uint8_t>(hwcaps::McuKind::Stm32h723)?60:0);
}
OtaUpdateResult otaUpdate(const std::string &endpoint,const SessionOptions &session_options,const OtaImage &image,
                          const OtaUpdateOptions &update,const std::function<bool(const OtaProgress &)> &progress,
                          const std::function<bool()> &cancelled) {
    auto stop=[&] { return cancelled && cancelled(); };
    auto options=session_options;options.update_mode=true;
    auto session=std::make_unique<Session>(endpoint,options);
    auto client=std::make_unique<Client>(*session);
    const auto before_info=client->info();
    const auto before=client->otaStatus();
    const auto health=readOtaHealth(*client,before_info);
    OtaUpdateResult out;out.image_warning=otaImageWarning(image,before_info);out.older_warning=otaOlderWarning(before_info);
    for (const auto &warning:{out.image_warning,out.older_warning}) {
        if (!warning.empty() && update.warning) { update.warning(warning); }
    }
    if (stop()) { throw Error(ErrorKind::Usage,"OTA cancelled before upload; nothing changed"); }
    out.status=client->otaUpload(image.bytes,update.window,progress);
    if (update.upload_only) { return out; }
    if (stop()) { client->otaAbort();throw Error(ErrorKind::Usage,"OTA cancelled before reboot; update aborted"); }
    // Sent once. A lost reply or link is not a reason to send it again: a
    // second reset of an unconfirmed candidate is itself a rollback request.
    (void)requestOtaReboot(*client);
    client.reset();session->close();session.reset();
    const OtaCandidate candidate{image.elf_sha256,before.running_slot,image.platform,health};
    const auto deadline=std::chrono::steady_clock::now()+update.reconnect_window+otaInstallAllowance(image.platform);
    std::string failure="device did not reconnect";
    while (std::chrono::steady_clock::now()<deadline) {
        if (stop()) { throw Error(ErrorKind::Usage,"OTA cancelled after reboot; candidate left unconfirmed; inspect ota-status"); }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        try {
            auto reconnect_options=options;
            reconnect_options.timeout=std::min(options.timeout,std::chrono::milliseconds(1500));
            session=std::make_unique<Session>(endpoint,reconnect_options);client=std::make_unique<Client>(*session);
            const auto result=confirmOtaCandidate(*client,candidate,update.confirm,cancelled);
            const bool left_by_choice=result.verdict==OtaBoot::HeldBack && (!update.confirm || update.return_held);
            if (const auto problem=otaBootProblem(result.verdict,result.holds);!problem.empty() && !left_by_choice) { throw Error(ErrorKind::Protocol,problem); }
            out.status=result.status;out.rebooted=true;out.confirmed=result.confirmed;out.holds=result.holds;
            return out;
        } catch (const Error &e) {
            // A version that the host speaks: the image changed on this connection, by a rollback say.
            const bool known=e.peer_version==detail::currentCore().core || detail::findOlderCore(e.peer_version);
            if (e.peer_version && !known) {
                Error unconfirmed=e;
                unconfirmed.setMessage(std::string(e.what())+"; the new image runs unconfirmed and a reset rolls it back; "
                                       "to keep it, run ota-confirm from a CLI of its version");
                throw unconfirmed;
            }
            if (!stillAway(e) && !known) {
                if (e.kind==ErrorKind::Usage || std::string_view(e.what()).find("ota-")!=std::string_view::npos) { throw; }
                Error unconfirmed=e;
                unconfirmed.setMessage(std::string(e.what())+"; the new image may run unconfirmed: inspect ota-status");
                throw unconfirmed;
            }
            failure=e.what();client.reset();if (session) { session->close();session.reset(); }
        }
    }
    throw Error(ErrorKind::Timeout,"OTA reconnect/confirmation failed: "+failure+"; inspect ota-status; confirmation remains uncertain");
}
} // namespace drivelink
