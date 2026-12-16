#include "capture_hw.hpp"

#include "capture.pio.h"
#include "gpio_hw.hpp"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/time.h"

#include <algorithm>
#include <array>

namespace drivelink::fixture::hw {
namespace {

constexpr uint32_t kRingWords = 4096U;
constexpr uint32_t kRingMask = kRingWords - 1U;
constexpr uint32_t kRingBytesLog2 = 14U; // 4096 * 4 = 16384 bytes
// Reload on an integral number of rings. TRANS_COUNT tracks committed writes.
constexpr uint32_t kDmaTransferCount = 0x0FFFF000U;
constexpr uint32_t kDmaCountMask = 0x0FFFFFFFU;
constexpr uint64_t kMaxCaptureUs = 70'000'000ULL; // below a 31-bit epoch at 30 MHz
constexpr uint32_t kCopyWords = 256U;
static_assert(kDmaTransferCount % kRingWords == 0U);
constexpr uint64_t kBulkFlushIntervalUs = 2000ULL;

struct alignas(16384) CaptureRing {
    uint32_t words[kRingWords]{};
};

std::array<CaptureRing, kMaxActiveCaptureChannels> g_rings{};

struct ChannelState {
    bool active = false;
    uint8_t gpio = 0xFFU;
    int dma_ch = -1;
    uint32_t cpu_reads = 0;
    uint32_t dma_writes = 0;
    uint32_t dma_position = 0;
    CaptureReducer reducer{};
    BulkEdgeBatch bulk{};
    uint32_t bulk_dropped = 0;
    uint64_t last_flush_us = 0;
};

std::array<ChannelState, kMaxActiveCaptureChannels> g_chans{};
bool g_pio0_loaded = false;
uint g_pio0_offset = 0;
bool g_pio2_loaded = false;
uint g_pio2_offset = 0;
PIO g_active_pio = pio0;
uint g_active_prog_offset = 0;
uint8_t g_chan_offset = 0;
uint8_t g_active_mask = 0;
bool g_stream_bulk = false;
bool g_self_qual_mode = false;
uint64_t g_started_us = 0U;
std::array<uint32_t, kCopyWords> g_copy{};

uint32_t committedWords(ChannelState &st)
{
    const uint32_t remaining = dma_hw->ch[st.dma_ch].transfer_count & kDmaCountMask;
    st.dma_writes += captureDmaAdvance(st.dma_position, remaining, kDmaTransferCount);
    st.dma_position = remaining == 0U ? 0U : kDmaTransferCount - remaining;
    return st.dma_writes;
}

bool captureExpired()
{
    return g_active_mask != 0U && time_us_64() - g_started_us >= kMaxCaptureUs;
}

uint ensureProgramLoaded(PIO pio)
{
    if (pio == pio0) {
        if (!g_pio0_loaded) {
            g_pio0_offset = pio_add_program(pio0, &capture_edge_program);
            g_pio0_loaded = true;
        }
        return g_pio0_offset;
    }
    if (!g_pio2_loaded) {
        g_pio2_offset = pio_add_program(pio2, &capture_edge_program);
        g_pio2_loaded = true;
    }
    return g_pio2_offset;
}

bool startHardwareChannels(uint8_t chan_mask, const uint8_t *slot_gpios, bool stream_bulk, uint8_t &initial_levels_out)
{
    const bool h723_bank = (chan_mask & 0xF0U) != 0U;
    g_active_pio = h723_bank ? pio2 : pio0;
    g_chan_offset = h723_bank ? 4U : 0U;
    g_active_prog_offset = ensureProgramLoaded(g_active_pio);
    const uint8_t slot_mask = static_cast<uint8_t>((chan_mask >> g_chan_offset) & 0x0FU);

    initial_levels_out = 0U;
    g_stream_bulk = stream_bulk;
    uint32_t sm_mask = 0U;
    const uint64_t now_us = time_us_64();

    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) == 0U) {
            continue;
        }
        const uint8_t gpio = slot_gpios[slot];
        auto &st = g_chans[slot];
        st.active = true;
        st.gpio = gpio;
        st.cpu_reads = 0U;
        st.dma_writes = 0U;
        st.dma_position = 0U;
        st.bulk.clear();
        st.bulk_dropped = 0U;
        st.last_flush_us = now_us;

