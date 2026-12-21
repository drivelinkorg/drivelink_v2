// core: the link settings and their trial. Staging and its refusals, the trial a
// boot runs at most once, confirm (late, twice, with a failing store), timeout,
// crash, UART failure, power loss at every write, safe mode, FACTORY_RESET, OTA
// and the wire; the transport (multi_controller/D-169), the recovery trial (multi_controller/D-170) and the
// board's system descriptor (multi_controller/D-173).

#include "doctest.h"

#include <array>
#include <memory>
#include <utility>
#include <vector>

#include "core/boot.hpp"
#include "core/command_service.hpp"
#include "core/config_blob.hpp"
#include "core/core.hpp"
#include "core/link_settings.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_kv.hpp"
#include "core_os/native_ota.hpp"
#include "core_test_modules.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"
#include "drivelink/protocol/link.hpp"

using namespace testmod;
using core::Detail;
using core::LinkSettings;
using core::Result;
namespace linkstore = core::linkstore;
namespace native = core_os::native;

namespace {

namespace sys = drivelink::protocol::defs::system;
namespace hw = drivelink::hwcaps;
namespace cw = drivelink::protocol::core_wire;
constexpr uint8_t kSys = drivelink::protocol::defs::kSystemTypeId;
constexpr uint8_t kCtl = core::kFactoryControlLoop;
constexpr int64_t kSecond = 1000000;

const LinkSettings kFactory{3, 43, 44};
/// The WeAct's factory link: USB, its UART option on PD8/PD9.
const LinkSettings kUsb{3, 0x38, 0x39, hw::LinkTransport::UsbCdc};
const LinkSettings kWeactUart{3, 0x38, 0x39};

struct Device {
    core_os::KvStore store;
    core::LinkBoot link; ///< what the last boot decided
    std::unique_ptr<core::Core> core;

    Device()
    {
        reset();
        native::resetBootInfo();
        native::setOtaImageUnconfirmed(false);
    }
    ~Device()
    {
        native::setOtaImageUnconfirmed(false);
        native::resetBootInfo();
    }

    const hw::Board *board = &hw::kBoardEsp32s3Devkit; ///< of the last boot

    /// Reset and boot; `fail_uart` links fail to open, in order. `recovery`:
    /// the board's recovery key was down at reset.
    core::Core &boot(int fail_uart = 0, const hw::Board &on = hw::kBoardEsp32s3Devkit, bool recovery = false)
    {
        static core::SystemTypeStorage system_type;
        board = &on;
        core.reset();
        const uint32_t crashes = core_os::loadCrashCount();
        const bool crash = core_os::resetWasCrash();
        const core_os::PsramMode psram = core_os::psramMode();
        reset(); // a power-on; put the reset cause and the PSRAM back
        core_os::storeCrashCount(crashes);
        native::setResetWasCrash(crash);
        native::setPsramMode(psram);
        core::BootPlan plan = core::loadBoot(store, core::countBoot(), on, recovery);
        for (; fail_uart > 0; --fail_uart) {
            CHECK(core::fallBackLink(plan.link, -5));
        }
        link = plan.link;
        core::CoreConfig cfg;
        cfg.board = &on;
        cfg.system_type = &core::systemTypeFor(on, system_type);
        core::BringUp up = core::bringUp(std::move(plan), cfg, kTypes);
        REQUIRE(up.status.ok());
        core = std::move(up.core);
        REQUIRE(core->start().ok());
        return *core;
    }

    core::Status set(std::vector<std::pair<uint16_t, uint32_t>> values)
    {
        std::vector<core::SetEntry> entries;
        for (const auto &[id, value] : values) {
            entries.push_back({ref(kSys, 0, id), value});
        }
        std::vector<uint32_t> applied(entries.size());
        return core->params().set(entries, applied);
    }
    core::Status setPin(uint8_t inst, uint16_t id, uint32_t pin)
    {
        const core::SetEntry e = entry(act::kTypeId, inst, id, pin);
        uint32_t applied = 0;
        return core->params().set({&e, 1}, {&applied, 1});
    }
    void stage(const LinkSettings &l)
    {
        REQUIRE(set({{sys::kLinkBaud, l.baud},
                     {sys::kLinkTxPin, l.tx_pin},
                     {sys::kLinkRxPin, l.rx_pin},
                     {sys::kLinkTransport, static_cast<uint32_t>(l.transport)}})
                    .result == Result::PendingReboot);
    }
    void stageAndSave(const LinkSettings &l)
    {
        stage(l);
        REQUIRE(core->save().ok());
    }
    LinkSettings running()
    {
        return read([&](std::span<const core::Ref> r, std::span<uint32_t> v) { return core->params().get(r, v); });
    }
    LinkSettings pending()
    {
        return read([&](std::span<const core::Ref> r, std::span<uint32_t> v) { return core->getPending(r, v); });
    }
    linkstore::Records records() { return linkstore::load(store, *board); }

private:
    template <typename Get> LinkSettings read(Get get)
    {
        const std::array<core::Ref, 4> refs{ref(kSys, 0, sys::kLinkBaud), ref(kSys, 0, sys::kLinkTxPin),
                                            ref(kSys, 0, sys::kLinkRxPin), ref(kSys, 0, sys::kLinkTransport)};
        std::array<uint32_t, 4> v{};
        REQUIRE(get(refs, v).ok());
        return {static_cast<uint8_t>(v[0]), static_cast<uint8_t>(v[1]), static_cast<uint8_t>(v[2]),
                static_cast<hw::LinkTransport>(v[3])};
    }
};

/// The arg0 (the link) of the `core.LinkReverted` reports, in order.
std::vector<uint32_t> revertedLinks()
{
    const auto &code = drivelink::protocol::defs::diag::codes::core::kLinkReverted;
    std::vector<uint32_t> out;
    for (const auto &r : native::recordedReports()) {
        if (r.code.code == code.code && r.code.source == code.source) {
            out.push_back(r.arg0);
        }
    }
    return out;
}

/// The causes of the `core.LinkReverted` reports, in order.
std::vector<uint32_t> reverts()
{
    const auto &code = drivelink::protocol::defs::diag::codes::core::kLinkReverted;
    std::vector<uint32_t> out;
    for (const auto &r : native::recordedReports()) {
        if (r.code.code == code.code && r.code.source == code.source) {
            out.push_back(r.arg1);
        }
    }
    return out;
}

bool is(const core::Status &st, Result result, Detail detail)
{
    return st.result == result && st.detail == detail;
}

} // namespace

