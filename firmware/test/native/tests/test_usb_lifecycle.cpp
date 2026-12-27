#include "doctest.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "drivelink/link.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/scanner.hpp"
#include "stm32_usb/string_descriptor.hpp"
#include "stm32_usb/usb_lifecycle.hpp"

namespace {

namespace link = drivelink::link;
namespace protocol = drivelink::protocol;
using namespace std::chrono_literals;
using stm32_usb::LifecycleState;
using stm32_usb::LossReason;
using stm32_usb::SuspendAction;
using stm32_usb::UsbLifecycle;

enum DcdEventId : uint8_t {
    kEvBusReset = 1,
    kEvUnplugged = 2,
    kEvSuspend = 4,
    kEvResume = 5,
    kEvSetup = 6,
    kEvXfer = 7,
    kEvSetConfig = 100,
};

struct FakeDcdEvent {
    uint8_t id = 0;
    bool set_config_mounts = false;
};

struct LossRecord {
    uint32_t lost_connection = 0;
    LossReason reason = LossReason::BusReset;
    bool in_isr = false;
};

constexpr uint32_t kIrqUsbRst = 1u << 0;
constexpr uint32_t kIrqUsbSusp = 1u << 1;
constexpr uint32_t kIrqEnumDne = 1u << 2;
constexpr uint32_t kIrqEpOut = 1u << 3;

// Deterministic model of DWC2 + TinyUSB + UsbLifecycle + ByteTransport.
class FakeUsbController final : public link::ByteTransport {
public:
    explicit FakeUsbController(size_t event_queue_cap = 32)
        : m_queue_cap(event_queue_cap)
    {
        m_lifecycle.setLossCallback(&FakeUsbController::onLossStatic, this);
    }

    // --- Link ByteTransport ---
    link::Connection connection() const override { return m_lifecycle.connection(); }

