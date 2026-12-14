#include "quad_hw.hpp"

#include "board_pins.hpp"
#include "gpio_hw.hpp"
#include "quad_out.pio.h"

#include "drivelink/fixture/quad_schedule.hpp"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "pico/time.h"

#include <array>

namespace drivelink::fixture::hw {
namespace {

constexpr uint kQuadSm = 0;
constexpr size_t kPingPongWords = 2048U;
constexpr uint32_t kContDmaTransfers = 0x0FFFFFFFU;

alignas(16) std::array<uint32_t, 4> g_cont_ring{};
std::array<std::array<uint32_t, kPingPongWords>, 2> g_ping_buf{};

bool g_prog_loaded = false;
uint g_prog_offset = 0;
int g_dma_ch[2] = {-1, -1};
bool g_irq_installed = false;

bool g_active = false;
bool g_continuous = false;
bool g_self_qual_mode = false;
uint8_t g_pin_base = pins::kQuadA;
bool g_park_queued = false;
bool g_finite_completed = false;
uint32_t g_finite_target_edges = 0;
uint32_t g_tx_underruns = 0;
QuadStepGenerator g_gen{};

void releasePinsHiZ(uint8_t pin_base)
{
    for (uint8_t p = pin_base; p < pin_base + 2U; ++p) {
        gpio_init(p);
        gpio_disable_pulls(p);
        gpio_set_dir(p, GPIO_IN);
    }
}

void ensureProgramAndDma()
{
    if (!g_prog_loaded) {
        g_prog_offset = pio_add_program(pio1, &quad_out_program);
        g_prog_loaded = true;
    }
    for (int i = 0; i < 2; ++i) {
        if (g_dma_ch[i] < 0) {
            g_dma_ch[i] = dma_claim_unused_channel(true);
        }
    }
}

size_t fillPingBuffer(int idx, bool &parked_here)
{
    parked_here = false;
    auto &buf = g_ping_buf[static_cast<size_t>(idx)];
    // Leave 1 slot for trailing park word when generator finishes inside this buffer.
    size_t n = g_gen.fill(buf.data(), buf.size() - 1U);
    if (g_gen.isDone() && !g_park_queued && n > 0U) {
        const uint8_t final_ab = static_cast<uint8_t>(buf[n - 1U] & 0x03U);
        buf[n++] = encodeQuadWord(final_ab, 0x3FFFFFFFU);
        g_park_queued = true;
        parked_here = true;
    }
    return n;
}

void configurePingDma(int idx, size_t words, bool chain_other)
{
    const uint ch = static_cast<uint>(g_dma_ch[idx]);
    const uint other = static_cast<uint>(g_dma_ch[1 - idx]);
    dma_channel_config cfg = dma_channel_get_default_config(ch);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_32);
    channel_config_set_read_increment(&cfg, true);
    channel_config_set_write_increment(&cfg, false);
    channel_config_set_dreq(&cfg, pio_get_dreq(pio1, kQuadSm, true));
    if (chain_other) {
        channel_config_set_chain_to(&cfg, other);
    }
    dma_channel_configure(ch,
                          &cfg,
                          &pio1->txf[kQuadSm],
                          g_ping_buf[static_cast<size_t>(idx)].data(),
                          static_cast<uint32_t>(words),
                          false);
}

void __not_in_flash_func(quadDmaIrqHandler)()
{
    for (int idx = 0; idx < 2; ++idx) {
        const uint ch = static_cast<uint>(g_dma_ch[idx]);
        const uint32_t bit = 1U << ch;
        if ((dma_hw->ints0 & bit) != 0U) {
            dma_hw->ints0 = bit;
            if (!g_active || g_continuous || g_park_queued) {
                continue;
            }
            bool parked = false;
            const size_t n = fillPingBuffer(idx, parked);
            if (n > 0U) {
                configurePingDma(idx, n, !parked && !g_gen.isDone());
            }
        }
    }
}

void ensureIrqInstalled()
{
    if (!g_irq_installed) {
        irq_add_shared_handler(DMA_IRQ_0, quadDmaIrqHandler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
        irq_set_enabled(DMA_IRQ_0, true);
        g_irq_installed = true;
    }
}

void checkTxStall()
{
    if (!g_active) {
        return;
    }
    const uint32_t stall_bit = 1U << (PIO_FDEBUG_TXSTALL_LSB + kQuadSm);
    if ((pio1->fdebug & stall_bit) != 0U) {
        pio1->fdebug = stall_bit;
        if (!g_finite_completed) {
            ++g_tx_underruns;
        }
    }
}

void stopHardware(bool release_pins)
{
    for (int i = 0; i < 2; ++i) {
        if (g_dma_ch[i] >= 0) {
            dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[i]), false);
            dma_channel_abort(static_cast<uint>(g_dma_ch[i]));
        }
    }
    pio_sm_set_enabled(pio1, kQuadSm, false);
    pio_sm_clear_fifos(pio1, kQuadSm);
    if (release_pins) {
        releasePinsHiZ(g_pin_base);
    }
    g_active = false;
    g_continuous = false;
    g_self_qual_mode = false;
    g_park_queued = false;
    g_finite_completed = false;
}