TEST_CASE("Link: a board with no UART link refuses link settings and leaves every pin to modules")
{
    namespace lp = drivelink::protocol::defs::loop;
    static const hw::Board usb_only = [] {
        hw::Board b = hw::kBoardWeactMiniStm32h723;
        b.link_tx_pin = hw::kNoPin;
        b.link_rx_pin = hw::kNoPin;
        return b;
    }();
    Device d;
    d.boot(0, usb_only);
    CHECK(d.link.running.transport == hw::LinkTransport::UsbCdc);
    CHECK(d.core->linkTransport() == hw::LinkTransport::UsbCdc);
    CHECK_FALSE(d.core->linkChangePending());
    CHECK(d.core->confirmLink(0).detail == Detail::UartSettingsUnavailable);
    const auto link = d.set({{sys::kLimitsLoops, 3}, {sys::kLinkTxPin, 42}});
    CHECK(link.detail == Detail::UartSettingsUnavailable);
    CHECK(link.index == 1);
    CHECK_FALSE(d.core->pendingReboot());

    const core::Ref placement{lp::kTypeId, kCtl, lp::kCore};
    uint32_t actual = UINT32_MAX;
    REQUIRE(d.core->params().get({&placement, 1}, {&actual, 1}).ok());
    CHECK(actual == 0);
    const core::SetEntry unavailable{placement, 1};
    CHECK(d.core->params().set({&unavailable, 1}, {&actual, 1}).detail == Detail::LoopCoreUnavailable);

    uint8_t instance = 255;
    REQUIRE(d.core->addInstance(act::kTypeId, kCtl, "pwm", instance).accepted());
    CHECK(d.setPin(instance, act::kPin, 0x38).accepted());
    CHECK(d.setPin(instance, act::kPin, 0x39).accepted());
    CHECK(d.core->save().ok());
    CHECK(d.records().state == linkstore::TrialState::None);
}

TEST_CASE("Link: the WeAct runs USB, its UART option's pins stay module pins, and a switch to UART is a 120 s trial")
{
    Device d;
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    CHECK(core::factoryLink(hw::kBoardWeactMiniStm32h723) == kUsb);
    CHECK(d.link.running == kUsb);
    CHECK(d.running() == kUsb);
    CHECK(d.core->linkTransport() == hw::LinkTransport::UsbCdc);
    CHECK(kUsb.pins() == hw::PinSet{});
    CHECK(kUsb.diagArg() == 0U);
    CHECK_FALSE(d.core->linkChangePending());
    CHECK(is(d.core->confirmLink(core_os::nowUs()), Result::InvalidArgument, Detail::NoLinkTrial));

    // PD8 and PD9 are a module's while the link is USB, and then no UART link takes them.
    uint8_t inst = 0;
    REQUIRE(d.core->addInstance(act::kTypeId, kCtl, "a", inst).accepted());
    REQUIRE(d.setPin(inst, act::kPin, 0x38).result == Result::PendingReboot);
    CHECK(is(d.set({{sys::kLinkTransport, 1}}), Result::InvalidArgument, Detail::GpioConflict));
    REQUIRE(d.core->discardPending().ok());
    // Nor a pair no UART joins.
    CHECK(is(d.set({{sys::kLinkTransport, 1}, {sys::kLinkRxPin, 0x0A}}), Result::InvalidArgument,
             Detail::GpioNotAllowed)); // PD8 with PA10
    CHECK(is(d.set({{sys::kLinkTransport, 3}}), Result::InvalidArgument, Detail::BadEnum));
    // Pins alone wait for a switch, as the rate does.
    REQUIRE(d.set({{sys::kLinkBaud, 5}}).result == Result::PendingReboot);
    CHECK(d.pending() == LinkSettings{5, 0x38, 0x39, hw::LinkTransport::UsbCdc});
    REQUIRE(d.core->discardPending().ok());

    REQUIRE(d.core->addInstance(act::kTypeId, kCtl, "a", inst).accepted());
    d.stage(kWeactUart);
    CHECK(d.pending() == kWeactUart);
    // Now PD8 is the staged link's.
    CHECK(is(d.setPin(inst, act::kPin, 0x38), Result::InvalidArgument, Detail::GpioNotAllowed));
    REQUIRE(d.core->save().ok());
    CHECK(d.records().state == linkstore::TrialState::Armed);
    CHECK(d.records().trial == kWeactUart);

    d.boot(0, hw::kBoardWeactMiniStm32h723);
    REQUIRE(d.link.trial);
    CHECK(d.running() == kWeactUart);
    CHECK(d.core->linkTransport() == hw::LinkTransport::Uart);
    const uint32_t left = d.core->linkTrialRemainingMs(core_os::nowUs());
    CHECK(left > 30000); // a new transport: 120 s
    CHECK(left <= 120000);
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kWeactUart);
    CHECK(is(d.setPin(inst, act::kPin, 0x39), Result::InvalidArgument, Detail::GpioNotAllowed));

    // Back to USB, unconfirmed: it reverts to UART, and USB is told as arg0 0.
    d.stageAndSave(kUsb);
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    REQUIRE(d.link.trial);
    CHECK(d.running() == kUsb);
    CHECK(d.core->linkTrialRemainingMs(core_os::nowUs()) > 30000);
    CHECK(is(d.setPin(inst, act::kPin, 0x39), Result::InvalidArgument, Detail::GpioNotAllowed)); // confirmed's
    const int64_t end = core_os::nowUs() + (121 * kSecond);
    CHECK_FALSE(d.core->serviceLink(end));
    CHECK(revertedLinks() == std::vector<uint32_t>{0U});
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertTimeout});
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    CHECK(d.running() == kWeactUart);

    // A UART that does not open falls back to the factory USB link.
    d.boot(1, hw::kBoardWeactMiniStm32h723);
    CHECK(d.running() == kUsb);
    CHECK(d.core->linkTransport() == hw::LinkTransport::UsbCdc);
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertOpen});
    CHECK(d.pending() == kWeactUart); // nothing stored
}