    link::ReceiveEvent waitForReceive(uint32_t timeout_ms) override
    {
        std::unique_lock lock(m_mutex);
        (void)m_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] {
            return m_rx_woken;
        });
        m_rx_woken = false;
        return link::ReceiveEvent::Wake;
    }

    size_t read(std::span<uint8_t> bytes) override { return readFor(connection(), bytes); }

    size_t readFor(link::Connection token, std::span<uint8_t> bytes) override
    {
        std::lock_guard lock(m_mutex);
        if (!m_lifecycle.isOpen(token) || !m_cdc_ready) {
            return 0;
        }
        const size_t n = std::min(bytes.size(), m_out_fifo.size());
        for (size_t i = 0; i < n; ++i) {
            bytes[i] = m_out_fifo.front();
            m_out_fifo.pop_front();
        }
        if (!m_lifecycle.isOpen(token)) {
            return 0;
        }
        return n;
    }

    bool write(std::span<const uint8_t> bytes) override
    {
        return writeFor(connection(), bytes) == link::WriteStatus::Accepted;
    }

    link::WriteStatus writeFor(link::Connection token, std::span<const uint8_t> bytes) override
    {
        std::lock_guard lock(m_mutex);
        if (!m_lifecycle.isOpen(token)) {
            return link::WriteStatus::Invalidated;
        }
        if (!m_cdc_ready) {
            return link::WriteStatus::Invalidated;
        }
        if (m_hold_in_ep) {
            return link::WriteStatus::WouldBlock;
        }
        if (!m_lifecycle.isOpen(token)) {
            return link::WriteStatus::Invalidated;
        }
        m_in_packets.emplace_back(bytes.begin(), bytes.end());
        m_cv.notify_all();
        return link::WriteStatus::Accepted;
    }

    link::Result drain(uint32_t) override { return link::Result::Ok; }

    void setTxReadyCallback(TxReadyCallback cb, void* ctx) override
    {
        std::lock_guard lock(m_mutex);
        m_tx_cb = cb;
        m_tx_ctx = ctx;
    }

    // --- Hardware / TinyUSB simulation controls ---
    void injectIrqBits(uint32_t bits)
    {
        std::lock_guard lock(m_mutex);
        m_gintsts |= bits;
    }

    void injectHostAddress(uint8_t addr)
    {
        std::lock_guard lock(m_mutex);
        m_dcfg_dad = addr;
    }

    void injectCdcEndpointsReady(bool ready, std::span<const uint8_t> out_bytes = {})
    {
        std::lock_guard lock(m_mutex);
        m_cdc_ready = ready;
        m_out_fifo.insert(m_out_fifo.end(), out_bytes.begin(), out_bytes.end());
        m_rx_woken = true;
        m_cv.notify_all();
    }

    void feedOutBytes(std::span<const uint8_t> out_bytes)
    {
        std::lock_guard lock(m_mutex);
        m_out_fifo.insert(m_out_fifo.end(), out_bytes.begin(), out_bytes.end());
        m_rx_woken = true;
        m_cv.notify_all();
    }

    void toggleDtr(bool dtr)
    {
        std::lock_guard lock(m_mutex);
        m_dtr = dtr;
        // DTR never changes physical USB lifecycle or Link connection.
    }

    void setPendingInEndpointPacket(bool pending)
    {
        std::lock_guard lock(m_mutex);
        m_pending_ep_in_pkt = pending;
    }

    void setHoldInEp(bool hold)
    {
        TxReadyCallback cb = nullptr;
        void* ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            m_hold_in_ep = hold;
            cb = m_tx_cb;
            ctx = m_tx_ctx;
        }
        if (!hold && cb != nullptr) {
            cb(ctx);
        }
    }

    void fillEventQueue()
    {
        std::lock_guard lock(m_mutex);
        while (m_event_q.size() < m_queue_cap) {
            m_event_q.push_back({kEvSetup, false});
        }
    }

    // Simulates OTG_HS_IRQHandler with optional race injection between wrapper
    // GINTSTS sampling and TinyUSB's dcd_int_handler GINTSTS sampling.
    void runIsr(uint32_t inject_between_samples = 0)
    {
        TxReadyCallback cb = nullptr;
        void* ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            const bool before_addr = (m_dcfg_dad != 0);
            const uint32_t pending = m_gintsts;
            if ((pending & kIrqUsbRst) != 0) {
                (void)m_lifecycle.onBusReset(true, LossReason::BusReset);
            } else if ((pending & kIrqUsbSusp) != 0) {
                if (m_lifecycle.onSuspend(before_addr, true) == SuspendAction::DisconnectAndRestart) {
                    m_dctl_sdis = true;
                }
            }

            // Race window between DriveLink's sample and TinyUSB's sample:
            m_gintsts |= inject_between_samples;

            // TinyUSB dcd_int_handler re-samples GINTSTS:
            const uint32_t tusb_sts = m_gintsts;
            m_gintsts = 0;

            if ((tusb_sts & kIrqUsbRst) != 0) {
                // handle_bus_reset() clears DAD and flushes FIFOs.
                m_dcfg_dad = 0;
                m_cdc_ready = false;
                m_out_fifo.clear();
                m_pending_ep_in_pkt = false;
            }
            if ((tusb_sts & kIrqEnumDne) != 0) {
                wrapDcdEventHandler({kEvBusReset, false}, true);
            }
            if ((tusb_sts & kIrqUsbSusp) != 0) {
                wrapDcdEventHandler({kEvSuspend, false}, true);
            }
            if ((tusb_sts & kIrqEpOut) != 0) {
                wrapDcdEventHandler({kEvXfer, false}, true);
            }

            const bool after_addr = (m_dcfg_dad != 0);
            if (before_addr && !after_addr) {
                (void)m_lifecycle.onBusReset(true, LossReason::BusReset);
            }
            cb = m_tx_cb;
            ctx = m_tx_ctx;
        }
        if (cb != nullptr) {
            cb(ctx);
        }
    }

    void queueDcdEvent(FakeDcdEvent ev, bool in_isr = true)
    {
        std::lock_guard lock(m_mutex);
        wrapDcdEventHandler(ev, in_isr);
    }

    // Runs one USB service task cycle, with optional hook right before tryPublish().
    bool runUsbTaskStep(const std::function<void()>& before_publish = nullptr)
    {
        bool published = false;
        TxReadyCallback cb = nullptr;
        void* ctx = nullptr;
        {
            std::lock_guard lock(m_mutex);
            if (m_lifecycle.beginRestart()) {
                performRestartLocked();
                m_rx_woken = true;
                m_cv.notify_all();
                cb = m_tx_cb;
                ctx = m_tx_ctx;
            } else {
                processEventQueueLocked();
                if (m_lifecycle.beginRestart()) {
                    performRestartLocked();
                } else {
                    if (before_publish) {
                        m_mutex.unlock();
                        before_publish();
                        m_mutex.lock();
                    }
                    published = m_lifecycle.tryPublish(m_cdc_ready, m_dcfg_dad != 0);
                }
                m_rx_woken = true;
                m_cv.notify_all();
                cb = m_tx_cb;
                ctx = m_tx_ctx;
            }
        }
        if (cb != nullptr) {
            cb(ctx);
        }
        return published;
    }

    void enumerateFresh(uint8_t addr = 3, std::span<const uint8_t> initial_out = {})
    {
        {
            std::lock_guard lock(m_mutex);
            m_dctl_sdis = false;
            m_dcfg_dad = addr;
            m_cdc_ready = true;
            m_out_fifo.insert(m_out_fifo.end(), initial_out.begin(), initial_out.end());
            m_event_q.push_back({kEvSetup, true});
        }
        REQUIRE(runUsbTaskStep());
    }

    std::vector<std::vector<uint8_t>> takeInPackets()
    {
        std::lock_guard lock(m_mutex);
        auto out = m_in_packets;
        m_in_packets.clear();
        return out;
    }

    std::vector<LossRecord> losses()
    {
        std::lock_guard lock(m_mutex);
        return m_losses;
    }

    LifecycleState state() const { return m_lifecycle.state(); }
    uint32_t generation() const { return m_lifecycle.generation(); }
    bool sdis() const { std::lock_guard lock(m_mutex); return m_dctl_sdis; }
    bool pendingInPacketCleared() const { std::lock_guard lock(m_mutex); return !m_pending_ep_in_pkt; }
    size_t outFifoSize() const { std::lock_guard lock(m_mutex); return m_out_fifo.size(); }
    uint32_t restartCount() const { std::lock_guard lock(m_mutex); return m_restarts; }
    bool dtr() const { std::lock_guard lock(m_mutex); return m_dtr; }

    void setDuringRestartHook(std::function<void()> hook)
    {
        std::lock_guard lock(m_mutex);
        m_during_restart_hook = std::move(hook);
    }

    UsbLifecycle& lifecycle() { return m_lifecycle; }

