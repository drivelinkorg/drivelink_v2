#include "board_pins.hpp"
#include "capture_hw.hpp"
#include "gpio_hw.hpp"
#include "quad_hw.hpp"
#include "reset_lines.hpp"
#include "self_qual_hw.hpp"

#include "drivelink/fixture/cobs.hpp"
#include "drivelink/fixture/codec.hpp"
#include "drivelink/fixture/payload.hpp"
#include "drivelink/fixture/protocol.hpp"

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "pico/bootrom.h"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "tusb.h"
#include "device/dcd.h"
#include "hardware/sync.h"

#include <array>
#include <cstring>

#ifndef DRIVELINK_FIXTURE_VERSION_FULL
#define DRIVELINK_FIXTURE_VERSION_FULL "0.0.0"
#endif

namespace {

using namespace drivelink::fixture;

CobsStreamCollector<kMaxCobsFrameBytes> g_rx_collector;
std::array<uint8_t, kMaxFrameBytes> g_rx_scratch{};
std::array<uint8_t, kMaxPayload> g_tx_payload{};
std::array<uint8_t, kMaxWirePacketBytes> g_tx_wire{};
uint16_t g_bulk_seq = 1U;

// TinyUSB's reset hook can run in IRQ context. Hardware teardown runs on core 0
// after the USB task returns, with the old session invalidated first.
volatile bool g_usb_loss_pending = false;
bool g_connected = false;
uint32_t g_session = 0;
uint32_t g_command_session = 0;
bool g_tx_needs_delimiter = false;

void safeReleaseAllOutputs();

void serviceUsb()
{
    tud_task();
    const uint32_t irq_state = save_and_disable_interrupts();
    const bool lost = g_usb_loss_pending;
    g_usb_loss_pending = false;
    restore_interrupts(irq_state);
    const bool connected = tud_cdc_connected();
    if (lost || (g_connected && !connected)) {
        ++g_session;
        safeReleaseAllOutputs();
        g_rx_collector.reset();
        if (tud_mounted()) {
            tud_cdc_read_flush();
            tud_cdc_write_clear();
        }
        g_tx_needs_delimiter = true;
    }
    g_connected = connected;
    if (g_connected && g_tx_needs_delimiter && tud_cdc_write_available() != 0U) {
        const uint8_t delimiter = 0U;
        if (tud_cdc_write(&delimiter, 1U) == 1U) {
            g_tx_needs_delimiter = false;
            tud_cdc_write_flush();
        }
    }
}

bool trySendBulkFrame(const BulkEdgeStreamPacket &pkt, void *ctx);

bool pollUsb()
{
    serviceUsb();
    if (!g_connected || g_usb_loss_pending || g_command_session != g_session) {
        return false;
    }
    hw::capturePoll(trySendBulkFrame, nullptr);
    return true;
}

bool writeCdcFrame(const uint8_t *data, size_t len, bool wait)
{
    const uint32_t session = g_session;
    const absolute_time_t deadline = make_timeout_time_ms(200);
    while (g_connected && !g_usb_loss_pending && session == g_session) {
        // Queue only a complete frame. A failed write cannot consume the next
        // reply's delimiter or make an unqueued final bulk marker look sent.
        if (!g_tx_needs_delimiter && tud_cdc_write_available() >= len) {
            const uint32_t wrote = tud_cdc_write(data, static_cast<uint32_t>(len));
            g_tx_needs_delimiter = wrote != len;
            tud_cdc_write_flush();
            return wrote == len;
        }
        if (!wait || time_reached(deadline)) {
            return false;
        }
        serviceUsb();
    }
    return false;
}

void sendFrame(uint8_t msg_type, uint16_t seq, const uint8_t *payload, size_t payload_len)
{
    const size_t wire_len = encodeFrame(
        msg_type, seq, 0, payload, payload_len, g_tx_wire.data(), g_tx_wire.size());
    if (wire_len > 0 && g_command_session == g_session) {
        writeCdcFrame(g_tx_wire.data(), wire_len, true);
    }
}

bool trySendBulkFrame(const BulkEdgeStreamPacket &pkt, void *ctx)
{
    if (!g_connected || g_usb_loss_pending ||
        (ctx && *static_cast<const uint32_t *>(ctx) != g_session)) {
        return false;
    }
    const size_t plen = encodePayload(pkt, g_tx_payload.data(), g_tx_payload.size());
    if (plen == 0U) {
        return false;
    }
    const size_t wire_len = encodeFrame(
        static_cast<uint8_t>(MsgType::BulkEdgeStream), g_bulk_seq++, 0, g_tx_payload.data(), plen, g_tx_wire.data(), g_tx_wire.size());
    if (wire_len == 0U) {
        return false;
    }
    return writeCdcFrame(g_tx_wire.data(), wire_len, (pkt.flags & BulkEdgeFinalFlush) != 0U);
}

void sendError(const DecodedFrame &request, Status status)
{
    const uint8_t payload = static_cast<uint8_t>(status);
    sendFrame(responseType(request.msg_type), request.seq, &payload, 1U);
}

template <class Response>
void sendResponse(const DecodedFrame &request, const Response &rsp)
{
    const size_t plen = encodePayload(rsp, g_tx_payload.data(), g_tx_payload.size());
    if (plen == 0U) {
        sendError(request, Status::ErrBadArg);
        return;
    }
    sendFrame(responseType(request.msg_type), request.seq, g_tx_payload.data(), plen);
}

/// Decode a Request, run `execute` on it and send the response it returns.
template <class Request, class Execute>
void answer(const DecodedFrame &frame, Execute execute)
{
    Request req{};
    if (!decodePayload(frame.payload, frame.payload_len, req)) {
        sendError(frame, Status::ErrBadLen);
        return;
    }
    sendResponse(frame, execute(req));
}

void safeReleaseAllOutputs()
{
    hw::resetLinesReleaseAll();
    hw::selfQualificationForceStop();
    hw::quadForceStop();
    hw::captureForceStop();
    hw::gpioReleaseAll();
}

HelloResponse helloResponse()
{
    const uint32_t sys_clk = clock_get_hz(clk_sys);
    HelloResponse rsp{};
    rsp.status = Status::Ok;
    rsp.proto_ver = kProtocolVersion;
    rsp.sys_clk_hz = sys_clk;
    rsp.capture_tick_hz = sys_clk / kCaptureCyclesPerTick;
    rsp.capabilities = pins::kCapabilities;

    pico_unique_board_id_t uid{};
    pico_get_unique_board_id(&uid);
    static_assert(sizeof(uid.id) == kBoardIdLen);
    std::memcpy(rsp.board_id.data(), uid.id, kBoardIdLen);

    const char *ver = DRIVELINK_FIXTURE_VERSION_FULL;
    size_t vlen = std::strlen(ver);
    if (vlen > kMaxFwVersionLen) {
        vlen = kMaxFwVersionLen;
    }
    rsp.fw_ver_len = static_cast<uint8_t>(vlen);
    std::memcpy(rsp.fw_ver.data(), ver, vlen);

    rsp.channel_count = static_cast<uint8_t>(pins::kChannelMap.size());
    for (size_t i = 0; i < pins::kChannelMap.size(); ++i) {
        rsp.channels[i] = pins::kChannelMap[i];
    }
    return rsp;
}

void handleSelfQual(const DecodedFrame &frame)
{
    if (frame.payload_len != 0) {
        sendError(frame, Status::ErrBadLen);
        return;
    }
    const Status st = hw::pinGuard().checkSelfQualStart();
    if (st != Status::Ok) {
        sendError(frame, st);
        return;
    }
    hw::pinGuard().setSelfQualActive(true);
    gpio_put(pins::kLedPin, true);
    const SelfQualResponse rsp = hw::runSelfQualification(clock_get_hz(clk_sys), pollUsb);
    gpio_put(pins::kLedPin, false);
    hw::pinGuard().setSelfQualActive(false);
    sendResponse(frame, rsp);
}

void handleRebootToBootsel(const DecodedFrame &frame)
{
    RebootToBootselRequest req{};
    if (!decodePayload(frame.payload, frame.payload_len, req)) {
        sendError(frame, Status::ErrBadLen);
        return;
    }
    if (req.magic != kRebootToBootselMagic) {
        sendError(frame, Status::ErrBadArg);
        return;
    }
    safeReleaseAllOutputs();
    const uint8_t ok = static_cast<uint8_t>(Status::Ok);
    sendFrame(responseType(frame.msg_type), frame.seq, &ok, 1);

    const absolute_time_t flush_wait = make_timeout_time_ms(50);
    while (!time_reached(flush_wait)) {
        serviceUsb();
        sleep_us(200);
    }
    rom_reset_usb_boot(0, 0);
}

GetClockResponse clockResponse()
{
    GetClockResponse rsp{};
    rsp.status = Status::Ok;
    rsp.uptime_us = time_us_64();
    rsp.sys_clk_hz = clock_get_hz(clk_sys);
    return rsp;
}

void dispatchEncodedFrame(const uint8_t *encoded, size_t encoded_len)
{
    DecodedFrame frame{};
    if (!decodeFrame(encoded, encoded_len, g_rx_scratch.data(), g_rx_scratch.size(), frame)) {
        return;
    }
    if (!g_connected || g_usb_loss_pending || !isControlRequest(frame.msg_type)) {
        return;
    }

    g_command_session = g_session;
    if (frame.flags != 0U) {
        sendError(frame, Status::ErrBadArg);
        return;
    }

    switch (static_cast<MsgType>(frame.msg_type)) {
    case MsgType::HelloReq:
        return answer<EmptyRequest>(frame, [](const auto &) { return helloResponse(); });
    case MsgType::ResetTargetReq:
        return answer<ResetTargetRequest>(frame, [](const auto &req) { return hw::resetLinesExecute(req, pollUsb); });
    case MsgType::SelfQualReq:
        return handleSelfQual(frame);
    case MsgType::RebootToBootselReq:
        return handleRebootToBootsel(frame);
    case MsgType::GetClockReq:
        return answer<EmptyRequest>(frame, [](const auto &) { return clockResponse(); });
    case MsgType::GpioConfigReq:
        return answer<GpioConfigRequest>(frame, hw::gpioConfigExecute);
    case MsgType::GpioReadReq:
        return answer<GpioReadRequest>(frame, hw::gpioReadExecute);
    case MsgType::GpioWriteReq:
        return answer<GpioWriteRequest>(frame, hw::gpioWriteExecute);
    case MsgType::QuadStartReq:
        return answer<QuadStartRequest>(
            frame, [](const auto &req) { return hw::quadStartExecute(clock_get_hz(clk_sys), req); });
    case MsgType::QuadStopReq:
        return answer<EmptyRequest>(frame, [](const auto &) { return hw::quadStopExecute(); });
    case MsgType::QuadStatusReq:
        return answer<EmptyRequest>(frame, [](const auto &) { return hw::quadStatusExecute(); });
    case MsgType::QuadGlitchReq:
        return answer<QuadGlitchRequest>(
            frame, [](const auto &req) { return hw::quadGlitchExecute(clock_get_hz(clk_sys), req, pollUsb); });
    case MsgType::CaptureStartReq:
        return answer<CaptureStartRequest>(frame, hw::captureStartExecute);
    case MsgType::CaptureStopReq:
        return answer<EmptyRequest>(
            frame, [](const auto &) { return hw::captureStopExecute(trySendBulkFrame, &g_command_session); });
    case MsgType::CaptureReadReq:
        return answer<CaptureReadRequest>(frame, [](const auto &req) {
            return hw::captureReadExecute(req, trySendBulkFrame, &g_command_session);
        });
    default:
        return sendError(frame, Status::ErrUnknownOp);
    }
}

void updateStatusLed()
{
    if (hw::resetLinesAnyAsserted() || hw::captureIsActive() || hw::pinGuard().quadActive()) {
        gpio_put(pins::kLedPin, true);
        return;
    }
    const uint32_t phase_ms = to_ms_since_boot(get_absolute_time()) % 1000U;
    if (tud_cdc_connected()) {
        const bool on = (phase_ms < 80U) || (phase_ms >= 180U && phase_ms < 260U);
        gpio_put(pins::kLedPin, on);
    } else {
        gpio_put(pins::kLedPin, phase_ms < 100U);
    }
}

} // namespace