TEST_CASE("Link: on a USB link a change of the UART values is stored at once, with no trial")
{
    const LinkSettings fast{7, 0x38, 0x39, hw::LinkTransport::UsbCdc};
    CHECK_FALSE(fast.needsTrial(kUsb)); // USB to USB
    CHECK(kWeactUart.needsTrial(kUsb));
    CHECK(kUsb.needsTrial(kWeactUart));
    CHECK_FALSE(kUsb.needsTrial(kUsb));

    Device d;
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    d.stage(fast);
    CHECK(d.core->linkChangePending()); // staged, as any reboot setting
    REQUIRE(d.core->save().ok());
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK(d.records().confirmed == fast);
    CHECK_FALSE(d.core->linkChangePending());
    CHECK(d.pending() == fast);

    d.boot(0, hw::kBoardWeactMiniStm32h723);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == fast);
    CHECK(d.core->linkTransport() == hw::LinkTransport::UsbCdc);

    // The stored values are what a later switch to UART tries.
    const LinkSettings uart{7, 0x38, 0x39, hw::LinkTransport::Uart};
    d.stageAndSave(uart);
    CHECK(d.records().state == linkstore::TrialState::Armed);
    d.boot(0, hw::kBoardWeactMiniStm32h723);
    REQUIRE(d.link.trial);
    CHECK(d.running() == uart);
}

TEST_CASE("Link: a transport the board does not offer is refused")
{
    Device d;
    d.boot();
    CHECK(is(d.set({{sys::kLinkTransport, 2}}), Result::InvalidArgument, Detail::TransportUnavailable));
    CHECK(d.pending() == kFactory);
    CHECK_FALSE(d.core->pendingReboot());
}

TEST_CASE("Link: a recovery boot runs the factory link as a trial that stores nothing (multi_controller/D-170)")
{
    const hw::Board &weact = hw::kBoardWeactMiniStm32h723;
    Device d;
    d.boot(0, weact);
    d.stageAndSave(kWeactUart);
    d.boot(0, weact);
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());

    // Unconfirmed: the reboot after it runs the saved link again, quietly.
    d.boot(0, weact, true);
    REQUIRE(d.link.trial);
    CHECK(d.link.recovery);
    CHECK(d.running() == kUsb);
    CHECK(d.core->linkTransport() == hw::LinkTransport::UsbCdc);
    CHECK(d.pending() == kWeactUart);
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK(d.records().confirmed == kWeactUart);
    const uint32_t left = d.core->linkTrialRemainingMs(core_os::nowUs());
    CHECK(left > 30000);
    CHECK(left <= 120000);
    CHECK_FALSE(d.core->serviceLink(core_os::nowUs() + (121 * kSecond)));
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertTimeout});
    d.boot(0, weact);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kWeactUart);
    CHECK(reverts().empty());

    // A recovery boot drops a saved change not tried yet: the next link is the
    // confirmed one (its pins stay closed), and a reset without K1 runs it.
    d.stageAndSave({5, 0x38, 0x39});
    d.boot(0, weact, true);
    REQUIRE(d.link.recovery);
    CHECK_FALSE(d.link.deferred);
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK(d.pending() == kWeactUart);
    CHECK(d.link.next() == kWeactUart);
    d.boot(0, weact);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kWeactUart);

    // LINK_CONFIRM of a recovery trial keeps USB.
    d.stageAndSave({5, 0x38, 0x39});
    d.boot(0, weact, true);
    REQUIRE(d.link.recovery);
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    CHECK(d.records().confirmed == kUsb);
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK(d.pending() == kUsb);
    d.boot(0, weact);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kUsb);

    // On the factory link already, the key changes nothing.
    d.boot(0, weact, true);
    CHECK_FALSE(d.link.trial);
    CHECK_FALSE(d.link.recovery);
}

TEST_CASE("Link: the board's system descriptor carries its link defaults and keeps the generated hash")
{
    core::SystemTypeStorage storage;
    const auto &s3 = core::systemTypeFor(hw::kBoardEsp32s3Devkit, storage);
    CHECK(&s3 == &sys::kDesc); // the YAML's defaults are the S3's
    CHECK(core::isBoardSystemType(s3, hw::kBoardEsp32s3Devkit));

    const auto &weact = core::systemTypeFor(hw::kBoardWeactMiniStm32h723, storage);
    CHECK(&weact == &storage.desc);
    CHECK(core::linkFrom(weact, {}) == kUsb);
    CHECK(core::isBoardSystemType(weact, hw::kBoardWeactMiniStm32h723));
    CHECK_FALSE(core::isBoardSystemType(weact, hw::kBoardEsp32s3Devkit));
    CHECK(core::isBoardSystemType(sys::kDesc, hw::kBoardWeactMiniStm32h723)); // the generated one is never an override

    // Any other change is an override.
    core::SystemTypeStorage other;
    other.items = storage.items;
    other.desc = storage.desc;
    other.desc.items = other.items;
    other.items[0].default_bits ^= 1U;
    if (other.items[0].id == sys::kLinkBaud || other.items[0].id == sys::kLinkTransport) {
        other.items[1].default_bits ^= 1U;
    }
    CHECK_FALSE(core::isBoardSystemType(other.desc, hw::kBoardWeactMiniStm32h723));

    // GET_INFO's descriptor hash is the generated one on both boards.
    Device a;
    a.boot();
    Device b;
    b.boot(0, hw::kBoardWeactMiniStm32h723);
    auto sa = std::make_unique<core::CommandService>(*a.core, core::DeviceInfo{});
    auto sb = std::make_unique<core::CommandService>(*b.core, core::DeviceInfo{});
    std::array<uint8_t, 1024> oa{};
    std::array<uint8_t, 1024> ob{};
    const std::vector<uint8_t> info{cw::kVersion, 7, 1, 1};
    const size_t na = sa->handle(info, oa);
    const size_t nb = sb->handle(info, ob);
    REQUIRE(na > 20);
    REQUIRE(nb > 20);
    const auto hashOf = [](const std::array<uint8_t, 1024> &out) {
        drivelink::protocol::wire::Reader r(out.data() + 6, out.size() - 6U);
        (void)r.readU8(); // protocol version
        for (int i = 0; i < 2; ++i) { // firmware version, build id
            r.skip(r.readU16Le());
        }
        return r.readU32Le();
    };
    CHECK(hashOf(oa) == hashOf(ob));
}