private:
    static void onLossStatic(void* ctx, uint32_t lost_connection, LossReason reason, bool in_isr)
    {
        auto* self = static_cast<FakeUsbController*>(ctx);
        self->m_losses.push_back({lost_connection, reason, in_isr});
    }

    void wrapDcdEventHandler(FakeDcdEvent ev, bool in_isr)
    {
        switch (ev.id) {
        case kEvBusReset:
            (void)m_lifecycle.onBusReset(in_isr, LossReason::BusReset);
            break;
        case kEvUnplugged:
            (void)m_lifecycle.onBusReset(in_isr, LossReason::Unplugged);
            break;
        case kEvSuspend:
            if (m_lifecycle.onSuspend(m_dcfg_dad != 0, in_isr) == SuspendAction::DisconnectAndRestart) {
                m_dctl_sdis = true;
            }
            break;
        case kEvResume:
            m_lifecycle.onResume(in_isr);
            break;
        case kEvSetup:
        case kEvXfer:
            m_lifecycle.onControlActivity(in_isr);
            break;
        default:
            break;
        }

        const bool queued = m_event_q.size() < m_queue_cap;
        if (queued) {
            m_event_q.push_back(ev);
        } else if (ev.id == kEvBusReset || ev.id == kEvUnplugged ||
                   ev.id == kEvSetup || ev.id == kEvXfer) {
            if (m_lifecycle.onEventQueueOverflow(in_isr) == SuspendAction::DisconnectAndRestart) {
                m_dctl_sdis = true;
            }
        }
    }

    void processEventQueueLocked()
    {
        while (!m_event_q.empty()) {
            const auto ev = m_event_q.front();
            m_event_q.pop_front();
            switch (ev.id) {
            case kEvBusReset:
            case kEvUnplugged:
                m_dcfg_dad = 0;
                m_cdc_ready = false;
                m_out_fifo.clear();
                m_pending_ep_in_pkt = false;
                break;
            case kEvSetup:
                if (ev.set_config_mounts) {
                    m_lifecycle.onMounted(m_dcfg_dad != 0);
                }
                break;
            case kEvSuspend:
                if (m_lifecycle.onSuspend(m_dcfg_dad != 0, false) == SuspendAction::DisconnectAndRestart) {
                    m_dctl_sdis = true;
                }
                break;
            case kEvResume:
                m_lifecycle.onResume(false);
                break;
            default:
                break;
            }
        }
    }

    void performRestartLocked()
    {
        ++m_restarts;
        m_dctl_sdis = true;
        m_dcfg_dad = 0;
        m_cdc_ready = false;
        m_out_fifo.clear();
        m_pending_ep_in_pkt = false;
        m_event_q.clear();
        m_dctl_sdis = false;
        if (auto hook = std::exchange(m_during_restart_hook, nullptr)) {
            m_mutex.unlock();
            hook();
            m_mutex.lock();
        }
        m_lifecycle.completeRestart(true);
    }

    UsbLifecycle m_lifecycle;
    const size_t m_queue_cap;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    uint32_t m_gintsts = 0;
    uint8_t m_dcfg_dad = 0;
    bool m_cdc_ready = false;
    bool m_dctl_sdis = false;
    bool m_dtr = false;
    bool m_pending_ep_in_pkt = false;
    bool m_hold_in_ep = false;
    bool m_rx_woken = false;
    uint32_t m_restarts = 0;
    std::deque<uint8_t> m_out_fifo;
    std::vector<std::vector<uint8_t>> m_in_packets;
    std::deque<FakeDcdEvent> m_event_q;
    std::vector<LossRecord> m_losses;
    TxReadyCallback m_tx_cb = nullptr;
    void* m_tx_ctx = nullptr;
    std::function<void()> m_during_restart_hook;
};

