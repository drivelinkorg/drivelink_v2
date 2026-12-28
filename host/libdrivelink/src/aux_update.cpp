#include "drivelink/aux_update.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <thread>

#include "drivelink/protocol/gen/registry.hpp"
#include "image_file.hpp"
#include "ota_internal.hpp"

namespace drivelink {
namespace p = protocol;
namespace au = p::aux_update;
namespace {

using Op = p::defs::AuxUpdateOp;
using State = p::defs::AuxUpdateState;
using Kind = p::defs::AuxUpdateKind;
constexpr auto kFamily = static_cast<uint8_t>(p::defs::Family::AuxUpdate);
constexpr auto kPoll = std::chrono::milliseconds(20);
constexpr auto kFullPoll = std::chrono::milliseconds(5);
constexpr unsigned kBegins = 3; ///< BEGINs sent when none seems to arrive

uint8_t code(Op op) { return static_cast<uint8_t>(op); }
bool is(uint8_t detail, p::defs::Detail expected) { return detail == static_cast<uint8_t>(expected); }
[[noreturn]] void malformed() { throw Error(ErrorKind::Protocol, "malformed aux update response"); }

std::string refusal(uint8_t detail, Op op)
{
    if (op == Op::Recover && is(detail, p::defs::Detail::AuxUpdateImage)) {
        return "the image is not the bootloader for the aux's bus";
    }
    switch (static_cast<p::defs::Detail>(detail)) {
    case p::defs::Detail::AuxUpdateActive: return "another aux update is active; wait for it or run aux-update-abort";
    case p::defs::Detail::AuxUpdateImage: return "the image is not built for the aux's bus and clock";
    case p::defs::Detail::AuxRecoveryWiring:
        return "a recovery needs boot0 wired on the bus and nrst on every aux of it";
    case p::defs::Detail::OtaActive: return "a firmware update of the main controller is active";
    case p::defs::Detail::LockedWhileArmed: return "the device is armed; disarm it first";
    case p::defs::Detail::Unsupported: return "the instance has no aux controller to update";
    case p::defs::Detail::UnknownRef: return "no such instance is running";
    case p::defs::Detail::WrongState: return "the aux update is not in the right state";
    default: return "aux update refused";
    }
}

/// Throws for a refusal. A refused WRITE carries where the device is instead.
std::optional<au::WriteAck> check(const Reply &reply, Op op)
{
    std::optional<au::WriteAck> ack;
    const bool written = op == Op::Write && (reply.result == 0U || is(reply.detail, p::defs::Detail::AuxUpdateOffset) ||
                                             is(reply.detail, p::defs::Detail::AuxUpdateFull));
    if (written) {
        au::WriteAck value;
        p::wire::Reader r(reply.body.data(), reply.body.size());
        if (!au::readWriteAck(r, value)) {
            malformed();
        }
        ack = value;
    } else if (op != Op::Status && !reply.body.empty()) {
        malformed();
    }
    if (reply.result != 0U && !written) {
        throw DeviceError(refusal(reply.detail, op), reply.result, reply.detail, kFamily, code(op));
    }
    if (reply.result == 0U && reply.detail != 0U) {
        malformed();
    }
    return ack;
}

std::array<uint32_t, 3> versionParts(const std::string &text)
{
    std::array<uint32_t, 3> parts{};
    const char *at = text.data();
    const char *const end = at + text.size();
    for (uint32_t &part : parts) {
        const auto [next, error] = std::from_chars(at, end, part);
        if (error != std::errc{}) {
            break;
        }
        at = next != end && *next == '.' ? next + 1 : end;
    }
    return parts;
}

} // namespace

AuxImage describeAuxImage(Bytes bytes)
{
    p::AppDescriptor desc;
    if (bytes.size() > UINT32_MAX || !p::findAppDescriptor(bytes, desc)) {
        throw Error(ErrorKind::Usage, "expected an aux firmware image with a format-" +
                                          std::to_string(p::kAppDescriptorVersion) + " app descriptor");
    }
    AuxImage image;
    image.sha256 = p::sha256(bytes);
    image.elf_sha256 = desc.elf_sha256;
    image.target = au::targetOf(desc);
    image.version = desc.version.data();
    image.bytes = std::move(bytes);
    return image;
}

AuxImage loadAuxImage(const std::string &utf8_path)
{
    // An aux's app region is far smaller; don't read a wrong file whole.
    return describeAuxImage(readImageFile(utf8_path, 16U * 1024U * 1024U, "aux image"));
}

bool auxVersionMatches(const AuxImage &image, const DeviceInfo &main)
{
    return versionParts(image.version) == versionParts(main.firmware_version);
}

bool isAuxBootloader(const AuxImage &image)
{
    const auto link = au::imageLink(image.target.imageName());
    return link && link->bootloader;
}

const char *auxUpdateKindName(Kind kind)
{
    return kind == Kind::Recovery ? "recovery" : "update";
}

const char *auxUpdateStateName(State state)
{
    static constexpr std::array names{"idle",      "entering", "erasing", "receiving",
                                      "verifying", "starting", "done",    "error"};
    const auto i = static_cast<size_t>(state);
    return i < names.size() ? names[i] : "unknown";
}

const char *auxUpdateErrorName(p::defs::AuxUpdateError error)
{
    static constexpr std::array names{"none", "unreachable", "unsupported", "link_version", "board",       "refused",
                                      "hash", "image",       "flash",       "link_lost",    "start_failed",
                                      "rom",  "chip"};
    const auto i = static_cast<size_t>(error);
    return i < names.size() ? names[i] : "unknown";
}

std::string auxUpdateProblem(const AuxUpdateStatus &status)
{
    using E = p::defs::AuxUpdateError;
    const std::string detail = std::to_string(status.error_detail);
    if (status.state != State::Error) {
        return {};
    }
    if (status.kind == Kind::Recovery) {
        switch (status.error) {
        case E::Hash: return "the aux's flash doesn't match the image's SHA-256; recover it again";
        case E::Flash: return "the aux's flash failed at image offset " + detail + "; recover it again";
        case E::StartFailed: return "the aux didn't answer after its bootloader was written";
        case E::Board: return "the bootloader is written, but the aux's board ID is " + detail + ", not the image's";
        default: break;
        }
    }
    switch (status.error) {
    case E::None: break;
    case E::Unreachable: return "the aux doesn't answer; check its power, wiring and node ID, and wire nrst to reach a hung app";
    case E::Unsupported: return "the aux has no bootloader to update it through; flash it directly";
    case E::LinkVersion: return "the aux speaks aux link version " + detail + "; flash it directly";
    case E::Board: return "the image is for another MCU or board than the aux (its board ID is " + detail + ")";
    case E::Refused:
        return "the aux refused request " + std::to_string(status.error_detail >> 8U) + " with answer " +
               std::to_string(status.error_detail & 0xFFU);
    case E::Hash: return "the aux's flash doesn't match the image's SHA-256; update it again";
    case E::Image: return "the aux's bootloader can't start this image";
    case E::Flash: return "the aux's flash failed (status " + detail + "); update it again";
    case E::LinkLost: return "the aux stopped answering or restarted during the update; update it again";
    case E::Rom: {
        static constexpr std::array steps{"enter", "identify", "erase", "write", "read"};
        const auto step = status.error_detail - 1U;
        return "the aux's ROM bootloader didn't answer or refused (" +
               std::string(step < steps.size() ? steps[step] : detail.c_str()) +
               "); check boot0, nrst and the bus, and unplug the aux's USB cable";
    }
    case E::Chip: return "the aux is another chip than the image is for (product ID " + detail + ")";
    case E::StartFailed: return "the new app didn't answer after the update";
    }
    return "the aux update failed (error " + std::to_string(static_cast<uint8_t>(status.error)) + ")";
}

AuxUpdateStatus Client::auxUpdateStatus()
try {
    const auto reply = m_session.request(kFamily, code(Op::Status));
    (void)check(reply, Op::Status);
    AuxUpdateStatus status;
    p::wire::Reader r(reply.body.data(), reply.body.size());
    if (!au::readStatus(r, status) || status.chunk == 0U || status.chunk > au::kChunkBytes ||
        (status.state == State::Error) != (status.error != p::defs::AuxUpdateError::None)) {
        malformed();
    }
    return status;
} catch (Error &e) {
    contextualize(e, kFamily, code(Op::Status), false);
    throw;
}

std::optional<au::WriteAck> Client::auxUpdateMutate(uint8_t op, std::span<const uint8_t> body)
try {
    return check(m_session.request(kFamily, op, body), static_cast<Op>(op));
} catch (Error &e) {
    contextualize(e, kFamily, op, true);
    throw;
}

OperationResult Client::auxUpdateBegin(const au::Begin &begin, Kind kind)
{
    Bytes body(au::kBeginBytes);
    p::wire::Writer w(body.data(), body.size());
    (void)au::writeBegin(w, begin);
    (void)auxUpdateMutate(code(kind == Kind::Recovery ? Op::Recover : Op::Begin), body);
    return {};
}

au::WriteAck Client::auxUpdateWrite(uint32_t offset, std::span<const uint8_t> bytes)
{
    if (bytes.empty() || bytes.size() > au::kChunkBytes) {
        throw Error(ErrorKind::Usage, "aux update chunk must be 1..512 bytes");
    }
    Bytes body(6 + bytes.size());
    p::wire::Writer w(body.data(), body.size());
    w.appendU32Le(offset);
    w.appendU16Le(static_cast<uint16_t>(bytes.size()));
    w.appendBytes(bytes.data(), bytes.size());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): check() throws for a WRITE without an ack
    return *auxUpdateMutate(code(Op::Write), body);
}