TEST_CASE("Link: the factory link runs, and nothing is written until a change is saved")
{
    Device d;
    d.boot();
    CHECK(core::factoryLink(hw::kBoardEsp32s3Devkit) == kFactory);
    CHECK(kFactory.rate() == 921600);
    CHECK(d.link.running == kFactory);
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kFactory);
    CHECK(d.pending() == kFactory);
    CHECK(d.core->linkTrialRemainingMs(0) == 0);
    REQUIRE(d.core->save().ok());
    CHECK_FALSE(native::hasKey(d.store, "link", "trial"));
    CHECK_FALSE(native::hasKey(d.store, "link", "conf_a"));
    CHECK_FALSE(native::hasKey(d.store, "link", "conf_b"));
    CHECK(reverts().empty());
}

TEST_CASE("Link: a confirmed trial stays")
{
    Device d;
    d.boot();
    const LinkSettings fast{5, 43, 44};
    d.stage(fast);
    CHECK(d.running() == kFactory);
    CHECK(d.pending() == fast);
    CHECK(d.core->pendingReboot());
    CHECK(d.core->linkChangePending());
    CHECK(d.records().state == linkstore::TrialState::None); // SAVE writes it
    REQUIRE(d.core->save().ok());
    CHECK(d.records().state == linkstore::TrialState::Armed);
    CHECK(d.records().confirmed == kFactory);

    const int64_t before = core_os::nowUs();
    d.boot();
    CHECK(d.records().state == linkstore::TrialState::Used); // before the UART opens
    CHECK(d.link.trial);
    CHECK(d.link.running == fast);
    CHECK(d.running() == fast);
    CHECK(d.pending() == kFactory); // the next boot's, unless confirmed
    CHECK_FALSE(d.core->pendingReboot());
    CHECK(d.core->linkTrialActive());
    const uint32_t left = d.core->linkTrialRemainingMs(core_os::nowUs());
    CHECK(left <= 30000);
    CHECK(left > 30000 - 5000);
    CHECK(d.core->linkTrialRemainingMs(before + (40 * kSecond)) == 1); // never 0 during one

    // SAVE leaves the link alone during the trial.
    REQUIRE(d.core->setName("x").ok());
    REQUIRE(d.core->save().ok());
    CHECK(d.records().state == linkstore::TrialState::Used);

    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    CHECK_FALSE(d.core->linkTrialActive());
    CHECK(d.core->linkTrialRemainingMs(core_os::nowUs()) == 0);
    CHECK(d.pending() == fast);
    CHECK(d.records().confirmed == fast);
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK_FALSE(d.core->serviceLink(core_os::nowUs() + (500 * kSecond)));
    // Once: a second one has nothing to confirm.
    CHECK(is(d.core->confirmLink(core_os::nowUs()), Result::InvalidArgument, Detail::NoLinkTrial));

    d.boot();
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == fast);
    CHECK(d.pending() == fast);
    CHECK(reverts().empty());

    // And the next change starts from it, in the other slot.
    const LinkSettings slow{0, 5, 6};
    d.stageAndSave(slow);
    d.boot();
    CHECK(d.link.trial);
    const uint32_t pins_left = d.core->linkTrialRemainingMs(core_os::nowUs());
    CHECK(pins_left > 30000); // a pin changed: 120 s
    CHECK(pins_left <= 120000);
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.boot();
    CHECK(d.running() == slow);
    CHECK(d.records().gen == 2);
}

TEST_CASE("Link: an unconfirmed trial times out, disarms, reports and reverts; a late confirm changes nothing")
{
    Device d;
    d.boot();
    d.stageAndSave({7, 43, 44});
    d.boot();
    const int64_t now = core_os::nowUs();
    CHECK_FALSE(d.core->serviceLink(now + (29 * kSecond)));
    CHECK(reverts().empty());
    const int64_t end = now + (31 * kSecond);
    // Past its time, even before the service saw it.
    CHECK(is(d.core->confirmLink(end), Result::InvalidArgument, Detail::NoLinkTrial));
    CHECK_FALSE(d.core->serviceLink(end));
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertTimeout});
    CHECK(d.core->armStatus() == core::ArmStatus::Disarmed);
    CHECK(d.core->linkTrialActive()); // still no ARM
    CHECK(is(d.core->confirmLink(now), Result::InvalidArgument, Detail::NoLinkTrial));
    CHECK_FALSE(d.core->serviceLink(end + (kSecond / 4))); // the report leaves first
    CHECK(d.core->serviceLink(end + kSecond));
    CHECK(reverts().size() == 1);

    d.boot();
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kFactory);
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertReset});
    CHECK(d.records().state == linkstore::TrialState::None);
    d.boot();
    CHECK(reverts().empty()); // told once
    CHECK(d.running() == kFactory);
}

TEST_CASE("Link: a crash, a reboot or a power loss during a trial reverts it; a crash loop ends on the confirmed link")
{
    Device d;
    d.boot();
    const LinkSettings wanted{4, 43, 44};
    d.stageAndSave(wanted);
    core_os::native::setResetWasCrash(true); // the trial boot itself follows a crash
    d.boot();
    CHECK(d.link.trial);
    for (int i = 0; i < 4; ++i) {
        d.boot(); // crashes again and again
        CHECK_FALSE(d.link.trial);
        CHECK(d.running() == kFactory);
    }
    CHECK(d.core->safeMode());
}