std::vector<uint8_t> encodeFrame(uint8_t type, std::span<const uint8_t> payload)
{
    std::vector<uint8_t> frame(protocol::frameSize(payload.size()));
    REQUIRE(protocol::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size()) == frame.size());
    return frame;
}

}  // namespace

TEST_CASE("UsbLifecycle: reset between DriveLink and TinyUSB status sampling invalidates connection") {
    FakeUsbController usb;
    usb.enumerateFresh(2);
    const auto old_conn = usb.connection();
    REQUIRE((old_conn & 1u) != 0u);
    REQUIRE(usb.state() == LifecycleState::Active);

    // Ordinary endpoint interrupt sampled by DriveLink, then bus reset arrives
    // before TinyUSB samples GINTSTS (with no ENUMDNE yet).
    usb.injectIrqBits(kIrqEpOut);
    usb.runIsr(/*inject_between_samples=*/kIrqUsbRst);

    CHECK(usb.state() == LifecycleState::Invalidated);
    CHECK((usb.connection() & 1u) == 0u);
    CHECK(usb.connection() != old_conn);
    REQUIRE(usb.losses().size() == 1);
    CHECK(usb.losses()[0].lost_connection == old_conn);
    CHECK(usb.losses()[0].reason == LossReason::BusReset);
    CHECK(usb.losses()[0].in_isr);
}

TEST_CASE("UsbLifecycle: suspend before connection publication discards pre-suspend OUT bytes and blocks IN") {
    FakeUsbController usb;

    // 1. Host configures endpoints and sends data BEFORE USB task publishes connection.
    usb.injectHostAddress(4);
    usb.injectCdcEndpointsReady(true, std::array<uint8_t, 3>{0xAA, 0xAA, 0xAA});
    usb.setPendingInEndpointPacket(true);
    usb.queueDcdEvent({kEvSetup, true});
    // Process SET_CONFIGURATION in task, but suspend arrives BEFORE tryPublish().
    bool susp_injected = false;
    const bool published = usb.runUsbTaskStep([&] {
        susp_injected = true;
        usb.injectIrqBits(kIrqUsbSusp);
        usb.runIsr();
    });
    REQUIRE(susp_injected);
    CHECK_FALSE(published);
    CHECK((usb.connection() & 1u) == 0u);
    CHECK(usb.sdis());
    CHECK(usb.state() == LifecycleState::Invalidated);

    // 2. Host sends Resume during restart: must NOT publish stale session.
    usb.queueDcdEvent({kEvResume, false});
    CHECK_FALSE(usb.runUsbTaskStep());
    CHECK(usb.restartCount() == 1);
    CHECK(usb.outFifoSize() == 0);
    CHECK(usb.pendingInPacketCleared());

    // 3. Fresh enumeration with DTR clear succeeds.
    usb.toggleDtr(false);
    usb.enumerateFresh(5);
    CHECK((usb.connection() & 1u) != 0u);
    CHECK_FALSE(usb.dtr());
    CHECK(usb.write(std::array<uint8_t, 2>{1, 2}));
    CHECK(usb.takeInPackets().size() == 1);
}

