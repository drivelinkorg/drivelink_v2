#include "board_pins.hpp"
#include "reset_lines.hpp"
#include "self_qual_hw.hpp"

#include "drivelink/fixture/cobs.hpp"
#include "drivelink/fixture/codec.hpp"
#include "drivelink/fixture/protocol.hpp"

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "pico/bootrom.h"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "tusb.h"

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
bool g_self_qual_busy = false;

void pollUsb()
{
    tud_task();
}

void writeCdcAll(const uint8_t *data, size_t len)
{
    size_t sent = 0;
    const absolute_time_t deadline = make_timeout_time_ms(200);
    while (sent < len && tud_cdc_connected() && !time_reached(deadline)) {
        const uint32_t avail = tud_cdc_write_available();
        if (avail > 0) {
            const uint32_t chunk = (len - sent < avail) ? static_cast<uint32_t>(len - sent) : avail;
            sent += tud_cdc_write(data + sent, chunk);
            tud_cdc_write_flush();
        }
        tud_task();
    }
}

void sendFrame(uint8_t msg_type, uint16_t seq, const uint8_t *payload, size_t payload_len)
{
    const size_t wire_len = encodeFrame(
        msg_type, seq, 0, payload, payload_len, g_tx_wire.data(), g_tx_wire.size());
    if (wire_len > 0) {
        writeCdcAll(g_tx_wire.data(), wire_len);
    }
}

void sendError(uint8_t req_type, uint16_t seq, Status status)
{
    const uint8_t rsp_type = static_cast<uint8_t>(req_type | 0x40U);
    const size_t wire_len = encodeStatusResponse(rsp_type, seq, status, g_tx_wire.data(), g_tx_wire.size());
    if (wire_len > 0) {
        writeCdcAll(g_tx_wire.data(), wire_len);
    }
}

void handleHello(uint16_t seq, const DecodedFrame &frame)
{
    if (frame.payload_len != 0) {
        sendError(frame.msg_type, seq, Status::ErrBadLen);
        return;
    }

    HelloResponse rsp{};
    rsp.status = Status::Ok;
    rsp.proto_ver = kProtocolVersion;
    rsp.sys_clk_hz = clock_get_hz(clk_sys);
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

    const size_t plen = encodeHelloPayload(rsp, g_tx_payload.data(), g_tx_payload.size());
    if (plen == 0) {
        sendError(frame.msg_type, seq, Status::ErrBadArg);
        return;
    }
    sendFrame(static_cast<uint8_t>(MsgType::HelloRsp), seq, g_tx_payload.data(), plen);
}

void handleResetTarget(uint16_t seq, const DecodedFrame &frame)
{
    ResetTargetRequest req{};
    if (!decodeResetTargetPayload(frame.payload, frame.payload_len, req)) {
        sendError(frame.msg_type, seq, Status::ErrBadLen);
        return;
    }
    const ResetTargetResponse rsp = hw::resetLinesExecute(req, pollUsb);
    const size_t plen = encodeResetTargetResponsePayload(rsp, g_tx_payload.data(), g_tx_payload.size());
    if (plen == 0) {
        sendError(frame.msg_type, seq, Status::ErrBadArg);
        return;
    }
    sendFrame(static_cast<uint8_t>(MsgType::ResetTargetRsp), seq, g_tx_payload.data(), plen);
}

void handleSelfQual(uint16_t seq, const DecodedFrame &frame)
{
    if (frame.payload_len != 0) {
        sendError(frame.msg_type, seq, Status::ErrBadLen);
        return;
    }
    if (g_self_qual_busy) {
        sendError(frame.msg_type, seq, Status::ErrBusy);
        return;
    }
    g_self_qual_busy = true;
    gpio_put(pins::kLedPin, true);
    const SelfQualResponse rsp = hw::runSelfQualification(clock_get_hz(clk_sys));
    gpio_put(pins::kLedPin, false);
    g_self_qual_busy = false;

    const size_t plen = encodeSelfQualPayload(rsp, g_tx_payload.data(), g_tx_payload.size());
    if (plen == 0) {
        sendError(frame.msg_type, seq, Status::ErrBadArg);
        return;
    }
    sendFrame(static_cast<uint8_t>(MsgType::SelfQualRsp), seq, g_tx_payload.data(), plen);
}

void handleRebootToBootsel(uint16_t seq, const DecodedFrame &frame)
{
    uint32_t magic = 0;
    if (!decodeRebootToBootselPayload(frame.payload, frame.payload_len, magic)) {
        sendError(frame.msg_type, seq, Status::ErrBadLen);
        return;
    }
    if (magic != kRebootToBootselMagic) {
        sendError(frame.msg_type, seq, Status::ErrBadArg);
        return;
    }
    const uint8_t ok = static_cast<uint8_t>(Status::Ok);
    sendFrame(static_cast<uint8_t>(MsgType::RebootToBootselRsp), seq, &ok, 1);

    const absolute_time_t flush_wait = make_timeout_time_ms(50);
    while (!time_reached(flush_wait)) {
        tud_task();
        sleep_us(200);
    }
    hw::resetLinesReleaseAll();
    rom_reset_usb_boot(0, 0);
}

void dispatchEncodedFrame(const uint8_t *encoded, size_t encoded_len)
{
    DecodedFrame frame{};
    if (!decodeFrame(encoded, encoded_len, g_rx_scratch.data(), g_rx_scratch.size(), frame)) {
        return;
    }
    if (!isControlRequest(frame.msg_type)) {
        return;
    }

    switch (static_cast<MsgType>(frame.msg_type)) {
    case MsgType::HelloReq:
        handleHello(frame.seq, frame);
        break;
    case MsgType::ResetTargetReq:
        handleResetTarget(frame.seq, frame);
        break;
    case MsgType::SelfQualReq:
        handleSelfQual(frame.seq, frame);
        break;
    case MsgType::RebootToBootselReq:
        handleRebootToBootsel(frame.seq, frame);
        break;
    default:
        sendError(frame.msg_type, frame.seq, Status::ErrUnknownOp);
        break;
    }
}

void updateStatusLed()
{
    if (hw::resetLinesAnyAsserted()) {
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

extern "C" void tud_umount_cb(void)
{
    hw::resetLinesReleaseAll();
    g_rx_collector.reset();
}

extern "C" void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    hw::resetLinesReleaseAll();
}

extern "C" void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)itf;
    (void)rts;
    if (!dtr) {
        g_rx_collector.reset();
    }
}

int main()
{
    hw::resetLinesInit();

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
        tud_task();
        while (tud_cdc_available() > 0) {
            const uint32_t n = tud_cdc_read(rx_chunk.data(), static_cast<uint32_t>(rx_chunk.size()));
            for (uint32_t i = 0; i < n; ++i) {
                const auto res = g_rx_collector.feed(rx_chunk[i]);
                if (res == CobsStreamCollector<kMaxCobsFrameBytes>::FeedResult::FrameReady) {
                    dispatchEncodedFrame(g_rx_collector.frameData(), g_rx_collector.frameSize());
                }
            }
        }
        updateStatusLed();
    }
}