TEST_CASE("Link: safe mode runs the confirmed link and keeps a saved trial for the next normal boot")
{
    Device d;
    d.boot();
    const LinkSettings fast{6, 43, 44};
    d.stageAndSave(fast);
    d.boot();
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    const LinkSettings next{1, 43, 44};
    d.stageAndSave(next);
    core_os::storeCrashCount(5);
    native::setResetWasCrash(true);
    d.boot();
    REQUIRE(d.core->safeMode());
    CHECK(d.running() == fast); // not the default, as the other settings
    CHECK(d.pending() == next);
    CHECK(is(d.core->confirmLink(core_os::nowUs()), Result::InvalidArgument, Detail::NoLinkTrial));
    CHECK(d.core->linkChangePending());
    REQUIRE(d.core->save().ok()); // SAVE keeps it
    CHECK(d.records().state == linkstore::TrialState::Armed);
    REQUIRE(d.core->exitSafeMode().ok());
    native::setResetWasCrash(false);
    d.boot();
    CHECK(d.link.trial);
    CHECK(d.running() == next);
}

TEST_CASE("Link: a UART that does not open falls back: trial, confirmed, factory")
{
    Device d;
    d.boot();
    const LinkSettings confirmed{2, 5, 6};
    d.stageAndSave(confirmed);
    d.boot();
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.stageAndSave({7, 7, 8});

    d.boot(1); // the trial's UART
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == confirmed);
    CHECK(d.pending() == confirmed);
    CHECK_FALSE(d.core->linkTrialActive());
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertOpen});
    d.boot();
    CHECK(d.running() == confirmed); // not tried again

    d.boot(1); // the confirmed one's
    CHECK(d.running() == kFactory);
    CHECK(d.pending() == confirmed); // nothing stored
    CHECK_FALSE(d.core->linkTrialActive());
    CHECK_FALSE(d.core->linkChangePending());
    CHECK(is(d.core->confirmLink(core_os::nowUs()), Result::InvalidArgument, Detail::NoLinkTrial));
    REQUIRE(d.core->save().ok());
    CHECK(d.records().confirmed == confirmed);

    core::LinkBoot last = d.link;
    CHECK_FALSE(core::fallBackLink(last, -5)); // the factory link is the last
    d.boot();
    CHECK(d.running() == confirmed);
}

TEST_CASE("Link: power loss at every write of SAVE leaves the old link, or a trial that reverts")
{
    const LinkSettings wanted{5, 10, 11};
    uint32_t writes = 0;
    {
        Device d;
        d.boot();
        d.stage(wanted);
        const uint32_t start = native::writeCount(d.store);
        REQUIRE(d.core->save().ok());
        writes = native::writeCount(d.store) - start;
    }
    REQUIRE(writes >= 5); // two loops, the system, the layout, the trial last
    for (uint32_t n = 0; n <= writes; ++n) {
        for (const bool tear : {false, true}) {
            CAPTURE(n);
            CAPTURE(tear);
            Device d;
            d.boot();
            d.stage(wanted);
            if (tear) {
                native::tearWriteAfter(d.store, n);
            } else {
                native::failWritesAfter(d.store, n);
            }
            const core::Status st = d.core->save();
            if (!tear) {
                CHECK(st.ok() == (n >= writes));
                if (n < writes) {
                    CHECK(is(st, Result::Fault, Detail::StorageFailed));
                    CHECK(d.core->nvsDirty());
                }
            }
            native::clearFaults(d.store);
            d.boot();
            const bool complete = n >= writes;
            CHECK(d.link.trial == (complete || (tear && n < writes - 1U)));
            CHECK(d.running() == (d.link.trial ? wanted : kFactory));
            d.boot(); // nobody confirmed
            CHECK(d.running() == kFactory);
            CHECK_FALSE(d.core->safeMode());
        }
    }
}

TEST_CASE("Link: a SAVE that failed at the trial record can be repeated")
{
    Device d;
    d.boot();
    const LinkSettings wanted{5, 43, 44};
    d.stage(wanted);
    native::failWriteAfter(d.store, 4, -7);
    CHECK(is(d.core->save(), Result::Fault, Detail::StorageFailed));
    CHECK(d.core->pendingReboot());
    REQUIRE(d.core->save().ok());
    d.boot();
    CHECK(d.link.trial);
    CHECK(d.running() == wanted);
}

TEST_CASE("Link: the boot that cannot store the start of a trial does not run it")
{
    Device d;
    d.boot();
    d.stageAndSave({5, 43, 44});
    native::failNextWrite(d.store, -7);
    d.boot();
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kFactory);
    CHECK(d.core->linkChangePending());
    CHECK(reverts() == std::vector<uint32_t>{core::kLinkRevertStore});
    d.boot();
    CHECK(d.link.trial); // still saved

    // A damaged mark reads as no trial: the next boot is on the confirmed link.
    Device torn;
    torn.boot();
    torn.stageAndSave({5, 43, 44});
    native::tearNextWrite(torn.store);
    torn.boot();
    CHECK(torn.link.trial);
    torn.boot();
    CHECK_FALSE(torn.link.trial);
    CHECK(torn.running() == kFactory);
}

TEST_CASE("Link: power loss at every write of LINK_CONFIRM leaves one link or the other, and a failure is told")
{
    const LinkSettings first{5, 43, 44};
    const LinkSettings second{6, 43, 44};
    for (uint32_t n = 0; n < 3; ++n) {
        for (const bool tear : {false, true}) {
            CAPTURE(n);
            CAPTURE(tear);
            Device d;
            d.boot();
            d.stageAndSave(first);
            d.boot();
            REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
            d.stageAndSave(second);
            d.boot();
            REQUIRE(d.link.trial);
            if (tear) {
                native::tearWriteAfter(d.store, n, native::Tear::Corrupt);
            } else {
                native::failWritesAfter(d.store, n);
            }
            const core::Status st = d.core->confirmLink(core_os::nowUs());
            native::clearFaults(d.store);
            // Write 0 is the confirmed record: without it nothing is confirmed,
            // and what was confirmed before is whole.
            CHECK(st.ok() == (n > 0));
            CHECK(d.core->linkTrialActive() == (n == 0));
            if (n == 0) {
                CHECK(is(st, Result::Fault, Detail::StorageFailed));
            }
            d.boot();
            CHECK_FALSE(d.link.trial);
            CHECK(d.running() == (n > 0 ? second : first));
            // A trial whose record did not close is no revert.
            CHECK(reverts().empty() == (n > 0));
            d.boot();
            CHECK(d.running() == (n > 0 ? second : first));
            CHECK(reverts().empty());
        }
    }
}