TEST_CASE("UsbLifecycle: spurious suspend while Unconfigured with no host is ignored; Configuring suspend triggers restart") {
    FakeUsbController usb;
    CHECK(usb.state() == LifecycleState::Unconfigured);

    // Hostless idle bus suspend: ignored.
    usb.injectIrqBits(kIrqUsbSusp);
    usb.runIsr();
    CHECK(usb.state() == LifecycleState::Unconfigured);
    CHECK_FALSE(usb.sdis());
    CHECK(usb.losses().empty());

    // Control activity moves to Configuring; suspend now triggers DisconnectAndRestart.
    usb.queueDcdEvent({kEvSetup, false});
    CHECK(usb.state() == LifecycleState::Configuring);
    usb.injectIrqBits(kIrqUsbSusp);
    usb.runIsr();
    CHECK(usb.state() == LifecycleState::Invalidated);
    CHECK(usb.sdis());
    REQUIRE(usb.losses().size() == 1);
    CHECK(usb.losses()[0].reason == LossReason::Suspend);
}

TEST_CASE("UsbLifecycle: event queue overflow on bus reset forces restart and duplicate resets are harmless") {
    FakeUsbController usb(/*event_queue_cap=*/2);
    usb.enumerateFresh(7);
    const auto conn1 = usb.connection();

    // Fill TinyUSB's _usbd_q so DCD_EVENT_BUS_RESET cannot be queued.
    usb.fillEventQueue();
    usb.queueDcdEvent({kEvBusReset, false}, true);

    CHECK(usb.state() == LifecycleState::Invalidated);
    CHECK(usb.sdis());
    CHECK(usb.lifecycle().restartPending());

    // Duplicate bus reset while already Invalidated advances generation cleanly without extra loss notifications.
    const auto gen_before = usb.generation();
    CHECK_FALSE(usb.lifecycle().onBusReset(true, LossReason::BusReset));
    CHECK(usb.generation() != gen_before);
    CHECK(usb.losses().size() == 1);
    CHECK(usb.losses()[0].lost_connection == conn1);

    // Task runs restart and recovers for fresh enumeration.
    CHECK_FALSE(usb.runUsbTaskStep());
    CHECK(usb.restartCount() == 1);
    CHECK(usb.state() == LifecycleState::Unconfigured);
    usb.enumerateFresh(8);
    CHECK(usb.state() == LifecycleState::Active);
    CHECK(usb.connection() != conn1);
}

TEST_CASE("UsbLifecycle: DTR toggling leaves active connection intact and resume during restart does not publish") {
    FakeUsbController usb;
    usb.enumerateFresh(9);
    const auto conn = usb.connection();

    usb.toggleDtr(true);
    usb.toggleDtr(false);
    CHECK(usb.connection() == conn);
    CHECK(usb.state() == LifecycleState::Active);

    // Begin restart, receive Resume mid-restart, completeRestart(true) -> Unconfigured (not Active).
    REQUIRE(usb.lifecycle().onSuspend(true, true) == SuspendAction::DisconnectAndRestart);
    REQUIRE(usb.lifecycle().beginRestart());
    CHECK(usb.state() == LifecycleState::Restarting);
    usb.lifecycle().onResume(true);
    CHECK(usb.state() == LifecycleState::Restarting);
    CHECK_FALSE(usb.lifecycle().tryPublish(true, true));
    usb.lifecycle().completeRestart(true);
    CHECK(usb.state() == LifecycleState::Unconfigured);
    CHECK((usb.connection() & 1u) == 0u);
}

