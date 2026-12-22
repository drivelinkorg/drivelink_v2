#include "drivelink/aux_update.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <optional>
#include <thread>

#include "drivelink/protocol/gen/registry.hpp"

namespace drivelink {
namespace p = protocol;
namespace au = p::aux_update;
namespace {

using Op = p::defs::AuxUpdateOp;
using State = p::defs::AuxUpdateState;
constexpr auto kFamily = static_cast<uint8_t>(p::defs::Family::AuxUpdate);
constexpr auto kPoll = std::chrono::milliseconds(20);
constexpr auto kFullPoll = std::chrono::milliseconds(5);

uint8_t code(Op op) { return static_cast<uint8_t>(op); }
bool is(uint8_t detail, p::defs::Detail expected) { return detail == static_cast<uint8_t>(expected); }
[[noreturn]] void malformed() { throw Error(ErrorKind::Protocol, "malformed aux update response"); }

std::string refusal(uint8_t detail)
{
    switch (static_cast<p::defs::Detail>(detail)) {
    case p::defs::Detail::AuxUpdateActive: return "another aux update is active; wait for it or run aux-update-abort";
    case p::defs::Detail::AuxUpdateImage: return "the image is not built for the aux's bus and clock";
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
        throw DeviceError(refusal(reply.detail), reply.result, reply.detail, kFamily, code(op));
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
    const std::u8string utf8(utf8_path.begin(), utf8_path.end());
    std::ifstream file(std::filesystem::path(utf8), std::ios::binary | std::ios::ate);
    const auto size = file ? static_cast<std::streamoff>(file.tellg()) : 0;
    // An aux's app region is far smaller; don't read a wrong file whole.
    if (size <= 0 || size > 16 * 1024 * 1024) {
        throw Error(ErrorKind::Usage, "cannot open the aux image, or its size is out of range");
    }
    Bytes bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size)) {
        throw Error(ErrorKind::Usage, "cannot read the aux image");
    }
    return describeAuxImage(std::move(bytes));
}

bool auxVersionMatches(const AuxImage &image, const DeviceInfo &main)
{
    return versionParts(image.version) == versionParts(main.firmware_version);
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
                                      "hash", "image",       "flash",       "link_lost",    "start_failed"};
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

OperationResult Client::auxUpdateBegin(const au::Begin &begin)
try {
    Bytes body(au::kBeginBytes);
    p::wire::Writer w(body.data(), body.size());
    (void)au::writeBegin(w, begin);
    (void)check(m_session.request(kFamily, code(Op::Begin), body), Op::Begin);
    return {};
} catch (Error &e) {
    contextualize(e, kFamily, code(Op::Begin), true);
    throw;
}

au::WriteAck Client::auxUpdateWrite(uint32_t offset, std::span<const uint8_t> bytes)
try {
    if (bytes.empty() || bytes.size() > au::kChunkBytes) {
        throw Error(ErrorKind::Usage, "aux update chunk must be 1..512 bytes");
    }
    Bytes body(6 + bytes.size());
    p::wire::Writer w(body.data(), body.size());
    w.appendU32Le(offset);
    w.appendU16Le(static_cast<uint16_t>(bytes.size()));
    w.appendBytes(bytes.data(), bytes.size());
    return *check(m_session.request(kFamily, code(Op::Write), body), Op::Write);
} catch (Error &e) {
    contextualize(e, kFamily, code(Op::Write), true);
    throw;
}

OperationResult Client::auxUpdateFinish()
try {
    (void)check(m_session.request(kFamily, code(Op::Finish)), Op::Finish);
    return {};
} catch (Error &e) {
    contextualize(e, kFamily, code(Op::Finish), true);
    throw;
}

OperationResult Client::auxUpdateAbort()
try {
    (void)check(m_session.request(kFamily, code(Op::Abort)), Op::Abort);
    return {};
} catch (Error &e) {
    contextualize(e, kFamily, code(Op::Abort), true);
    throw;
}

AuxUpdateStatus auxUpdate(Client &client, au::NodeRef node, const AuxImage &image, const AuxUpdateOptions &options,
                          const std::function<bool(const AuxUpdateStatus &)> &progress)
{
    using Clock = std::chrono::steady_clock;
    const DeviceInfo main = client.info();
    if (!options.allow_version_mismatch && !auxVersionMatches(image, main)) {
        throw Error(ErrorKind::Usage, "the image is version " + image.version + " but the main controller runs " +
                                          main.firmware_version + "; an aux of another version blocks ARM");
    }
    const auto size = static_cast<uint32_t>(image.bytes.size());
    // Every request but BEGIN may be repeated: a WRITE carries the same bytes,
    // and STATUS says where the device is after a lost reply.
    const auto settled = [](const auto &request) {
        try {
            request();
            return true;
        } catch (const Error &e) {
            if (e.kind != ErrorKind::Timeout) {
                throw;
            }
            return false;
        }
    };
    const auto ours = [&](const AuxUpdateStatus &s) { return s.node == node && s.size == size && s.sha256 == image.sha256; };

    bool begun = false;
    try {
        const auto begin = [&] { (void)client.auxUpdateBegin({node, size, image.sha256, image.target}); };
        begun = true;
        if (!settled(begin) && !ours(client.auxUpdateStatus())) {
            begin(); // it never arrived
        }
        AuxUpdateStatus last;
        auto moved = Clock::now();
        while (true) {
            const AuxUpdateStatus status = client.auxUpdateStatus();
            if (!ours(status) || status.state == State::Idle) {
                begun = false; // not this update to abort
                throw Error(ErrorKind::Protocol, "the device no longer runs this aux update; it was aborted or the device rebooted");
            }
            if (progress && !progress(status)) {
                throw Error(ErrorKind::Usage, "aux update cancelled");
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
            } else if (Clock::now() - moved > options.stall) {
                throw Error(ErrorKind::Timeout, "the aux update made no progress");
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
        // A refused BEGIN left nothing, or another host's update, to abort.
        const bool refused = dynamic_cast<const DeviceError *>(&e) != nullptr && e.op == code(Op::Begin);
        if (begun && !refused) {
            std::string message = e.what();
            try {
                (void)client.auxUpdateAbort();
                message += "; aborted: run the same update again to go on";
            } catch (const Error &) {
                message += "; cleanup uncertain: reconnect and inspect aux-update-status";
            }
            e.setMessage(message);
        }
        throw;
    }
}

} // namespace drivelink