TEST_CASE("Link: a failed LINK_CONFIRM write can be repeated within the trial")
{
    Device d;
    d.boot();
    d.stageAndSave({5, 43, 44});
    d.boot();
    native::failNextWrite(d.store, -7);
    CHECK(is(d.core->confirmLink(core_os::nowUs()), Result::Fault, Detail::StorageFailed));
    CHECK(d.core->linkTrialActive());
    CHECK(d.pending() == kFactory);
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.boot();
    CHECK(d.running() == LinkSettings{5, 43, 44});
}

TEST_CASE("Link: damaged records read as the factory link and no trial")
{
    Device d;
    d.boot();
    d.stageAndSave({5, 10, 11});
    d.boot();
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    const std::array<uint8_t, 13> junk{2, 1, 0, 0, 0, 5, 10, 10, 1, 0, 0, 0, 0};
    REQUIRE(d.store.set("link", "conf_b", junk.data(), junk.size()) == core_os::kOk);
    REQUIRE(d.store.set("link", "trial", junk.data(), 10) == core_os::kOk);
    d.boot();
    CHECK(d.running() == kFactory);
    CHECK_FALSE(d.link.trial);
}

namespace {

/// Write a well-formed confirmed record (correct format and CRC) for `link`;
/// `format` 1 is the record before M14, without the transport.
void putConfirmed(core_os::KvStore &store, uint32_t gen, const LinkSettings &link, uint8_t format = 2)
{
    std::array<uint8_t, 13> b{format, static_cast<uint8_t>(gen), static_cast<uint8_t>(gen >> 8U),
                              static_cast<uint8_t>(gen >> 16U), static_cast<uint8_t>(gen >> 24U), link.baud,
                              link.tx_pin, link.rx_pin, static_cast<uint8_t>(link.transport)};
    const uint32_t crc = core::crc32(b.data(), 9);
    for (size_t i = 0; i < 4U; ++i) {
        b[9U + i] = static_cast<uint8_t>(crc >> (8U * i));
    }
    REQUIRE(store.set(linkstore::kNamespace, linkstore::kConfirmedKeys[gen & 1U], b.data(), b.size()) ==
            core_os::kOk);
}

/// Write a well-formed armed trial record for `link`.
void putTrial(core_os::KvStore &store, const LinkSettings &link)
{
    std::array<uint8_t, 10> b{2, static_cast<uint8_t>(linkstore::TrialState::Armed), link.baud, link.tx_pin,
                              link.rx_pin, static_cast<uint8_t>(link.transport)};
    const uint32_t crc = core::crc32(b.data(), 6);
    for (size_t i = 0; i < 4U; ++i) {
        b[6U + i] = static_cast<uint8_t>(crc >> (8U * i));
    }
    REQUIRE(store.set(linkstore::kNamespace, linkstore::kTrialKey, b.data(), b.size()) == core_os::kOk);
}

} // namespace

TEST_CASE("Link: a saved link on a pin the board refuses reads as missing")
{
    Device d;
    d.boot();

    // Well-formed records with good pins load: the framing below is right.
    putConfirmed(d.store, 1, {5, 10, 11});
    putTrial(d.store, {5, 12, 14});
    linkstore::Records good = d.records();
    CHECK(good.confirmed == LinkSettings{5, 10, 11});
    CHECK(good.gen == 1U);
    CHECK(good.state == linkstore::TrialState::Armed);
    CHECK(good.trial == LinkSettings{5, 12, 14});

    // A transport the board does not offer reads as missing.
    putConfirmed(d.store, 1, {5, 10, 11, hw::LinkTransport::UsbCdc});
    CHECK(d.records().confirmed == kFactory);
    // So does a format-1 record (before M14): no shim.
    putConfirmed(d.store, 1, {5, 10, 11}, 1);
    CHECK(d.records().confirmed == kFactory);

    // GPIO 30 is flash and 22 does not exist on the S3: both read as missing.
    putConfirmed(d.store, 1, {5, 30, 11});
    putTrial(d.store, {5, 10, 22});
    const linkstore::Records bad = d.records();
    CHECK(bad.confirmed == kFactory);
    CHECK(bad.gen == 0U);
    CHECK(bad.state == linkstore::TrialState::None);
    d.boot();
    CHECK(d.running() == kFactory);
    CHECK_FALSE(d.link.trial);
}

TEST_CASE("Link: saved link pins are checked against the board load is given")
{
    core_os::KvStore store;
    putConfirmed(store, 2, {5, 13, 14}); // GPIO 13 is reserved on the test board only
    putTrial(store, {5, 12, 13});
    const linkstore::Records s3 = linkstore::load(store, drivelink::hwcaps::kBoardEsp32s3Devkit);
    CHECK(s3.confirmed == LinkSettings{5, 13, 14});
    CHECK(s3.state == linkstore::TrialState::Armed);
    const linkstore::Records other = linkstore::load(store, test_board::kBoard);
    CHECK(other.confirmed == kFactory);
    CHECK(other.state == linkstore::TrialState::None);
}