TEST_CASE("UsbLifecycle + Link: reset and suspend across all orderings isolate traffic and resume cleanly") {
    auto ctrl = std::make_unique<FakeUsbController>();
    auto* usb = ctrl.get();
    constexpr link::Config cfg{128, 4, 2, {"usb_rx", 4096, 5}, {"usb_tx", 4096, 5}, 150};
    link::Link comm(std::move(ctrl), cfg);
    REQUIRE(comm.isValid());

    // Ordering 1: Reset during RX callback execution prevents stale reply.
    usb->enumerateFresh(1);
    const auto conn1 = usb->connection();
    std::promise<void> in_cb;
    auto entered_cb = in_cb.get_future();
    std::promise<void> allow_cb;
    auto release_cb = allow_cb.get_future();
    link::CallbackRegistration reg;
    std::atomic<int> rejected_old_replies{0};
    REQUIRE(comm.registerCallback(0x01, [&](const link::RxFrame& f) {
        if (f.connection == conn1) {
            in_cb.set_value();
            (void)release_cb.wait_for(1s);
            const std::array<uint8_t, 1> rsp{0x55};
            if (comm.sendResponse(f, 0x41, rsp.data(), rsp.size()) == link::Result::Io) {
                ++rejected_old_replies;
            }
        }
    }, reg) == link::Result::Ok);

    usb->feedOutBytes(encodeFrame(0x01, std::array<uint8_t, 1>{0x11}));
    REQUIRE(entered_cb.wait_for(1s) == std::future_status::ready);
    usb->injectIrqBits(kIrqUsbRst | kIrqEnumDne);
    usb->runIsr();
    allow_cb.set_value();
    reg.reset();
    CHECK(rejected_old_replies.load() == 1);
    CHECK(usb->takeInPackets().empty());
    CHECK_FALSE(usb->runUsbTaskStep());

    // Ordering 2: Reset during TX submission & while endpoint owns a packet.
    usb->enumerateFresh(2);
    const auto conn2 = usb->connection();
    usb->setHoldInEp(true);
    usb->setPendingInEndpointPacket(true);
    const std::array<uint8_t, 1> stale_rsp{0x22};
    link::TxReceipt receipt{};
    REQUIRE(comm.sendResponse(conn2, 0x41, stale_rsp.data(), stale_rsp.size(), false, &receipt) == link::Result::Ok);
    usb->injectIrqBits(kIrqUsbSusp);
    usb->runIsr();
    usb->setHoldInEp(false);
    CHECK_FALSE(usb->runUsbTaskStep()); // executes restart
    CHECK(comm.waitForDelivery(receipt, 500) == link::Result::Io);
    CHECK(usb->takeInPackets().empty());

    // Ordering 3: Fresh traffic resumes cleanly after recovery with DTR clear.
    usb->toggleDtr(false);
    usb->enumerateFresh(3);
    const auto conn3 = usb->connection();
    CHECK((conn3 & 1u) != 0u);
    CHECK(conn3 != conn2);
    const std::array<uint8_t, 1> fresh_rsp{0x33};
    link::TxReceipt fresh_receipt{};
    REQUIRE(comm.sendResponse(conn3, 0x41, fresh_rsp.data(), fresh_rsp.size(), false, &fresh_receipt) == link::Result::Ok);
    REQUIRE(comm.waitForDelivery(fresh_receipt, 500) == link::Result::Ok);
    const auto packets = usb->takeInPackets();
    REQUIRE(packets.size() == 1);
    CHECK(packets[0] == encodeFrame(0x41, fresh_rsp));
}

/// A restart the during-restart hook upsets (`injected`: it ran) leaves another
/// restart pending; that one runs cleanly and clears SDIS.
static void checkFollowUpRestart(FakeUsbController& usb, const bool& injected) {
    CHECK_FALSE(usb.runUsbTaskStep());
    REQUIRE(injected);
    CHECK(usb.restartCount() == 1);
    CHECK(usb.sdis());
    CHECK(usb.state() == LifecycleState::Invalidated);
    CHECK(usb.lifecycle().restartPending());

    CHECK_FALSE(usb.runUsbTaskStep());
    CHECK(usb.restartCount() == 2);
    CHECK_FALSE(usb.sdis());
    CHECK(usb.state() == LifecycleState::Unconfigured);
    CHECK_FALSE(usb.lifecycle().restartPending());
}

TEST_CASE("UsbLifecycle: suspend during Restarting marks restartPending and clears SDIS on follow-up restart") {
    FakeUsbController usb;
    usb.enumerateFresh(12);

    // Initiate first restart via suspend.
    usb.injectIrqBits(kIrqUsbSusp);
    usb.runIsr();
    REQUIRE(usb.state() == LifecycleState::Invalidated);
    REQUIRE(usb.sdis());

    // Inject another suspend in the window after controller reconnect (m_dctl_sdis = false)
    // and before completeRestart(true) finishes.
    bool injected = false;
    usb.setDuringRestartHook([&] {
        injected = true;
        usb.injectIrqBits(kIrqUsbSusp);
        usb.runIsr();
    });

    checkFollowUpRestart(usb, injected);

    usb.enumerateFresh(13);
    CHECK(usb.state() == LifecycleState::Active);
    CHECK(usb.write(std::array<uint8_t, 2>{0xCA, 0xFE}));
    CHECK(usb.takeInPackets().size() == 1);
}