bool startQuadHardware(uint8_t pin_base, uint32_t sys_clk_hz, const QuadStartRequest &req, bool self_qual)
{
    if (!g_gen.configure(sys_clk_hz, req)) {
        return false;
    }
    ensureProgramAndDma();
    ensureIrqInstalled();

    g_pin_base = pin_base;
    g_self_qual_mode = self_qual;
    g_continuous = g_gen.isContinuousSteady();
    g_park_queued = false;
    g_finite_completed = false;
    g_finite_target_edges = req.edge_count;
    g_tx_underruns = 0U;

    pio_sm_set_enabled(pio1, kQuadSm, false);
    pio_sm_clear_fifos(pio1, kQuadSm);
    pio_sm_restart(pio1, kQuadSm);

    for (uint8_t p = pin_base; p < pin_base + 2U; ++p) {
        pio_gpio_init(pio1, p);
    }
    pio_sm_set_pins_with_mask(pio1, kQuadSm, 0U, 0x03U << pin_base);
    pio_sm_set_consecutive_pindirs(pio1, kQuadSm, pin_base, 2U, true);

    pio_sm_config cfg = quad_out_program_get_default_config(g_prog_offset);
    sm_config_set_out_pins(&cfg, pin_base, 2U);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&cfg, 1.0f);
    pio_sm_init(pio1, kQuadSm, g_prog_offset, &cfg);

    if (g_continuous) {
        g_gen.fillContinuousRing(g_cont_ring);
        const uint ch = static_cast<uint>(g_dma_ch[0]);
        dma_channel_set_irq0_enabled(ch, false);
        dma_channel_config dcfg = dma_channel_get_default_config(ch);
        channel_config_set_transfer_data_size(&dcfg, DMA_SIZE_32);
        channel_config_set_read_increment(&dcfg, true);
        channel_config_set_write_increment(&dcfg, false);
        channel_config_set_ring(&dcfg, false, 4); // 16 bytes = 4 words
        channel_config_set_dreq(&dcfg, pio_get_dreq(pio1, kQuadSm, true));
        dma_channel_configure(ch,
                              &dcfg,
                              &pio1->txf[kQuadSm],
                              g_cont_ring.data(),
                              kContDmaTransfers,
                              true);
    } else {
        bool parked0 = false;
        const size_t n0 = fillPingBuffer(0, parked0);
        if (n0 == 0U) {
            releasePinsHiZ(pin_base);
            return false;
        }
        bool has_b = false;
        bool parked1 = false;
        size_t n1 = 0U;
        if (!parked0 && !g_gen.isDone()) {
            n1 = fillPingBuffer(1, parked1);
            has_b = (n1 > 0U);
        }
        configurePingDma(0, n0, has_b);
        if (has_b) {
            configurePingDma(1, n1, !parked1 && !g_gen.isDone());
            dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[0]), true);
            dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[1]), true);
        } else {
            dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[0]), false);
            dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[1]), false);
        }
        dma_channel_start(static_cast<uint>(g_dma_ch[0]));
    }

    // Wait briefly for DMA to prime the TX FIFO before clearing sticky TXSTALL.
    while (pio_sm_is_tx_fifo_empty(pio1, kQuadSm)) {
        tight_loop_contents();
    }
    pio1->fdebug = (1U << (PIO_FDEBUG_TXSTALL_LSB + kQuadSm));
    g_active = true;
    pio_sm_set_enabled(pio1, kQuadSm, true);
    return true;
}

