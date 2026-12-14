#include "capture_hw.hpp"

#include "capture.pio.h"
#include "gpio_hw.hpp"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "pico/time.h"

#include <array>

namespace drivelink::fixture::hw {
namespace {

constexpr uint32_t kRingWords = 4096U;
constexpr uint32_t kRingMask = kRingWords - 1U;
constexpr uint32_t kRingBytesLog2 = 14U; // 4096 * 4 = 16384 bytes
constexpr uint32_t kDmaTransferCount = 0x0FFFFFFFU;
constexpr uint64_t kBulkFlushIntervalUs = 2000ULL;

struct alignas(16384) CaptureRing {
    uint32_t words[kRingWords]{};
};

std::array<CaptureRing, kMaxCaptureChannels> g_rings{};

struct ChannelState {
    bool active = false;
    uint8_t gpio = 0xFFU;
    int dma_ch = -1;
    uint32_t cpu_reads = 0;
    CaptureReducer reducer{};
    std::array<uint32_t, kMaxBulkEdgeWords> bulk_words{};
    uint16_t bulk_count = 0;
    uint64_t bulk_base_tick = 0;
    uint32_t bulk_dropped = 0;
    uint64_t last_flush_us = 0;
};

std::array<ChannelState, kMaxCaptureChannels> g_chans{};
bool g_prog_loaded = false;
uint g_prog_offset = 0;
uint8_t g_active_mask = 0;
bool g_stream_bulk = false;
bool g_self_qual_mode = false;

void ensureProgramLoaded()
{
    if (!g_prog_loaded) {
        g_prog_offset = pio_add_program(pio0, &capture_edge_program);
        g_prog_loaded = true;
    }
}

void startHardwareChannels(uint8_t chan_mask, const uint8_t *gpio_map, bool stream_bulk, uint8_t &initial_levels_out)
{
    ensureProgramLoaded();
    initial_levels_out = 0U;
    g_stream_bulk = stream_bulk;
    uint32_t sm_mask = 0U;
    const uint64_t now_us = time_us_64();

    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((chan_mask & (1U << ch)) == 0U) {
            continue;
        }
        const uint8_t gpio = gpio_map[ch];
        auto &st = g_chans[ch];
        st.active = true;
        st.gpio = gpio;
        st.cpu_reads = 0U;
        st.bulk_count = 0U;
        st.bulk_base_tick = 0ULL;
        st.bulk_dropped = 0U;
        st.last_flush_us = now_us;

        gpio_init(gpio);
        gpio_disable_pulls(gpio);
        gpio_set_dir(gpio, GPIO_IN);
        const uint8_t init_lvl = gpio_get(gpio) ? 1U : 0U;
        if (init_lvl != 0U) {
            initial_levels_out |= static_cast<uint8_t>(1U << ch);
        }
        st.reducer.reset(ch, init_lvl);

        if (st.dma_ch < 0) {
            st.dma_ch = dma_claim_unused_channel(true);
        }

        const uint sm = ch;
        pio_sm_set_enabled(pio0, sm, false);
        pio_sm_clear_fifos(pio0, sm);
        pio_sm_restart(pio0, sm);

        pio_sm_config cfg = capture_edge_program_get_default_config(g_prog_offset);
        sm_config_set_jmp_pin(&cfg, gpio);
        sm_config_set_in_shift(&cfg, false, false, 32);
        sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
        sm_config_set_clkdiv(&cfg, 1.0f);
        pio_sm_init(pio0, sm, g_prog_offset, &cfg);

        // Preload X = 0xFFFFFFFF (~0) and start at wait_low if pin is already high.
        pio_sm_exec(pio0, sm, pio_encode_mov_not(pio_x, pio_null));
        const uint start_pc = g_prog_offset + (init_lvl ? capture_edge_offset_wait_low : capture_edge_offset_wait_high);
        pio_sm_exec(pio0, sm, pio_encode_jmp(start_pc));

        pio0->fdebug = (1U << (PIO_FDEBUG_RXSTALL_LSB + sm));

        dma_channel_config dcfg = dma_channel_get_default_config(static_cast<uint>(st.dma_ch));
        channel_config_set_transfer_data_size(&dcfg, DMA_SIZE_32);
        channel_config_set_read_increment(&dcfg, false);
        channel_config_set_write_increment(&dcfg, true);
        channel_config_set_ring(&dcfg, true, kRingBytesLog2);
        channel_config_set_dreq(&dcfg, pio_get_dreq(pio0, sm, false));
        dma_channel_configure(static_cast<uint>(st.dma_ch),
                              &dcfg,
                              g_rings[ch].words,
                              &pio0->rxf[sm],
                              kDmaTransferCount,
                              true);

        sm_mask |= (1U << sm);
    }