TEST_CASE("UsbLifecycle: event queue overflow during Restarting marks restartPending and recovers") {
    FakeUsbController usb(/*event_queue_cap=*/2);
    usb.enumerateFresh(14);

    usb.injectIrqBits(kIrqUsbSusp);
    usb.runIsr();
    REQUIRE(usb.state() == LifecycleState::Invalidated);

    bool overflow_injected = false;
    usb.setDuringRestartHook([&] {
        overflow_injected = true;
        usb.fillEventQueue();
        usb.queueDcdEvent({kEvSetup, false}, true);
    });

    checkFollowUpRestart(usb, overflow_injected);

    usb.enumerateFresh(15);
    CHECK(usb.state() == LifecycleState::Active);
}

TEST_CASE("UsbLifecycle: duplicate onSuspend reports newly_requested once and SETUP/XFER overflow triggers restart") {
    UsbLifecycle lifecycle;
    lifecycle.onControlActivity(true);
    bool newly1 = false;
    bool newly2 = false;
    CHECK(lifecycle.onSuspend(true, true, &newly1) == SuspendAction::DisconnectAndRestart);
    CHECK(newly1);
    CHECK(lifecycle.onSuspend(true, false, &newly2) == SuspendAction::DisconnectAndRestart);
    CHECK_FALSE(newly2);

    // Event queue overflow on SETUP_RECEIVED and XFER_COMPLETE forces restart instead of wedging TinyUSB.
    for (const auto ev_id : {kEvSetup, kEvXfer}) {
        FakeUsbController usb(/*event_queue_cap=*/2);
        usb.enumerateFresh(16);
        usb.fillEventQueue();
        usb.queueDcdEvent({ev_id, false}, true);
        CHECK(usb.state() == LifecycleState::Invalidated);
        CHECK(usb.sdis());
        CHECK(usb.lifecycle().restartPending());

        CHECK_FALSE(usb.runUsbTaskStep());
        CHECK(usb.restartCount() == 1);
        CHECK_FALSE(usb.sdis());
        usb.enumerateFresh(17);
        CHECK(usb.state() == LifecycleState::Active);
    }
}

TEST_CASE("UsbLifecycle: suspend and event queue overflow request a restart alike and name their own reason") {
    struct Loss {
        int count = 0;
        uint32_t connection = 0;
        LossReason reason = LossReason::BusReset;
        bool in_isr = false;
    };
    for (const bool overflow : {false, true}) {
        CAPTURE(overflow);
        UsbLifecycle lifecycle;
        Loss loss;
        lifecycle.setLossCallback(
            [](void* ctx, uint32_t connection, LossReason reason, bool in_isr) {
                auto& l = *static_cast<Loss*>(ctx);
                l = {l.count + 1, connection, reason, in_isr};
            },
            &loss);
        bool newly = true;
        const auto request = [&](bool addressed, bool in_isr) {
            return overflow ? lifecycle.onEventQueueOverflow(in_isr, &newly)
                            : lifecycle.onSuspend(addressed, in_isr, &newly);
        };

        // Idle and not addressed: only a suspend is ignored, and it changes nothing.
        if (!overflow) {
            const auto generation = lifecycle.generation();
            CHECK(request(false, true) == SuspendAction::Ignore);
            CHECK_FALSE(newly);
            CHECK(lifecycle.generation() == generation);
            CHECK_FALSE(lifecycle.restartPending());
        }

        // Unconfigured with an address, or an overflow: a restart, with no session to lose.
        CHECK(request(true, true) == SuspendAction::DisconnectAndRestart);
        CHECK(newly);
        CHECK(lifecycle.state() == LifecycleState::Invalidated);
        CHECK(loss.count == 0);
        REQUIRE(lifecycle.beginRestart());

        // During the restart: a second one is requested, the state stays, nothing is lost.
        auto generation = lifecycle.generation();
        CHECK(request(false, false) == SuspendAction::DisconnectAndRestart);
        CHECK(newly);
        CHECK(lifecycle.state() == LifecycleState::Restarting);
        CHECK(lifecycle.restartPending());
        CHECK(lifecycle.generation() == generation + 1U);
        CHECK(loss.count == 0);
        lifecycle.completeRestart(true);
        CHECK(lifecycle.state() == LifecycleState::Invalidated);
        REQUIRE(lifecycle.beginRestart());
        lifecycle.completeRestart(true);
        REQUIRE(lifecycle.state() == LifecycleState::Unconfigured);

        // An active session: lost once, with this event's reason.
        lifecycle.onMounted(true);
        REQUIRE(lifecycle.tryPublish(true, true));
        const auto connection = lifecycle.connection();
        generation = lifecycle.generation();
        CHECK(request(false, true) == SuspendAction::DisconnectAndRestart);
        CHECK(newly);
        CHECK(lifecycle.generation() == generation + 1U);
        CHECK_FALSE(lifecycle.endpointsPotentiallyActive());
        CHECK(loss.count == 1);
        CHECK(loss.connection == connection);
        CHECK(loss.reason == (overflow ? LossReason::EventQueueOverflow : LossReason::Suspend));
        CHECK(loss.in_isr);
        CHECK(request(true, false) == SuspendAction::DisconnectAndRestart); // still pending
        CHECK_FALSE(newly);
        CHECK(loss.count == 1);
        CHECK(lifecycle.generation() == generation + 1U);
    }
}