TEST_CASE("Link: a saved link on a pin of a closed group reads as missing")
{
    namespace grp = drivelink::hwcaps::pin_group;
    const auto &s3 = drivelink::hwcaps::kBoardEsp32s3Devkit;
    core_os::KvStore store;
    putConfirmed(store, 1, {5, 33, 34});
    CHECK(linkstore::load(store, s3).confirmed == kFactory); // every group closed by default
    CHECK(linkstore::load(store, s3, grp::kOctal | grp::kPsram).confirmed == kFactory);
    CHECK(linkstore::load(store, s3, grp::kPsram).confirmed == LinkSettings{5, 33, 34});
    CHECK(linkstore::load(store, s3, grp::kNone).confirmed == LinkSettings{5, 33, 34});
    putConfirmed(store, 1, {5, 33, 26});
    CHECK(linkstore::load(store, s3, grp::kPsram).confirmed == kFactory);
    CHECK(linkstore::load(store, s3, grp::kNone).confirmed == LinkSettings{5, 33, 26});

    // At boot, the PSRAM that came up decides.
    for (const auto &[mode, running] : {std::pair{core_os::PsramMode::Octal, kFactory},
                                        std::pair{core_os::PsramMode::Quad, LinkSettings{5, 33, 34}},
                                        std::pair{core_os::PsramMode::None, LinkSettings{5, 33, 34}}}) {
        Device d;
        putConfirmed(d.store, 1, {5, 33, 34});
        native::setPsramMode(mode);
        d.boot();
        CHECK(d.running() == running);
    }
    reset();
}

TEST_CASE("Link: on octal PSRAM, GPIO26 and 33-37 are closed to the link and to modules; without PSRAM they open")
{
    Device d;
    native::setPsramMode(core_os::PsramMode::Octal);
    d.boot();
    uint8_t inst = 0;
    REQUIRE(d.core->addInstance(act::kTypeId, kCtl, "a", inst).accepted());
    for (const uint32_t pin : {26U, 33U, 37U}) {
        CHECK(is(d.setPin(inst, act::kPin, pin), Result::InvalidArgument, Detail::GpioNotAllowed));
        CHECK(is(d.set({{sys::kLinkRxPin, pin}}), Result::InvalidArgument, Detail::GpioNotAllowed));
    }
    REQUIRE(d.setPin(inst, act::kPin, 4).result == Result::PendingReboot);
    REQUIRE(d.core->save().ok());

    // A saved layout on GPIO33 is left out on octal PSRAM and runs without PSRAM.
    REQUIRE(d.setPin(inst, act::kPin, 33).result == Result::InvalidArgument);
    native::setPsramMode(core_os::PsramMode::None);
    d.boot();
    REQUIRE(d.setPin(inst, act::kPin, 33).result == Result::PendingReboot);
    CHECK(d.set({{sys::kLinkRxPin, 26}}).result == Result::PendingReboot);
    REQUIRE(d.core->discardPending().ok());
    REQUIRE(d.setPin(inst, act::kPin, 33).result == Result::PendingReboot);
    REQUIRE(d.core->save().ok());
    d.boot();
    CHECK(stateOf(*d.core, act::kTypeId, inst) == core::InstanceState::Running);
    CHECK_FALSE(d.core->layoutInvalid());
    native::setPsramMode(core_os::PsramMode::Octal);
    d.boot();
    CHECK(stateOf(*d.core, act::kTypeId, inst) == core::InstanceState::Invalid);
    CHECK(d.core->layoutInvalid());
    reset();
}

TEST_CASE("Link: SAVE of the confirmed link drops a saved change; DISCARD alone does not")
{
    Device d;
    d.boot();
    d.stageAndSave({5, 43, 44});
    REQUIRE(d.core->discardPending().ok());
    CHECK(d.pending() == kFactory);
    CHECK(d.records().state == linkstore::TrialState::Armed);
    CHECK(d.core->pendingReboot());
    CHECK(d.core->linkChangePending());
    REQUIRE(d.core->save().ok()); // writes back what GET_PENDING shows
    CHECK(d.records().state == linkstore::TrialState::None);
    CHECK_FALSE(d.core->linkChangePending());
    d.boot();
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == kFactory);
    CHECK(reverts().empty());

    // The same change saved twice is written once.
    d.stageAndSave({5, 43, 44});
    const uint32_t once = native::writeCount(d.store);
    REQUIRE(d.core->save().ok());
    const uint32_t twice = native::writeCount(d.store);
    CHECK(twice - once == 4); // two loops, the system, the layout
}

TEST_CASE("Link: FACTORY_RESET keeps the confirmed link and drops an untried change")
{
    Device d;
    d.boot();
    const LinkSettings confirmed{2, 5, 6};
    d.stageAndSave(confirmed);
    d.boot();
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.stageAndSave({7, 43, 44});
    native::failNextWrite(d.store, -7);
    CHECK(is(d.core->factoryReset(), Result::Fault, Detail::StorageFailed));
    REQUIRE(d.core->factoryReset().ok());
    d.boot();
    CHECK_FALSE(d.core->configLoadedFromNvs());
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == confirmed);
    CHECK(d.pending() == confirmed);

    // During a trial it reverts like any other reset.
    d.stageAndSave({7, 43, 44});
    d.boot();
    REQUIRE(d.link.trial);
    REQUIRE(d.core->factoryReset().ok());
    d.boot();
    CHECK(d.running() == confirmed);
}