    g_active_mask = chan_mask;
    if (sm_mask != 0U) {
        pio_enable_sm_mask_in_sync(pio0, sm_mask);
    }
}

void stopHardwareChannels()
{
    if (g_active_mask != 0U) {
        pio_set_sm_mask_enabled(pio0, g_active_mask, false);
    }
    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((g_active_mask & (1U << ch)) == 0U) {
            continue;
        }
        auto &st = g_chans[ch];
        if (st.dma_ch >= 0) {
            dma_channel_abort(static_cast<uint>(st.dma_ch));
        }
        if (st.gpio <= 28U) {
            gpio_init(st.gpio);
            gpio_disable_pulls(st.gpio);
            gpio_set_dir(st.gpio, GPIO_IN);
        }
        st.active = false;
    }
    g_active_mask = 0U;
    g_stream_bulk = false;
}

bool flushBulkStaging(ChannelState &st, uint8_t ch, bool final_flush, BulkEdgeEmitFn emit_fn, void *emit_ctx)
{
    if (!emit_fn || (st.bulk_count == 0U && !final_flush)) {
        return true;
    }
    BulkEdgeStreamPacket pkt{};
    pkt.chan = ch;
    pkt.flags = final_flush ? static_cast<uint8_t>(BulkEdgeFinalFlush) : uint8_t{0};
    pkt.dropped = st.bulk_dropped;
    pkt.count = st.bulk_count;
    pkt.base_tick = st.bulk_base_tick;
    for (uint16_t i = 0; i < st.bulk_count; ++i) {
        pkt.raw_words[i] = st.bulk_words[i];
    }
    if (!emit_fn(pkt, emit_ctx)) {
        return false;
    }
    st.bulk_count = 0U;
    st.last_flush_us = time_us_64();
    return true;
}

void drainChannel(uint8_t ch,
                  uint32_t max_words,
                  bool final_flush,
                  BulkEdgeEmitFn emit_fn,
                  void *emit_ctx,
                  DecodedEdge *edges_out,
                  size_t *edges_count,
                  size_t edges_cap)
{
    auto &st = g_chans[ch];
    if (!st.active || st.dma_ch < 0) {
        return;
    }
    const uint32_t stall_bit = 1U << (PIO_FDEBUG_RXSTALL_LSB + ch);
    if ((pio0->fdebug & stall_bit) != 0U) {
        pio0->fdebug = stall_bit;
        st.reducer.addOverflow(1U);
        st.bulk_dropped += 1U;
    }

    const uint32_t rem = dma_hw->ch[st.dma_ch].transfer_count;
    const uint32_t dma_writes = (rem <= kDmaTransferCount) ? (kDmaTransferCount - rem) : 0U;
    uint32_t unread = dma_writes - st.cpu_reads;
    if (unread > kRingWords) {
        const uint32_t lost = unread - kRingWords;
        st.reducer.addOverflow(lost);
        st.bulk_dropped += lost;
        st.cpu_reads = dma_writes - kRingWords;
        unread = kRingWords;
    }

    const uint32_t to_read = (unread < max_words) ? unread : max_words;
    for (uint32_t i = 0; i < to_read; ++i) {
        const uint32_t word = g_rings[ch].words[st.cpu_reads & kRingMask];
        ++st.cpu_reads;
        const DecodedEdge edge = st.reducer.feedPioWord(word);

        if (edges_out && edges_count && *edges_count < edges_cap) {
            edges_out[(*edges_count)++] = edge;
        }
        if (g_stream_bulk) {
            if (st.bulk_count == 0U) {
                st.bulk_base_tick = edge.tick64 & ~0x7FFFFFFFULL;
            }
            st.bulk_words[st.bulk_count++] = CaptureReducer::packStreamWord(edge.level, edge.tick64);
            if (st.bulk_count >= kMaxBulkEdgeWords) {
                if (!flushBulkStaging(st, ch, false, emit_fn, emit_ctx)) {
                    // USB TX busy: drop staging batch if we would block real-time polling.
                    st.bulk_dropped += st.bulk_count;
                    st.bulk_count = 0U;
                }
            }
        }
    }

    if (g_stream_bulk && emit_fn) {
        const uint64_t now_us = time_us_64();
        if (final_flush) {
            bool sent_final = false;
            if (st.bulk_count > 0U) {
                sent_final = flushBulkStaging(st, ch, true, emit_fn, emit_ctx);
                if (!sent_final) {
                    st.bulk_dropped += st.bulk_count;
                    st.bulk_count = 0U;
                }
            }
            if (!sent_final) {
                flushBulkStaging(st, ch, true, emit_fn, emit_ctx);
            }
        } else if (st.bulk_count > 0U && unread == to_read && (now_us - st.last_flush_us) >= kBulkFlushIntervalUs) {
            flushBulkStaging(st, ch, false, emit_fn, emit_ctx);
        }
    }
}

} // namespace

void captureInit()
{
    g_active_mask = 0U;
    g_stream_bulk = false;
    g_self_qual_mode = false;
    for (auto &st : g_chans) {
        st.active = false;
        st.dma_ch = -1;
    }
}