TEST_CASE("Repeated USB recovery attempts cannot indefinitely report progress")
{
    stm32_usb::RecoveryProgress progress;
    CHECK(progress.servicePass(10));
    for (int64_t now = 0; now < 900'000; now += 50'000) {
        progress.beginAttempt(20 + now);
        CHECK(progress.creditAttempt(20 + now) == (now < 500'000));
        CHECK(progress.servicePass(20 + now + 1) == (now < 500'000));
    }
    CHECK_FALSE(progress.servicePass(900'000));
    CHECK(progress.servicePass(1'000'000));
    // Healthy idle passes restored a new recovery allowance.
    progress.beginAttempt(1'000'001);
    CHECK(progress.creditAttempt(1'000'002));
}

TEST_CASE("USB string descriptor encoder handles 35-char F411 product and enforces buffer bounds")
{
    std::array<uint16_t, stm32_usb::kMaxUsbStringChars + 2u> storage{};
    constexpr uint16_t kSentinel = 0xCAFEu;
    storage.back() = kSentinel;
    const auto buf = std::span<uint16_t>(storage.data(), stm32_usb::kMaxUsbStringChars + 1u);

    auto checkEncoded = [&](std::span<const uint16_t> dst, std::string_view expected, uint16_t sentinel) {
        CHECK(dst[0] == static_cast<uint16_t>((stm32_usb::kUsbDescStringType << 8) |
                                              (2u * (expected.size() + 1u))));
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CHECK(dst[i + 1u] == static_cast<uint8_t>(expected[i]));
        }
        CHECK(sentinel == kSentinel);
    };

    // Language ID descriptor.
    CHECK(stm32_usb::encodeLangIdDescriptor(buf, 0x0409u) == buf.data());
    CHECK(buf[0] == static_cast<uint16_t>((stm32_usb::kUsbDescStringType << 8) | 4u));
    CHECK(buf[1] == 0x0409u);
    CHECK(storage.back() == kSentinel);

    // The F411's 35-character product string previously overflowed a 33-word buffer into `owner`.
    constexpr std::string_view kF411Product = "DriveLink WeAct BlackPill STM32F411";
    static_assert(kF411Product.size() == 35u);
    CHECK(stm32_usb::encodeAsciiStringDescriptor(buf, kF411Product) == buf.data());
    checkEncoded(buf, kF411Product, storage.back());

    // Oversized ASCII string truncates cleanly without touching the sentinel.
    std::array<uint16_t, 5> small_buf{};
    small_buf.back() = kSentinel;
    const auto small_span = std::span<uint16_t>(small_buf.data(), 4u);
    CHECK(stm32_usb::encodeAsciiStringDescriptor(small_span, "abcdef") == small_span.data());
    checkEncoded(small_span, "abc", small_buf.back());

    // 12-byte STM32 UID encodes as 24 lower-case hex digits and respects buffer bounds.
    constexpr std::array<uint8_t, 12> kUid{0x13, 0x00, 0x3b, 0x00, 0x02, 0x51,
                                           0x35, 0x30, 0x36, 0x34, 0x38, 0x35};
    CHECK(stm32_usb::encodeHexStringDescriptor(buf, kUid) == buf.data());
    checkEncoded(buf, "13003b000251353036343835", storage.back());

    // Oversized hex input stops at (dst.size() - 1) / 2 bytes without overflowing.
    small_buf.fill(0);
    small_buf.back() = kSentinel;
    CHECK(stm32_usb::encodeHexStringDescriptor(small_span, kUid) == small_span.data());
    checkEncoded(small_span, "13", small_buf.back());

    // Empty spans return nullptr.
    CHECK(stm32_usb::encodeLangIdDescriptor({}, 0x0409u) == nullptr);
    CHECK(stm32_usb::encodeAsciiStringDescriptor({}, "x") == nullptr);
    CHECK(stm32_usb::encodeHexStringDescriptor({}, kUid) == nullptr);
}