        gpio_init(gpio);
        gpio_disable_pulls(gpio);
        gpio_set_dir(gpio, GPIO_IN);
        if (st.dma_ch < 0) {
            st.dma_ch = dma_claim_unused_channel(true);
        }

        const uint sm = slot;
        pio_sm_set_enabled(g_active_pio, sm, false);
        pio_sm_clear_fifos(g_active_pio, sm);
        pio_sm_restart(g_active_pio, sm);

        pio_sm_config cfg = capture_edge_program_get_default_config(g_active_prog_offset);
        sm_config_set_jmp_pin(&cfg, gpio);
        sm_config_set_in_shift(&cfg, false, false, 32);
        sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
        sm_config_set_clkdiv(&cfg, 1.0f);
        pio_sm_init(g_active_pio, sm, g_active_prog_offset, &cfg);

        pio_sm_exec(g_active_pio, sm, pio_encode_mov_not(pio_x, pio_null));

        g_active_pio->fdebug = (1U << (PIO_FDEBUG_RXSTALL_LSB + sm));

        dma_channel_config dcfg = dma_channel_get_default_config(static_cast<uint>(st.dma_ch));
        channel_config_set_transfer_data_size(&dcfg, DMA_SIZE_32);
        channel_config_set_read_increment(&dcfg, false);
        channel_config_set_write_increment(&dcfg, true);
        channel_config_set_ring(&dcfg, true, kRingBytesLog2);
        channel_config_set_dreq(&dcfg, pio_get_dreq(g_active_pio, sm, false));
        dma_channel_configure(static_cast<uint>(st.dma_ch),
                              &dcfg,
                              g_rings[slot].words,
                              &g_active_pio->rxf[sm],
                              dma_encode_transfer_count_with_self_trigger(kDmaTransferCount),
                              true);

        sm_mask |= (1U << sm);
    }

    g_active_mask = chan_mask;
    const uint32_t irq_state = save_and_disable_interrupts();
    g_started_us = time_us_64();
    pio_enable_sm_mask_in_sync(g_active_pio, sm_mask);
    restore_interrupts(irq_state);

    const absolute_time_t deadline = make_timeout_time_us(100U);
    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) == 0U) {
            continue;
        }
        auto &st = g_chans[slot];
        while (committedWords(st) == 0U) {
            if (time_reached(deadline)) {
                return false;
            }
        }
        __dmb();
        const volatile uint32_t *ring = g_rings[slot].words;
        const uint8_t level = CaptureReducer::rawWordLevel(ring[0]);
        const uint8_t logical_ch = static_cast<uint8_t>(g_chan_offset + slot);
        initial_levels_out |= static_cast<uint8_t>(level << logical_ch);
        st.reducer.reset(logical_ch, level);
        st.cpu_reads = 1U;
    }
    return true;
}

void finishPendingPush(uint sm)
{
    uint pc = pio_sm_get_pc(g_active_pio, sm) - g_active_prog_offset;
    uint push = 0U;
    if (pc >= capture_edge_offset_rise && pc <= capture_edge_offset_rise_push) {
        push = capture_edge_offset_rise_push;
    } else if (pc >= capture_edge_offset_fall && pc <= capture_edge_offset_fall_push) {
        push = capture_edge_offset_fall_push;
    } else {
        return;
    }
    // Complete only the already-detected edge. No more pin tests or X
    // decrements execute after the stop boundary.
    for (; pc <= push; ++pc) {
        pio_sm_exec_wait_blocking(g_active_pio, sm, capture_edge_program.instructions[pc]);
    }
}