bool captureIsActive()
{
    return g_active_mask != 0U;
}

CaptureStartResponse captureStartExecute(const CaptureStartRequest &req)
{
    CaptureStartResponse rsp{};
    if ((req.flags & ~CaptureFlagStreamBulk) != 0U) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }
    const Status st = pinGuard().checkCaptureStart(req.chan_mask);
    if (st != Status::Ok) {
        rsp.status = st;
        return rsp;
    }
    std::array<uint8_t, kMaxCaptureChannels> gpio_map{};
    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        gpio_map[ch] = captureChannelGpio(ch);
    }
    uint8_t init_levels = 0U;
    g_self_qual_mode = false;
    startHardwareChannels(req.chan_mask, gpio_map.data(), (req.flags & CaptureFlagStreamBulk) != 0U, init_levels);
    pinGuard().setCaptureMask(req.chan_mask);

    rsp.status = Status::Ok;
    rsp.active_mask = g_active_mask;
    rsp.start_uptime_us = time_us_64();
    rsp.initial_levels = init_levels;
    return rsp;
}

CaptureStopResponse captureStopExecute(BulkEdgeEmitFn emit_fn, void *emit_ctx)
{
    CaptureStopResponse rsp{};
    if (g_self_qual_mode || g_active_mask == 0U) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }

    const uint8_t mask = g_active_mask;
    pio_set_sm_mask_enabled(pio0, mask, false);
    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((mask & (1U << ch)) == 0U) {
            continue;
        }
        drainChannel(ch, kRingWords, true, emit_fn, emit_ctx, nullptr, nullptr, 0U);
        rsp.channels[rsp.count++] = g_chans[ch].reducer.snapshot(false);
    }

    stopHardwareChannels();
    pinGuard().setCaptureMask(0U);
    rsp.status = Status::Ok;
    rsp.stop_uptime_us = time_us_64();
    return rsp;
}

CaptureReadResponse captureReadExecute(const CaptureReadRequest &req)
{
    CaptureReadResponse rsp{};
    if (g_self_qual_mode || g_active_mask == 0U || req.chan_mask == 0U ||
        (req.chan_mask & ~g_active_mask) != 0U || req.reset_summary > 1U) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }

    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((req.chan_mask & (1U << ch)) == 0U) {
            continue;
        }
        drainChannel(ch, kRingWords, false, nullptr, nullptr, nullptr, nullptr, 0U);
        rsp.channels[rsp.count++] = g_chans[ch].reducer.snapshot(req.reset_summary != 0U);
    }
    rsp.status = Status::Ok;
    rsp.uptime_us = time_us_64();
    return rsp;
}

void capturePoll(BulkEdgeEmitFn emit_fn, void *emit_ctx)
{
    if (g_self_qual_mode || g_active_mask == 0U) {
        return;
    }
    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((g_active_mask & (1U << ch)) != 0U) {
            drainChannel(ch, 256U, false, emit_fn, emit_ctx, nullptr, nullptr, 0U);
        }
    }
}

void captureForceStop()
{
    stopHardwareChannels();
    g_self_qual_mode = false;
    pinGuard().setCaptureMask(0U);
}

bool selfQualCaptureStart(const uint8_t *pins, uint8_t count, SelfQualCaptureSession &session)
{
    if (!pins || count == 0U || count > kMaxCaptureChannels || g_active_mask != 0U) {
        return false;
    }
    std::array<uint8_t, kMaxCaptureChannels> gpio_map{};
    uint8_t mask = 0U;
    for (uint8_t i = 0; i < count; ++i) {
        gpio_map[i] = pins[i];
        mask |= static_cast<uint8_t>(1U << i);
    }
    uint8_t init_levels = 0U;
    g_self_qual_mode = true;
    startHardwareChannels(mask, gpio_map.data(), false, init_levels);
    session.active_mask = mask;
    return true;
}

void selfQualCaptureDrain(SelfQualCaptureSession &session,
                          uint8_t chan_idx,
                          DecodedEdge *edges_out,
                          size_t &edges_count,
                          size_t edges_cap)
{
    if ((session.active_mask & (1U << chan_idx)) == 0U) {
        return;
    }
    drainChannel(chan_idx, 512U, false, nullptr, nullptr, edges_out, &edges_count, edges_cap);
}

ChannelSummary selfQualCaptureSummary(uint8_t chan_idx)
{
    if (chan_idx >= kMaxCaptureChannels) {
        return ChannelSummary{};
    }
    return g_chans[chan_idx].reducer.summary();
}

uint32_t selfQualCaptureHighCount(uint8_t chan_idx)
{
    if (chan_idx >= kMaxCaptureChannels) {
        return 0U;
    }
    return g_chans[chan_idx].reducer.highCount();
}

void selfQualCaptureStop(SelfQualCaptureSession &session)
{
    (void)session;
    stopHardwareChannels();
    g_self_qual_mode = false;
    session.active_mask = 0U;
}

} // namespace drivelink::fixture::hw