TEST_CASE("Link: pins are checked against each other, the policy and every module, both ways")
{
    Device d;
    d.boot();
    CHECK(is(d.set({{sys::kLinkTxPin, 44}}), Result::InvalidArgument, Detail::GpioConflict));
    CHECK(is(d.set({{sys::kLinkRxPin, 20}}), Result::InvalidArgument, Detail::GpioNotAllowed)); // USB
    CHECK(is(d.set({{sys::kLinkRxPin, 30}}), Result::InvalidArgument, Detail::GpioNotAllowed)); // flash
    CHECK(is(d.set({{sys::kLinkRxPin, 255}}), Result::InvalidArgument, Detail::GpioNotAllowed));
    CHECK(is(d.set({{sys::kLinkBaud, 8}}), Result::InvalidArgument, Detail::BadEnum));
    CHECK(d.pending() == kFactory);
    CHECK_FALSE(d.core->pendingReboot());
    REQUIRE(d.set({{sys::kLinkTxPin, 44}, {sys::kLinkRxPin, 43}}).result == Result::PendingReboot); // swapped is fine
    REQUIRE(d.core->discardPending().ok());

    // A module's pin, live or only pending.
    uint8_t inst = 0;
    REQUIRE(d.core->addInstance(act::kTypeId, kCtl, "a", inst).accepted());
    REQUIRE(d.setPin(inst, act::kPin, 10).result == Result::PendingReboot);
    CHECK(is(d.set({{sys::kLinkTxPin, 10}}), Result::InvalidArgument, Detail::GpioConflict));
    // UART0's pins and the running link's are never a module's.
    CHECK(is(d.setPin(inst, act::kPin, 43), Result::InvalidArgument, Detail::GpioNotAllowed));
    CHECK(is(d.setPin(inst, act::kPin, 44), Result::InvalidArgument, Detail::GpioNotAllowed));
    // Nor the staged one's.
    REQUIRE(d.set({{sys::kLinkTxPin, 11}, {sys::kLinkRxPin, 12}}).result == Result::PendingReboot);
    CHECK(is(d.setPin(inst, act::kPin, 11), Result::InvalidArgument, Detail::GpioNotAllowed));
    CHECK(is(d.setPin(inst, act::kPin, 12), Result::InvalidArgument, Detail::GpioNotAllowed));
    REQUIRE(d.core->save().ok());

    // During the trial: the running and the confirmed pins; afterwards UART0's stay closed.
    d.boot();
    REQUIRE(d.link.trial);
    CHECK(stateOf(*d.core, act::kTypeId, inst) == core::InstanceState::Running);
    for (const uint32_t pin : {11U, 12U, 43U, 44U}) {
        CHECK(is(d.setPin(inst, act::kPin, pin), Result::InvalidArgument, Detail::GpioNotAllowed));
    }
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.boot();
    for (const uint32_t pin : {11U, 12U, 43U, 44U}) {
        CHECK(is(d.setPin(inst, act::kPin, pin), Result::InvalidArgument, Detail::GpioNotAllowed));
    }
    // Back to the factory link, saved: the confirmed pins stay closed until it ran.
    d.stageAndSave(kFactory);
    CHECK(is(d.setPin(inst, act::kPin, 11), Result::InvalidArgument, Detail::GpioNotAllowed));
    d.boot();
    CHECK(is(d.setPin(inst, act::kPin, 11), Result::InvalidArgument, Detail::GpioNotAllowed)); // the fallback
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    d.boot();
    CHECK(d.setPin(inst, act::kPin, 11).result == Result::PendingReboot);
}

TEST_CASE("Link: no ARM, no link edit and no OTA during a trial; no link edit on an unconfirmed image")
{
    Device d;
    d.boot();
    const drivelink::protocol::Sha256Digest digest{};
    CHECK(d.core->ota().begin(0, digest).detail == Detail::Capacity); // past the link checks
    d.stage({5, 43, 44});
    CHECK(is(d.core->ota().begin(100, digest), Result::Busy, Detail::RebootPending)); // staged
    REQUIRE(d.core->save().ok());
    REQUIRE(d.core->discardPending().ok());
    CHECK(is(d.core->ota().begin(100, digest), Result::Busy, Detail::RebootPending)); // saved

    d.boot();
    REQUIRE(d.link.trial);
    CHECK(is(d.core->arm(), Result::Busy, Detail::LinkTrialActive));
    CHECK(is(d.core->ota().begin(100, digest), Result::Busy, Detail::LinkTrialActive));
    for (const uint32_t value : {5U, 6U}) { // the running value too
        const core::Status st = d.set({{sys::kLimitsLoops, 5}, {sys::kLinkBaud, value}});
        CHECK(is(st, Result::Busy, Detail::LinkTrialActive));
        CHECK(st.index == 1);
    }
    CHECK(d.set({{sys::kLimitsLoops, 5}}).result == Result::PendingReboot); // the rest is free
    REQUIRE(d.core->confirmLink(core_os::nowUs()).ok());
    CHECK(d.pending() == LinkSettings{5, 43, 44}); // the pending copy follows
    REQUIRE(d.core->discardPending().ok());
    CHECK(d.core->arm().detail != Detail::LinkTrialActive);

    // Unconfirmed image: a saved trial waits for the boot after it.
    d.stageAndSave({6, 43, 44});
    native::setOtaImageUnconfirmed(true);
    d.boot();
    CHECK_FALSE(d.link.trial);
    CHECK(d.running() == LinkSettings{5, 43, 44});
    CHECK(d.pending() == LinkSettings{6, 43, 44});
    CHECK(d.core->linkChangePending());
    native::setOtaImageUnconfirmed(false);
    d.boot();
    CHECK(d.link.trial);
}

TEST_CASE("Link: GET_INFO reports the trial, LINK_CONFIRM ends it, with an exact body")
{
    Device d;
    d.boot();
    auto service = std::make_unique<core::CommandService>(*d.core, core::DeviceInfo{});
    std::array<uint8_t, 1024> out{};
    const auto call = [&](std::vector<uint8_t> req) {
        req.insert(req.begin(), {cw::kVersion, 7});
        return service->handle(req, out);
    };
    const auto trialMs = [&] {
        const size_t n = call({1, 1});
        REQUIRE(n > 10);
        REQUIRE(out[4] == 0);
        // link trial (4) | platform (9) | image "" (1) | closed groups (1)
        drivelink::protocol::wire::Reader r(out.data() + n - 15U, 4);
        return r.readU32Le();
    };
    CHECK(trialMs() == 0);
    REQUIRE(call({1, 11}) == 6);
    CHECK(out[4] == static_cast<uint8_t>(Result::InvalidArgument));
    CHECK(out[5] == static_cast<uint8_t>(Detail::NoLinkTrial));

    d.stageAndSave({5, 43, 44});
    service.reset();
    d.boot();
    service = std::make_unique<core::CommandService>(*d.core, core::DeviceInfo{});
    CHECK(trialMs() > 20000);
    CHECK(trialMs() <= 30000);
    REQUIRE(call({1, 11, 0}) == 6); // a body is refused
    CHECK(out[5] == static_cast<uint8_t>(Detail::BadValue));
    CHECK(trialMs() > 20000);
    REQUIRE(call({1, 11}) == 6);
    CHECK(out[4] == 0);
    CHECK(out[5] == 0);
    CHECK(service->takeAfterReply() == core::AfterReply::None);
    CHECK(trialMs() == 0);
}