void stopHardwareChannels(bool drain_fifo = false)
{
    const uint8_t slot_mask = static_cast<uint8_t>((g_active_mask >> g_chan_offset) & 0x0FU);
    if (slot_mask != 0U) {
        pio_set_sm_mask_enabled(g_active_pio, slot_mask, false);
    }
    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) == 0U) {
            continue;
        }
        auto &st = g_chans[slot];
        if (st.dma_ch >= 0) {
            if (drain_fifo) {
                const absolute_time_t deadline = make_timeout_time_us(50U);
                while (pio_sm_is_rx_fifo_full(g_active_pio, slot) && !time_reached(deadline)) {
                    tight_loop_contents();
                }
                finishPendingPush(slot);
                while (!pio_sm_is_rx_fifo_empty(g_active_pio, slot) && !time_reached(deadline)) {
                    tight_loop_contents();
                }
                if (!pio_sm_is_rx_fifo_empty(g_active_pio, slot)) {
                    st.reducer.addOverflow(1U);
                    ++st.bulk_dropped;
                }
            }
            const uint32_t dma_bit = 1U << st.dma_ch;
            hw_clear_bits(&dma_hw->ch[st.dma_ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
            if (drain_fifo) {
                // Allow the last DMA beat to retire and sample transfer_count before abort resets it.
                sleep_us(2);
                __dmb();
                committedWords(st);
            }
            dma_hw->abort = dma_bit;
            while ((dma_hw->abort & dma_bit) != 0U) {
                tight_loop_contents();
            }
            dma_hw->intr = dma_bit;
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

bool flushBulkStaging(ChannelState &st, uint8_t logical_ch, bool final_flush, BulkEdgeEmitFn emit_fn, void *emit_ctx)
{
    if (st.bulk.packet().count == 0U && !final_flush) {
        return true;
    }
    if (!emit_fn) {
        return false;
    }
    BulkEdgeStreamPacket pkt = st.bulk.packet();
    pkt.chan = logical_ch;
    pkt.flags = final_flush ? static_cast<uint8_t>(BulkEdgeFinalFlush) : uint8_t{0};
    pkt.dropped = st.bulk_dropped;
    if (!emit_fn(pkt, emit_ctx)) {
        return false;
    }
    st.bulk.clear();
    st.last_flush_us = time_us_64();
    return true;
}

void drainChannel(uint8_t slot,
                  uint32_t max_words,
                  bool stopped,
                  BulkEdgeEmitFn emit_fn,
                  void *emit_ctx,
                  DecodedEdge *edges_out,
                  size_t *edges_count,
                  size_t edges_cap)
{
    auto &st = g_chans[slot];
    if ((!st.active && !stopped) || st.dma_ch < 0) {
        return;
    }
    const uint8_t logical_ch = static_cast<uint8_t>(g_chan_offset + slot);
    const uint32_t stall_bit = 1U << (PIO_FDEBUG_RXSTALL_LSB + slot);
    if ((g_active_pio->fdebug & stall_bit) != 0U) {
        g_active_pio->fdebug = stall_bit;
        st.reducer.addOverflow(1U);
        st.bulk_dropped += 1U;
    }

    const auto dropOverrun = [&](uint32_t producer) {
        const uint32_t lost = captureRingLoss(producer, st.cpu_reads, kRingWords);
        if (lost != 0U) {
            st.reducer.addOverflow(lost);
            st.bulk_dropped += lost;
            st.cpu_reads += lost;
        }
    };

    const auto producerCount = [&]() {
        return stopped ? st.dma_writes : committedWords(st);
    };
    const uint32_t limit = producerCount();
    const volatile uint32_t *ring = g_rings[slot].words;
    while (max_words > 0U && st.cpu_reads < limit) {
        dropOverrun(producerCount());
        if (st.cpu_reads >= limit) {
            break;
        }
        const uint32_t begin = st.cpu_reads;
        const uint32_t count = std::min({limit - begin, max_words, kCopyWords});
        __dmb();
        for (uint32_t i = 0; i < count; ++i) {
            g_copy[i] = ring[(begin + i) & kRingMask];
        }
        __dmb();
        // The producer can lap us during the copy. Only consume words that
        // were still in the ring after their loads completed.
        dropOverrun(producerCount());
        for (; st.cpu_reads < begin + count; ++st.cpu_reads) {
            const DecodedEdge edge = st.reducer.feedPioWord(g_copy[st.cpu_reads - begin]);
            if (edges_out && edges_count && *edges_count < edges_cap) {
                edges_out[(*edges_count)++] = edge;
            }
            if (emit_fn && !st.bulk.append(edge)) {
                if (!flushBulkStaging(st, logical_ch, false, emit_fn, emit_ctx)) {
                    st.bulk_dropped += st.bulk.packet().count;
                    st.bulk.clear();
                }
                st.bulk.append(edge);
            }
        }
        max_words -= count;
    }

    if (emit_fn && !stopped && (time_us_64() - st.last_flush_us) >= kBulkFlushIntervalUs) {
        flushBulkStaging(st, logical_ch, false, emit_fn, emit_ctx);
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
    std::array<uint8_t, kMaxActiveCaptureChannels> slot_gpios{};
    const uint8_t offset = (req.chan_mask & 0xF0U) != 0U ? 4U : 0U;
    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        slot_gpios[slot] = captureChannelGpio(static_cast<uint8_t>(offset + slot));
    }
    uint8_t init_levels = 0U;
    g_self_qual_mode = false;
    if (!startHardwareChannels(req.chan_mask, slot_gpios.data(),
                               (req.flags & CaptureFlagStreamBulk) != 0U, init_levels)) {
        captureForceStop();
        rsp.status = Status::ErrBusy;
        return rsp;
    }
    pinGuard().setCaptureMask(req.chan_mask);

    rsp.status = Status::Ok;
    rsp.active_mask = g_active_mask;
    rsp.start_uptime_us = g_started_us;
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

    if (captureExpired()) {
        captureForceStop();
        rsp.status = Status::ErrBusy;
        return rsp;
    }
    const PIO active_pio = g_active_pio;
    const uint8_t offset = g_chan_offset;
    const uint8_t slot_mask = static_cast<uint8_t>((g_active_mask >> offset) & 0x0FU);
    const BulkEdgeEmitFn emit = g_stream_bulk ? emit_fn : nullptr;
    const uint32_t irq_state = save_and_disable_interrupts();
    pio_set_sm_mask_enabled(active_pio, slot_mask, false);
    rsp.stop_uptime_us = time_us_64();
    restore_interrupts(irq_state);
    stopHardwareChannels(true);
    pinGuard().setCaptureMask(0U);
    rsp.status = Status::Ok;

    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) == 0U) {
            continue;
        }
        const uint8_t logical_ch = static_cast<uint8_t>(offset + slot);
        drainChannel(slot, kRingWords, true, emit, emit_ctx, nullptr, nullptr, 0U);
        if (emit && !flushBulkStaging(g_chans[slot], logical_ch, true, emit, emit_ctx)) {
            rsp.status = Status::ErrBusy;
        }
        rsp.channels[rsp.count++] = g_chans[slot].reducer.snapshot(false);
    }
    return rsp;
}