uint64_t currentEdgesEmitted()
{
    if (!g_active) {
        return 0ULL;
    }
    if (g_continuous) {
        const uint32_t rem = dma_hw->ch[g_dma_ch[0]].transfer_count;
        const uint32_t pushed = (rem <= kContDmaTransfers) ? (kContDmaTransfers - rem) : 0U;
        const uint32_t in_fifo = pio_sm_get_tx_fifo_level(pio1, kQuadSm);
        return (pushed >= in_fifo) ? static_cast<uint64_t>(pushed - in_fifo) : 0ULL;
    }
    if (g_finite_completed) {
        return g_finite_target_edges;
    }
    const uint64_t sched = g_gen.edgesScheduled();
    const uint32_t in_fifo = pio_sm_get_tx_fifo_level(pio1, kQuadSm);
    return (sched > in_fifo) ? (sched - in_fifo) : 0ULL;
}

} // namespace

void quadInit()
{
    g_active = false;
    g_continuous = false;
    g_self_qual_mode = false;
    releasePinsHiZ(pins::kQuadA);
}

void quadPoll()
{
    if (!g_active) {
        return;
    }
    checkTxStall();
    if (!g_continuous && g_park_queued && !g_finite_completed) {
        const bool busy0 = dma_channel_is_busy(static_cast<uint>(g_dma_ch[0]));
        const bool busy1 = dma_channel_is_busy(static_cast<uint>(g_dma_ch[1]));
        if (!busy0 && !busy1 && pio_sm_is_tx_fifo_empty(pio1, kQuadSm)) {
            g_finite_completed = true;
        }
    }
    if (g_continuous) {
        const uint ch = static_cast<uint>(g_dma_ch[0]);
        if (dma_hw->ch[ch].transfer_count < 0x01000000U) {
            // Re-arm transfer count cleanly if a continuous run approaches 268M edges.
            dma_channel_set_trans_count(ch, kContDmaTransfers, true);
        }
    }
}

QuadStartResponse quadStartExecute(uint32_t sys_clk_hz, const QuadStartRequest &req)
{
    QuadStartResponse rsp{};
    const Status st = pinGuard().checkQuadStart();
    if (st != Status::Ok) {
        rsp.status = st;
        return rsp;
    }
    if (!startQuadHardware(pins::kQuadA, sys_clk_hz, req, false)) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }
    pinGuard().setQuadActive(true);
    rsp.status = Status::Ok;
    rsp.actual_edge_hz = g_gen.timing().actual_edge_hz;
    rsp.actual_glitch_ns = g_gen.timing().actual_glitch_ns;
    rsp.start_uptime_us = time_us_64();
    return rsp;
}

QuadStopResponse quadStopExecute()
{
    QuadStopResponse rsp{};
    if (!g_active || g_self_qual_mode) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }
    quadPoll();
    rsp.edges_emitted = currentEdgesEmitted();
    rsp.glitches_emitted = g_gen.glitchesScheduled();
    rsp.tx_underrun_count = g_tx_underruns;

    stopHardware(true);
    pinGuard().setQuadActive(false);
    rsp.status = Status::Ok;
    return rsp;
}

QuadStatusResponse quadStatusExecute()
{
    QuadStatusResponse rsp{};
    rsp.status = Status::Ok;
    if (!g_active || g_self_qual_mode) {
        rsp.active = 0U;
        return rsp;
    }
    quadPoll();
    rsp.active = (!g_continuous && g_finite_completed) ? 0U : 1U;
    rsp.edges_emitted = currentEdgesEmitted();
    rsp.glitches_emitted = g_gen.glitchesScheduled();
    rsp.tx_underrun_count = g_tx_underruns;
    return rsp;
}