OperationResult Client::auxUpdateFinish()
{
    (void)auxUpdateMutate(code(Op::Finish));
    return {};
}

OperationResult Client::auxUpdateAbort()
{
    (void)auxUpdateMutate(code(Op::Abort));
    return {};
}

namespace {

/// A whole job of either kind, from BEGIN or RECOVER to its end.
AuxUpdateStatus runJob(Client &client, au::NodeRef node, const AuxImage &image, Kind kind,
                       std::chrono::milliseconds stall, const AuxUpdateProgress &progress)
{
    using Clock = std::chrono::steady_clock;
    const std::string job = kind == Kind::Recovery ? "aux recovery" : "aux update";
    const auto size = static_cast<uint32_t>(image.bytes.size());
    // False: ask STATUS where the device is. The reply was lost or malformed, or
    // the update ended or was aborted since the last STATUS. Every request may
    // be sent again: BEGIN repeats the active update, a WRITE carries the same
    // bytes.
    const auto settled = [](const auto &request) {
        try {
            request();
            return true;
        } catch (const DeviceError &e) {
            if (!is(e.detail, p::defs::Detail::WrongState)) {
                throw;
            }
            return false;
        } catch (const Error &e) {
            if (!settledByStatus(e)) {
                throw;
            }
            return false;
        }
    };
    const auto ours = [&](const AuxUpdateStatus &s) {
        return s.kind == kind && s.node == node && s.size == size && s.sha256 == image.sha256;
    };

    bool begun = false; // known to be ours: only then is it ours to abort
    try {
        const auto begin = [&] { (void)client.auxUpdateBegin({node, size, image.sha256, image.target}, kind); };
        for (unsigned sent = 1; !settled(begin); ++sent) {
            // STATUS keeps an earlier update of the same image: only an
            // active one shows that BEGIN arrived.
            const AuxUpdateStatus status = client.auxUpdateStatus();
            if (ours(status) && au::isActive(status.state)) {
                break;
            }
            if (sent == kBegins) {
                throw Error(ErrorKind::Timeout, "the device didn't answer the " + job + "'s begin");
            }
        }
        begun = true;
        AuxUpdateStatus last;
        auto moved = Clock::now();
        while (true) {
            const AuxUpdateStatus status = client.auxUpdateStatus();
            if (!ours(status) || status.state == State::Idle) {
                begun = false; // not this update to abort
                throw Error(ErrorKind::Protocol, "the device no longer runs this " + job + "; it was aborted or the device rebooted");
            }
            if (progress && !progress(status)) {
                throw Error(ErrorKind::Usage, job + " cancelled");
            }
            if (status.state == State::Done) {
                return status;
            }
            if (status.state == State::Error) {
                begun = false; // over already, and STATUS keeps saying why
                throw Error(ErrorKind::Rejected, auxUpdateProblem(status));
            }
            if (status != last) {
                last = status;
                moved = Clock::now();
            } else if (Clock::now() - moved > stall) {
                throw Error(ErrorKind::Timeout, "the " + job + " made no progress");
            }
            if (status.state != State::Receiving) {
                std::this_thread::sleep_for(kPoll);
                continue;
            }
            au::WriteAck at{status.next_offset, status.free};
            while (at.next_offset < size) {
                const auto n = std::min<uint32_t>(status.chunk, size - at.next_offset);
                if (at.free < n) {
                    break;
                }
                const uint32_t from = at.next_offset;
                if (!settled([&] { at = client.auxUpdateWrite(from, std::span(image.bytes).subspan(from, n)); }) ||
                    at.next_offset != from + n) {
                    break; // STATUS says where it is
                }
            }
            if (at.next_offset == size) {
                (void)settled([&] { (void)client.auxUpdateFinish(); });
                std::this_thread::sleep_for(kPoll);
            } else {
                std::this_thread::sleep_for(kFullPoll);
            }
        }
    } catch (Error &e) {
        if (begun) {
            std::string message = e.what();
            try {
                (void)client.auxUpdateAbort();
                message += kind == Kind::Recovery
                               ? "; aborted: the aux may have no bootloader now, so run the recovery again"
                               : "; aborted: run the same update again to go on";
            } catch (const Error &) {
                message += "; cleanup uncertain: reconnect and inspect aux-update-status";
                e.outcome_unknown = true; // the device may still hold the update
            }
            e.setMessage(message);
        } else if ((e.kind == ErrorKind::Timeout || e.kind == ErrorKind::Protocol) && e.op != 0U) {
            e.setMessage(std::string(e.what()) + "; the " + job + " may have begun: inspect aux-update-status");
        }
        throw;
    }
}

} // namespace

AuxUpdateStatus auxUpdate(Client &client, au::NodeRef node, const AuxImage &image, const AuxUpdateOptions &options,
                          const AuxUpdateProgress &progress)
{
    if (isAuxBootloader(image)) {
        throw Error(ErrorKind::Usage, "the image " + std::string(image.target.imageName()) +
                                          " is an aux bootloader, which only a recovery writes");
    }
    const DeviceInfo main = client.info();
    if (!options.allow_version_mismatch && !auxVersionMatches(image, main)) {
        throw Error(ErrorKind::Usage, "the image is version " + image.version + " but the main controller runs " +
                                          main.firmware_version + "; an aux of another version blocks ARM");
    }
    return runJob(client, node, image, Kind::Update, options.stall, progress);
}

AuxUpdateStatus auxRecover(Client &client, au::NodeRef node, const AuxImage &image, const AuxRecoverOptions &options,
                           const AuxUpdateProgress &progress)
{
    if (!isAuxBootloader(image)) {
        throw Error(ErrorKind::Usage, "the image " + std::string(image.target.imageName()) + " is not an aux bootloader");
    }
    return runJob(client, node, image, Kind::Recovery, options.stall, progress);
}

} // namespace drivelink