CaptureReadResponse captureReadExecute(const CaptureReadRequest &req, BulkEdgeEmitFn emit_fn, void *emit_ctx)
{
    CaptureReadResponse rsp{};
    if (captureExpired()) {
        captureForceStop();
        rsp.status = Status::ErrBusy;
        return rsp;
    }
    if (g_self_qual_mode || g_active_mask == 0U || req.chan_mask == 0U ||
        (req.chan_mask & ~g_active_mask) != 0U || req.reset_summary > 1U) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }

    const uint8_t slot_mask = static_cast<uint8_t>((req.chan_mask >> g_chan_offset) & 0x0FU);
    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) == 0U) {
            continue;
        }
        drainChannel(slot, kRingWords, false, g_stream_bulk ? emit_fn : nullptr,
                     emit_ctx, nullptr, nullptr, 0U);
        rsp.channels[rsp.count++] = g_chans[slot].reducer.snapshot(req.reset_summary != 0U);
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
    if (captureExpired()) {
        captureForceStop();
        return;
    }
    const uint8_t slot_mask = static_cast<uint8_t>((g_active_mask >> g_chan_offset) & 0x0FU);
    for (uint8_t slot = 0; slot < kMaxActiveCaptureChannels; ++slot) {
        if ((slot_mask & (1U << slot)) != 0U) {
            drainChannel(slot, kCopyWords, false, g_stream_bulk ? emit_fn : nullptr,
                         emit_ctx, nullptr, nullptr, 0U);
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
    if (!pins || count == 0U || count > kMaxActiveCaptureChannels || g_active_mask != 0U) {
        return false;
    }
    std::array<uint8_t, kMaxActiveCaptureChannels> slot_gpios{};
    uint8_t mask = 0U;
    for (uint8_t i = 0; i < count; ++i) {
        slot_gpios[i] = pins[i];
        mask |= static_cast<uint8_t>(1U << i);
    }
    uint8_t init_levels = 0U;
    g_self_qual_mode = true;
    if (!startHardwareChannels(mask, slot_gpios.data(), false, init_levels)) {
        captureForceStop();
        return false;
    }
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
    if (chan_idx >= kMaxActiveCaptureChannels) {
        return ChannelSummary{};
    }
    return g_chans[chan_idx].reducer.summary();
}

uint32_t selfQualCaptureHighCount(uint8_t chan_idx)
{
    if (chan_idx >= kMaxActiveCaptureChannels) {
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