QuadGlitchResponse quadGlitchExecute(uint32_t sys_clk_hz, const QuadGlitchRequest &req, void (*poll_fn)())
{
    QuadGlitchResponse rsp{};
    const Status st = pinGuard().checkQuadStart();
    if (st != Status::Ok) {
        rsp.status = st;
        return rsp;
    }
    const GlitchBurstTiming timing = computeGlitchBurstTiming(sys_clk_hz, req);
    if (!timing.valid) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }

    ensureProgramAndDma();
    g_pin_base = pins::kQuadA;
    g_self_qual_mode = false;
    g_continuous = false;
    g_park_queued = false;
    g_finite_completed = false;
    g_tx_underruns = 0U;

    pio_sm_set_enabled(pio1, kQuadSm, false);
    pio_sm_clear_fifos(pio1, kQuadSm);
    pio_sm_restart(pio1, kQuadSm);

    for (uint8_t p = pins::kQuadA; p < pins::kQuadA + 2U; ++p) {
        pio_gpio_init(pio1, p);
    }
    pio_sm_set_pins_with_mask(pio1, kQuadSm, 0U, 0x03U << pins::kQuadA);
    pio_sm_set_consecutive_pindirs(pio1, kQuadSm, pins::kQuadA, 2U, true);

    pio_sm_config cfg = quad_out_program_get_default_config(g_prog_offset);
    sm_config_set_out_pins(&cfg, pins::kQuadA, 2U);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&cfg, 1.0f);
    pio_sm_init(pio1, kQuadSm, g_prog_offset, &cfg);

    pio_sm_put_blocking(pio1, kQuadSm, encodeQuadWord(0U, 300U));
    pio1->fdebug = (1U << (PIO_FDEBUG_TXSTALL_LSB + kQuadSm));
    pio_sm_set_enabled(pio1, kQuadSm, true);

    const uint32_t stall_bit = 1U << (PIO_FDEBUG_TXSTALL_LSB + kQuadSm);
    const uint32_t pulse_word = encodeQuadWord(req.chan_mask & 0x03U, timing.pulse_cycles);
    const uint32_t gap_word = encodeQuadWord(0x00U, timing.gap_cycles);
    for (uint16_t i = 0; i < req.count; ++i) {
        while (pio_sm_is_tx_fifo_full(pio1, kQuadSm)) {
            if (poll_fn) {
                poll_fn();
            }
        }
        if ((pio1->fdebug & stall_bit) != 0U) {
            pio1->fdebug = stall_bit;
            ++g_tx_underruns;
        }
        pio_sm_put(pio1, kQuadSm, pulse_word);
        while (pio_sm_is_tx_fifo_full(pio1, kQuadSm)) {
            if (poll_fn) {
                poll_fn();
            }
        }
        pio_sm_put(pio1, kQuadSm, gap_word);
    }
    // Park cleanly in 00 before disabling.
    while (pio_sm_is_tx_fifo_full(pio1, kQuadSm)) {
        if (poll_fn) {
            poll_fn();
        }
    }
    pio_sm_put(pio1, kQuadSm, encodeQuadWord(0x00U, 0x3FFFFFFFU));
    while (!pio_sm_is_tx_fifo_empty(pio1, kQuadSm)) {
        if (poll_fn) {
            poll_fn();
        }
    }
    if ((pio1->fdebug & stall_bit) != 0U) {
        pio1->fdebug = stall_bit;
        ++g_tx_underruns;
    }

    stopHardware(true);
    rsp.status = Status::Ok;
    rsp.actual_width_ns = timing.actual_width_ns;
    rsp.emitted = req.count;
    rsp.tx_underrun_count = g_tx_underruns;
    return rsp;
}

void quadForceStop()
{
    stopHardware(true);
    pinGuard().setQuadActive(false);
}

bool selfQualQuadStart(uint32_t sys_clk_hz, uint32_t edge_hz, int8_t dir)
{
    QuadStartRequest req{edge_hz, dir, 0U, 0U, 0U, 0U};
    return startQuadHardware(pins::kLoopTx0, sys_clk_hz, req, true);
}

uint32_t selfQualQuadUnderruns()
{
    checkTxStall();
    return g_tx_underruns;
}

void selfQualQuadStop()
{
    stopHardware(true);
}

} // namespace drivelink::fixture::hw