extern "C" uint32_t tusb_time_millis_api(void)
{
    return to_ms_since_boot(get_absolute_time());
}

extern "C" void tud_event_hook_cb(uint8_t, uint32_t event_id, bool)
{
    if (event_id == DCD_EVENT_BUS_RESET || event_id == DCD_EVENT_UNPLUGGED ||
        event_id == DCD_EVENT_SUSPEND) {
        g_usb_loss_pending = true;
    }
}

extern "C" void tud_umount_cb(void)
{
    g_usb_loss_pending = true;
}

extern "C" void tud_suspend_cb(bool)
{
    g_usb_loss_pending = true;
}

extern "C" void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)itf;
    (void)rts;
    if (!dtr) {
        g_usb_loss_pending = true;
    }
}

int main()
{
    hw::resetLinesInit();
    hw::gpioInitSafe();
    hw::captureInit();
    hw::quadInit();

    gpio_init(pins::kLedPin);
    gpio_set_dir(pins::kLedPin, GPIO_OUT);
    gpio_put(pins::kLedPin, false);

    tusb_rhport_init_t usb_init = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_AUTO,
    };
    tusb_init(0, &usb_init);

    std::array<uint8_t, 64> rx_chunk{};
    while (true) {
        serviceUsb();
        if (!g_connected && tud_mounted() && tud_cdc_available() != 0U) {
            tud_cdc_read_flush();
        }
        // Bound per-iteration RX work so capture and underrun handling get serviced.
        if (g_connected && !g_usb_loss_pending && tud_cdc_available() > 0) {
            const uint32_t session = g_session;
            const uint32_t n = tud_cdc_read(rx_chunk.data(), static_cast<uint32_t>(rx_chunk.size()));
            for (uint32_t i = 0; i < n && session == g_session && !g_usb_loss_pending; ++i) {
                const auto res = g_rx_collector.feed(rx_chunk[i]);
                if (res == CobsStreamCollector<kMaxCobsFrameBytes>::FeedResult::FrameReady) {
                    dispatchEncodedFrame(g_rx_collector.frameData(), g_rx_collector.frameSize());
                    serviceUsb();
                }
            }
        }
        hw::capturePoll(trySendBulkFrame, nullptr);
        hw::quadPoll();
        updateStatusLed();
    }
}
