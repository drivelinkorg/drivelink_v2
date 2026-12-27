#include "quad_hw.hpp"

#include "board_pins.hpp"
#include "gpio_hw.hpp"
#include "quad_out.pio.h"

#include "drivelink/fixture/quad_schedule.hpp"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/time.h"

#include <algorithm>
#include <array>

namespace drivelink::fixture::hw {
namespace {

constexpr uint kQuadSm = 0;
constexpr size_t kPingPongWords = 2048U;
constexpr uint32_t kContDmaTransfers = 0x0FFFFFFCU; // integral loops of the four-word ring
constexpr uint32_t kDmaCountMask = 0x0FFFFFFFU;
constexpr uint32_t kStallBit = 1U << (PIO_FDEBUG_TXSTALL_LSB + kQuadSm);

enum class Feed { Scheduled, Steady, Burst };

struct Buffer {
    std::array<uint32_t, kPingPongWords> data{};
    uint32_t count = 0U;
    bool last = false;
};

std::array<Buffer, 2> g_buffers{};
alignas(16) std::array<uint32_t, 4> g_cont_ring{};
std::array<uint32_t, 2U * kMaxGlitchCount> g_burst_words{};
bool g_prog_loaded = false;
uint g_prog_offset = 0;
int g_dma_ch[2] = {-1, -1};

// The DMA handler and command loop share the feed state on core 0. Main
// accesses it with interrupts masked once the SM and DMA are running.
Feed g_feed = Feed::Scheduled;
bool g_active = false;
bool g_self_qual_mode = false;
bool g_finished = false;
uint8_t g_pin_base = pins::kQuadA;
int g_running_slot = 0;
uint64_t g_completed_words = 0U;
uint32_t g_steady_position = 0U;
uint32_t g_glitch_every_n = 0U;
uint32_t g_tx_underruns = 0U;
uint64_t g_reported_edges = 0U;
uint32_t g_reported_glitches = 0U;
QuadStepGenerator g_gen{};

void disablePadOutputs(uint8_t base)
{
    gpio_set_oeover(base, GPIO_OVERRIDE_LOW);
    gpio_set_oeover(base + 1U, GPIO_OVERRIDE_LOW);
}

void releasePinsHiZ(uint8_t base)
{
    disablePadOutputs(base);
    // codeql[cpp/comparison-with-wider-type] a GPIO number, far below 255
    for (uint8_t pin = base; pin < base + 2U; ++pin) {
        gpio_init(pin);
        gpio_disable_pulls(pin);
        gpio_set_dir(pin, GPIO_IN);
    }
}

uint32_t remaining(int slot)
{
    return dma_hw->ch[g_dma_ch[slot]].transfer_count & kDmaCountMask;
}

void fillBuffer(int slot)
{
    auto &buffer = g_buffers[slot];
    buffer.count = static_cast<uint32_t>(g_gen.fill(buffer.data.data(), buffer.data.size()));
    buffer.last = g_gen.isDone();
}

void configureDma(int slot, const uint32_t *words, uint32_t count, bool ring)
{
    const uint ch = static_cast<uint>(g_dma_ch[slot]);
    dma_channel_config cfg = dma_channel_get_default_config(ch);
    channel_config_set_transfer_data_size(&cfg, DMA_SIZE_32);
    channel_config_set_read_increment(&cfg, true);
    channel_config_set_write_increment(&cfg, false);
    channel_config_set_dreq(&cfg, pio_get_dreq(pio1, kQuadSm, true));
    if (ring) {
        channel_config_set_ring(&cfg, false, 4);
    }
    // Hardware chaining is disabled. Only the IRQ handler may
    // trigger a fully configured successor, so a late ISR cannot replay a
    // channel with a read address left at the end of its old buffer.
    dma_channel_configure(ch, &cfg, &pio1->txf[kQuadSm], words, count, false);
}

void armBuffer(int slot)
{
    const auto &buffer = g_buffers[slot];
    if (buffer.count != 0U) {
        configureDma(slot, buffer.data.data(), buffer.count, false);
        dma_channel_set_irq0_enabled(static_cast<uint>(g_dma_ch[slot]), !buffer.last);
    }
}

void checkTxStall()
{
    if (!g_active || g_finished || (pio1->fdebug & kStallBit) == 0U) {
        return;
    }
    pio1->fdebug = kStallBit;
    const bool terminal = (g_feed == Feed::Burst ||
                          (g_feed == Feed::Scheduled && g_buffers[g_running_slot].last)) &&
                          remaining(g_running_slot) == 0U;
    if (!terminal) {
        ++g_tx_underruns;
        disablePadOutputs(g_pin_base);
    }
    pio_sm_set_enabled(pio1, kQuadSm, false);
    g_finished = true;
}

void __not_in_flash_func(quadDmaIrqHandler)()
{
    const uint32_t owned = (1U << g_dma_ch[0]) | (1U << g_dma_ch[1]);
    const uint32_t pending = dma_hw->ints0 & owned;
    dma_hw->ints0 = pending;
    if (!g_active || g_finished || g_feed != Feed::Scheduled ||
        (pending & (1U << g_dma_ch[g_running_slot])) == 0U) {
        return;
    }

    // Check the old block before starting its successor. A TXSTALL here
    // cannot be the normal terminal stall, even if the next block is last.
    checkTxStall();
    if (g_finished) {
        return;
    }

    const int completed = g_running_slot;
    const int next = 1 - completed;
    if (g_buffers[next].count == 0U) {
        ++g_tx_underruns;
        disablePadOutputs(g_pin_base);
        pio_sm_set_enabled(pio1, kQuadSm, false);
        g_finished = true;
        return;
    }
    g_completed_words += g_buffers[completed].count;
    g_running_slot = next;
    dma_channel_start(static_cast<uint>(g_dma_ch[next]));
    if ((pio1->fdebug & kStallBit) != 0U) {
        pio1->fdebug = kStallBit;
        ++g_tx_underruns;
        disablePadOutputs(g_pin_base);
        pio_sm_set_enabled(pio1, kQuadSm, false);
        g_finished = true;
        return;
    }

    if (!g_buffers[next].last) {
        fillBuffer(completed);
        armBuffer(completed);
    }
}

void ensureProgramAndDma()
{
    if (!g_prog_loaded) {
        g_prog_offset = pio_add_program(pio1, &quad_out_program);
        g_dma_ch[0] = dma_claim_unused_channel(true);
        g_dma_ch[1] = dma_claim_unused_channel(true);
        irq_add_shared_handler(DMA_IRQ_0, quadDmaIrqHandler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
        irq_set_enabled(DMA_IRQ_0, true);
        g_prog_loaded = true;
    }
}

uint64_t pushedWords()
{
    const uint32_t rem = remaining(g_running_slot);
    if (g_feed == Feed::Steady) {
        const uint32_t position = rem == 0U ? 0U : kContDmaTransfers - rem;
        const uint32_t previous = g_steady_position;
        g_completed_words += position >= previous ? position - previous : kContDmaTransfers - previous + position;
        g_steady_position = position;
        return g_completed_words;
    }
    return g_completed_words + g_buffers[g_running_slot].count - rem;
}

uint64_t executedWords(bool frozen)
{
    const uint64_t pushed = pushedWords();
    uint32_t osr_pending = 1U;
    if (frozen) {
        const uint pc = pio_sm_get_pc(pio1, kQuadSm);
        // At OUT X the OSR holds the balance of a word whose pin update
        // already executed. Otherwise a nonempty OSR is a lookahead word.
        if (pc == g_prog_offset + 1U) {
            osr_pending = 0U;
        } else {
            const uint probe_pc = pc == g_prog_offset ? g_prog_offset + 1U : g_prog_offset;
            const uint jump = pio_encode_jmp_not_osre(probe_pc);
            pio_sm_exec_wait_blocking(pio1, kQuadSm, jump);
            pio_sm_exec_wait_blocking(pio1, kQuadSm, jump);
            osr_pending = pio_sm_get_pc(pio1, kQuadSm) == probe_pc ? 1U : 0U;
        }
    } else if (g_finished && g_tx_underruns == 0U) {
        osr_pending = 0U;
    }
    const uint32_t queued = pio_sm_get_tx_fifo_level(pio1, kQuadSm) + osr_pending;
    return pushed > queued ? pushed - queued : 0U;
}

void updateCounts(bool frozen)
{
    // While live, sampling the DMA count before FIFO occupancy gives a
    // lower bound. Stop reconciles the final OSR slot with both halted.
    const uint64_t words = executedWords(frozen);
    if (g_feed == Feed::Burst) {
        g_reported_glitches = static_cast<uint32_t>(words / 2U);
    } else if (g_glitch_every_n != 0U) {
        const uint64_t group = static_cast<uint64_t>(g_glitch_every_n) + 2U;
        g_reported_glitches = std::max(g_reported_glitches, static_cast<uint32_t>(words / group));
        const uint64_t edges = (words / group) * g_glitch_every_n +
                               std::min(words % group, static_cast<uint64_t>(g_glitch_every_n));
        g_reported_edges = std::max(g_reported_edges, edges);
    } else {
        g_reported_edges = std::max(g_reported_edges, words);
    }
}

void stopHardware()
{
    const uint32_t irq_state = save_and_disable_interrupts();
    if (g_active) {
        pio_sm_set_enabled(pio1, kQuadSm, false);
        disablePadOutputs(g_pin_base);
        uint32_t mask = 0U;
        for (const int channel : g_dma_ch) {
            const uint ch = static_cast<uint>(channel);
            dma_channel_set_irq0_enabled(ch, false);
            hw_clear_bits(&dma_hw->ch[ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
            mask |= 1U << ch;
        }
        // Sample TX stall and DMA transfer_count before abort resets it.
        checkTxStall();
        updateCounts(true);
        dma_hw->abort = mask;
        while ((dma_hw->abort & mask) != 0U) {
            tight_loop_contents();
        }
        dma_hw->intr = mask;
        g_active = false;
        pio_sm_clear_fifos(pio1, kQuadSm);
        pio_sm_set_consecutive_pindirs(pio1, kQuadSm, g_pin_base, 2U, false);
        releasePinsHiZ(g_pin_base);
    }
    g_self_qual_mode = false;
    restore_interrupts(irq_state);
}

bool startHardware(uint8_t base, Feed feed, bool self_qual)
{
    ensureProgramAndDma();
    g_feed = feed;
    g_pin_base = base;
    g_self_qual_mode = self_qual;
    g_finished = false;
    g_running_slot = 0;
    g_completed_words = 0U;
    g_steady_position = 0U;
    g_tx_underruns = 0U;
    g_reported_edges = 0U;
    g_reported_glitches = 0U;

    disablePadOutputs(base);
    pio_sm_config cfg = quad_out_program_get_default_config(g_prog_offset);
    sm_config_set_out_pins(&cfg, base, 2U);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&cfg, 1.0f);
    pio_sm_init(pio1, kQuadSm, g_prog_offset, &cfg);
    pio_sm_set_pins_with_mask(pio1, kQuadSm, 0U, 0x03U << base);
    pio_sm_set_consecutive_pindirs(pio1, kQuadSm, base, 2U, true);
    // codeql[cpp/comparison-with-wider-type] a GPIO number, far below 255
    for (uint8_t pin = base; pin < base + 2U; ++pin) {
        pio_gpio_init(pio1, pin);
        // gpio_set_function resets overrides. The PIO latch is already 00.
        gpio_disable_pulls(pin);
    }

    if (feed == Feed::Steady) {
        g_gen.fillContinuousRing(g_cont_ring);
        configureDma(0, g_cont_ring.data(), dma_encode_transfer_count_with_self_trigger(kContDmaTransfers), true);
    } else if (feed == Feed::Burst) {
        auto &buffer = g_buffers[0];
        buffer.count = static_cast<uint32_t>(g_gen.fill(g_burst_words.data(), g_burst_words.size()));
        configureDma(0, g_burst_words.data(), buffer.count, false);
    } else {
        fillBuffer(0);
        armBuffer(0);
        if (!g_buffers[0].last) {
            fillBuffer(1);
            armBuffer(1);
        }
    }

    g_active = true;
    dma_channel_start(static_cast<uint>(g_dma_ch[0]));
    const absolute_time_t deadline = make_timeout_time_us(100U);
    while (pio_sm_is_tx_fifo_empty(pio1, kQuadSm)) {
        if (time_reached(deadline)) {
            stopHardware();
            return false;
        }
    }
    pio1->fdebug = kStallBit;
    pio_sm_set_enabled(pio1, kQuadSm, true);
    return true;
}

bool startQuadHardware(uint8_t base, uint32_t sys_clk_hz, const QuadStartRequest &req, bool self_qual)
{
    if (!g_gen.configure(sys_clk_hz, req)) {
        return false;
    }
    g_glitch_every_n = req.glitch_every_n;
    return startHardware(base, g_gen.isContinuousSteady() ? Feed::Steady : Feed::Scheduled, self_qual);
}

uint8_t quadBasePin(uint8_t target_id)
{
    if (target_id == static_cast<uint8_t>(TargetId::MainS3)) {
        return pins::kQuadA;
    }
    if (target_id == static_cast<uint8_t>(TargetId::H723)) {
        return pins::kH723QuadA;
    }
    return 0xFFU;
}

/// Run `start` with the target's first pin when the guard allows it, and take the pair.
/// @return Ok, or why nothing was started.
template <class Start>
Status startOnTarget(uint8_t target_id, Start start)
{
    const Status allowed = pinGuard().checkQuadStart(target_id);
    if (allowed != Status::Ok) {
        return allowed;
    }
    const uint8_t base = quadBasePin(target_id);
    if (base == 0xFFU || !start(base)) {
        return Status::ErrBadArg;
    }
    pinGuard().setQuadActive(true, target_id);
    return Status::Ok;
}

} // namespace

void quadInit()
{
    releasePinsHiZ(pins::kQuadA);
    releasePinsHiZ(pins::kH723QuadA);
}

void quadPoll()
{
    const uint32_t irq_state = save_and_disable_interrupts();
    if (g_active) {
        checkTxStall();
        if (g_feed == Feed::Steady) {
            pushedWords(); // account for the DMA counter before another reload
        }
    }
    restore_interrupts(irq_state);
}

QuadStartResponse quadStartExecute(uint32_t sys_clk_hz, const QuadStartRequest &req)
{
    QuadStartResponse rsp{};
    rsp.status = startOnTarget(
        req.target_id, [&](uint8_t base) { return startQuadHardware(base, sys_clk_hz, req, false); });
    if (rsp.status != Status::Ok) {
        return rsp;
    }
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
    stopHardware();
    pinGuard().setQuadActive(false);
    rsp.edges_emitted = g_reported_edges;
    rsp.glitches_emitted = g_reported_glitches;
    rsp.tx_underrun_count = g_tx_underruns;
    return rsp;
}

QuadStatusResponse quadStatusExecute()
{
    QuadStatusResponse rsp{};
    const uint32_t irq_state = save_and_disable_interrupts();
    if (g_active && !g_self_qual_mode) {
        checkTxStall();
        updateCounts(false);
        rsp.active = g_finished ? 0U : 1U;
        rsp.edges_emitted = g_reported_edges;
        rsp.glitches_emitted = g_reported_glitches;
        rsp.tx_underrun_count = g_tx_underruns;
    }
    restore_interrupts(irq_state);
    return rsp;
}

QuadGlitchResponse quadGlitchExecute(uint32_t sys_clk_hz, const QuadGlitchRequest &req, bool (*poll_fn)())
{
    QuadGlitchResponse rsp{};
    rsp.status = startOnTarget(req.target_id, [&](uint8_t base) {
        return g_gen.configureGlitchBurst(sys_clk_hz, req) && startHardware(base, Feed::Burst, false);
    });
    if (rsp.status != Status::Ok) {
        return rsp;
    }
    const uint64_t expected_us = static_cast<uint64_t>(req.count) * (req.width_ns + req.gap_ns) / 1000U;
    const absolute_time_t deadline = make_timeout_time_us(expected_us + 500'000U);
    while (true) {
        if (!poll_fn() || time_reached(deadline)) {
            quadForceStop();
            rsp.status = Status::ErrBusy;
            return rsp;
        }
        quadPoll();
        // Standalone bursts use one DMA transfer and have no DMA IRQ.
        if (g_finished) {
            break;
        }
    }

    stopHardware();
    pinGuard().setQuadActive(false);
    rsp.actual_width_ns = g_gen.timing().actual_glitch_ns;
    rsp.emitted = static_cast<uint16_t>(g_reported_glitches);
    rsp.tx_underrun_count = g_tx_underruns;
    return rsp;
}

void quadForceStop()
{
    stopHardware();
    pinGuard().setQuadActive(false);
}

bool selfQualQuadStart(uint32_t sys_clk_hz, uint32_t edge_hz, int8_t dir)
{
    const QuadStartRequest req{edge_hz, dir, 0U, 0U, 0U, 0U};
    return startQuadHardware(pins::kLoopTx0, sys_clk_hz, req, true);
}

uint32_t selfQualQuadUnderruns()
{
    quadPoll();
    return g_tx_underruns;
}

void selfQualQuadStop()
{
    stopHardware();
}

} // namespace drivelink::fixture::hw
