#include "self_qual_hw.hpp"

#include "board_pins.hpp"
#include "capture_hw.hpp"
#include "quad_hw.hpp"

#include "drivelink/fixture/self_qual.hpp"

#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "pico/time.h"

#include <array>
#include <cstdint>

namespace drivelink::fixture::hw {
namespace {

bool g_running = false;
std::array<DecodedEdge, 128> g_edges_a{};
std::array<DecodedEdge, 128> g_edges_b{};

void releaseLoopPinsImpl()
{
    for (uint8_t pin : {pins::kLoopTx0, pins::kLoopTx1, pins::kLoopRx0, pins::kLoopRx1}) {
        gpio_init(pin);
        gpio_disable_pulls(pin);
        gpio_set_dir(pin, GPIO_IN);
    }
}

class HwLoopPinOps final : public LoopPinOps {
public:
    void disablePwm() override
    {
        const uint slice = pwm_gpio_to_slice_num(pins::kLoopTx0);
        pwm_set_enabled(slice, false);
    }

    void releaseLoopPins() override
    {
        releaseLoopPinsImpl();
    }

    bool isPwmSliceEnabled() const override
    {
        const uint slice = pwm_gpio_to_slice_num(pins::kLoopTx0);
        return (pwm_hw->slice[slice].csr & PWM_CH0_CSR_EN_BITS) != 0U;
    }

    bool isGp0SioInput() const override
    {
        return gpio_get_function(pins::kLoopTx0) == GPIO_FUNC_SIO &&
               !gpio_get_dir(pins::kLoopTx0);
    }

    bool isLoopRxQuiescent() const override
    {
        const bool initial = gpio_get(pins::kLoopRx0);
        const absolute_time_t end = make_timeout_time_us(200);
        while (!time_reached(end)) {
            if (gpio_get(pins::kLoopRx0) != initial) {
                return false;
            }
        }
        return true;
    }
};

struct PwmSpec {
    uint32_t target_hz;
    uint32_t target_duty_ppm;
    float clkdiv;
    uint16_t wrap;
    uint16_t level;
    uint32_t target_cycles;
    uint32_t timeout_ms;
    uint32_t max_high_err_ticks;
};

// Nominal 150 MHz sys_clk configs for 1 kHz (50%), 20 kHz (25%), 100 kHz (75%), and 50 Hz (1500 us).
constexpr std::array<PwmSpec, 4> kPwmSpecs = {{
    {1000U, 500000U, 3.0f, 49999U, 25000U, 8U, 50U, 0U},
    {20000U, 250000U, 1.0f, 7499U, 1875U, 24U, 30U, 0U},
    {100000U, 750000U, 1.0f, 1499U, 1125U, 48U, 30U, 0U},
    {50U, 75000U, 50.0f, 59999U, 4500U, 4U, 140U, 15U},
}};

PwmQualResult measureSinglePwm(uint32_t capture_tick_hz, const PwmSpec &spec, bool (*poll_fn)())
{
    releaseLoopPinsImpl();
    gpio_init(pins::kLoopTx0);
    gpio_put(pins::kLoopTx0, false);
    gpio_set_dir(pins::kLoopTx0, GPIO_OUT);
    sleep_us(5);

    SelfQualCaptureSession cap{};
    if (!selfQualCaptureStart(&pins::kLoopRx0, 1U, cap)) {
        releaseLoopPinsImpl();
        return evaluatePwmCheck(capture_tick_hz, spec.target_hz, spec.target_duty_ppm, 0, 0, 0, spec.max_high_err_ticks);
    }

    const uint slice = pwm_gpio_to_slice_num(pins::kLoopTx0);
    const uint chan = pwm_gpio_to_channel(pins::kLoopTx0);
    gpio_set_function(pins::kLoopTx0, GPIO_FUNC_PWM);
    pwm_config pcfg = pwm_get_default_config();
    pwm_config_set_clkdiv(&pcfg, spec.clkdiv);
    pwm_config_set_wrap(&pcfg, spec.wrap);
    pwm_init(slice, &pcfg, false);
    pwm_set_chan_level(slice, chan, spec.level);
    pwm_set_enabled(slice, true);

    size_t dummy = 0U;
    const absolute_time_t deadline = make_timeout_time_ms(spec.timeout_ms);
    while (!time_reached(deadline) && poll_fn()) {
        selfQualCaptureDrain(cap, 0U, nullptr, dummy, 0U);
        const auto sum = selfQualCaptureSummary(0U);
        if (sum.cycles >= spec.target_cycles && selfQualCaptureHighCount(0U) >= spec.target_cycles) {
            break;
        }
    }

    pwm_set_enabled(slice, false);
    selfQualCaptureDrain(cap, 0U, nullptr, dummy, 0U);
    const ChannelSummary summary = selfQualCaptureSummary(0U);
    const uint32_t high_cnt = selfQualCaptureHighCount(0U);
    selfQualCaptureStop(cap);
    releaseLoopPinsImpl();

    if (!g_running || summary.overflow_count != 0U ||
        summary.cycles < spec.target_cycles || high_cnt < spec.target_cycles) {
        return evaluatePwmCheck(
            capture_tick_hz, spec.target_hz, spec.target_duty_ppm, 0, 0, summary.edges, spec.max_high_err_ticks);
    }
    const uint32_t avg_period = static_cast<uint32_t>(summary.period_sum_ticks / summary.cycles);
    const uint32_t avg_high = static_cast<uint32_t>(summary.high_sum_ticks / high_cnt);
    return evaluatePwmCheck(capture_tick_hz,
                            spec.target_hz,
                            spec.target_duty_ppm,
                            avg_period,
                            avg_high,
                            summary.edges,
                            spec.max_high_err_ticks);
}

bool measureClkSysWindow(uint32_t capture_tick_hz,
                         uint32_t &window_us_out,
                         uint32_t &measured_ticks_out,
                         uint32_t &expected_ticks_out,
                         bool (*poll_fn)())
{
    releaseLoopPinsImpl();
    gpio_init(pins::kLoopTx0);
    gpio_put(pins::kLoopTx0, false);
    gpio_set_dir(pins::kLoopTx0, GPIO_OUT);
    sleep_us(20);

    SelfQualCaptureSession cap{};
    if (!selfQualCaptureStart(&pins::kLoopRx0, 1U, cap)) {
        releaseLoopPinsImpl();
        window_us_out = 10000U;
        measured_ticks_out = 0U;
        expected_ticks_out = 0U;
        return false;
    }
    sleep_us(10);

    const uint64_t t0 = time_us_64();
    gpio_put(pins::kLoopTx0, true);
    while ((time_us_64() - t0) < 10000ULL && poll_fn()) {
        tight_loop_contents();
    }
    const uint64_t t1 = time_us_64();
    gpio_put(pins::kLoopTx0, false);
    sleep_us(20);

    size_t dummy = 0U;
    selfQualCaptureDrain(cap, 0U, nullptr, dummy, 0U);
    const ChannelSummary sum = selfQualCaptureSummary(0U);
    selfQualCaptureStop(cap);
    releaseLoopPinsImpl();

    window_us_out = static_cast<uint32_t>(t1 - t0);
    measured_ticks_out = static_cast<uint32_t>(sum.high_sum_ticks);
    const bool timing_ok = evaluateClkSysCheck(capture_tick_hz, window_us_out, measured_ticks_out, expected_ticks_out);
    return g_running && sum.overflow_count == 0U && sum.edges == 2U && timing_ok;
}

struct QuadSpec {
    uint32_t target_edge_hz;
    int8_t expected_dir;
    uint32_t target_edges;
    uint32_t timeout_ms;
};

constexpr std::array<QuadSpec, 2> kQuadSpecs = {{
    {1000U, 1, 20U, 60U},
    {50000U, -1, 60U, 20U},
}};

int8_t classifyTransition(uint8_t prev, uint8_t cur)
{
    if ((prev == 0U && cur == 1U) || (prev == 1U && cur == 3U) ||
        (prev == 3U && cur == 2U) || (prev == 2U && cur == 0U)) {
        return 1;
    }
    if ((prev == 0U && cur == 2U) || (prev == 2U && cur == 3U) ||
        (prev == 3U && cur == 1U) || (prev == 1U && cur == 0U)) {
        return -1;
    }
    return 0;
}

QuadQualResult measureSingleQuad(uint32_t sys_clk_hz,
                                 uint32_t capture_tick_hz,
                                 const QuadSpec &spec,
                                 uint32_t &underruns_out,
                                 bool (*poll_fn)())
{
    releaseLoopPinsImpl();
    for (uint8_t tx_pin : {pins::kLoopTx0, pins::kLoopTx1}) {
        gpio_init(tx_pin);
        gpio_put(tx_pin, false);
        gpio_set_dir(tx_pin, GPIO_OUT);
    }
    sleep_us(5);

    const std::array<uint8_t, 2> rx_pins = {pins::kLoopRx0, pins::kLoopRx1};
    SelfQualCaptureSession cap{};
    if (!selfQualCaptureStart(rx_pins.data(), 2U, cap)) {
        releaseLoopPinsImpl();
        return evaluateQuadCheck(capture_tick_hz, spec.target_edge_hz, spec.expected_dir, 0, 0, 0, 0, 0);
    }

    if (!selfQualQuadStart(sys_clk_hz, spec.target_edge_hz, spec.expected_dir)) {
        selfQualCaptureStop(cap);
        releaseLoopPinsImpl();
        return evaluateQuadCheck(capture_tick_hz, spec.target_edge_hz, spec.expected_dir, 0, 0, 0, 0, 0);
    }

    auto &edges_a = g_edges_a;
    auto &edges_b = g_edges_b;
    size_t count_a = 0U;
    size_t count_b = 0U;

    const absolute_time_t deadline = make_timeout_time_ms(spec.timeout_ms);
    while (!time_reached(deadline) && (count_a + count_b) < spec.target_edges && poll_fn()) {
        selfQualCaptureDrain(cap, 0U, edges_a.data(), count_a, edges_a.size());
        selfQualCaptureDrain(cap, 1U, edges_b.data(), count_b, edges_b.size());
    }

    underruns_out = selfQualQuadUnderruns();
    selfQualCaptureDrain(cap, 0U, edges_a.data(), count_a, edges_a.size());
    selfQualCaptureDrain(cap, 1U, edges_b.data(), count_b, edges_b.size());
    const ChannelSummary sum_a = selfQualCaptureSummary(0U);
    const ChannelSummary sum_b = selfQualCaptureSummary(1U);
    selfQualCaptureStop(cap);
    selfQualQuadStop();
    releaseLoopPinsImpl();

    if (!g_running || sum_a.overflow_count != 0U || sum_b.overflow_count != 0U ||
        sum_a.edges > edges_a.size() || sum_b.edges > edges_b.size() ||
        count_a + count_b < spec.target_edges) {
        return evaluateQuadCheck(capture_tick_hz, spec.target_edge_hz, spec.expected_dir, 0, 0, 0, 0, underruns_out);
    }

    // Merge time-ordered A and B transitions from edge 0 onwards.
    uint8_t state = 0U;
    if (count_a > 0U && edges_a[0].level == 0U) {
        state |= 0x01U;
    }
    if (count_b > 0U && edges_b[0].level == 0U) {
        state |= 0x02U;
    }

    size_t ia = 0U;
    size_t ib = 0U;
    uint32_t fwd_edges = 0U;
    uint32_t rev_edges = 0U;
    uint64_t lead_tick = 0ULL;
    bool waiting_trail = false;
    uint64_t phase_sum = 0ULL;
    uint32_t phase_count = 0U;

    while (ia < count_a || ib < count_b) {
        const bool take_a = (ib >= count_b) || (ia < count_a && edges_a[ia].tick64 <= edges_b[ib].tick64);
        const uint8_t prev = state;
        uint64_t tick = 0ULL;
        bool a_evt = false;
        if (take_a) {
            state = static_cast<uint8_t>((state & ~0x01U) | (edges_a[ia].level & 0x01U));
            tick = edges_a[ia].tick64;
            ++ia;
            a_evt = true;
        } else {
            state = static_cast<uint8_t>((state & ~0x02U) | ((edges_b[ib].level & 0x01U) << 1U));
            tick = edges_b[ib].tick64;
            ++ib;
        }
        const int8_t step = classifyTransition(prev, state);
        if (step > 0) {
            ++fwd_edges;
        } else if (step < 0) {
            ++rev_edges;
        }

        if (spec.expected_dir > 0) {
            if (a_evt) {
                lead_tick = tick;
                waiting_trail = true;
            } else if (waiting_trail) {
                phase_sum += (tick - lead_tick);
                ++phase_count;
                waiting_trail = false;
            }
        } else {
            if (!a_evt) {
                lead_tick = tick;
                waiting_trail = true;
            } else if (waiting_trail) {
                phase_sum += (tick - lead_tick);
                ++phase_count;
                waiting_trail = false;
            }
        }
    }

    int8_t dir = 0;
    if (fwd_edges > 0U && rev_edges == 0U) {
        dir = 1;
    } else if (rev_edges > 0U && fwd_edges == 0U) {
        dir = -1;
    }

    const uint32_t period_ticks =
        (sum_a.cycles > 0U) ? static_cast<uint32_t>(sum_a.period_sum_ticks / sum_a.cycles) : 0U;
    const uint32_t phase_ticks =
        (phase_count > 0U) ? static_cast<uint32_t>(phase_sum / phase_count) : 0U;

    return evaluateQuadCheck(capture_tick_hz,
                             spec.target_edge_hz,
                             spec.expected_dir,
                             fwd_edges + rev_edges,
                             period_ticks,
                             phase_ticks,
                             dir,
                             underruns_out);
}

} // namespace

void selfQualificationForceStop()
{
    if (g_running) {
        g_running = false;
        HwLoopPinOps ops;
        ops.disablePwm();
        ops.releaseLoopPins();
    }
}

SelfQualResponse runSelfQualification(uint32_t sys_clk_hz, bool (*poll_fn)())
{
    g_running = true;
    const uint32_t capture_tick_hz = sys_clk_hz / kCaptureCyclesPerTick;
    SelfQualResponse rsp{};
    rsp.pwm_count = static_cast<uint8_t>(kPwmSpecs.size());
    rsp.quad_count = static_cast<uint8_t>(kQuadSpecs.size());

    bool all_ok = true;
    for (size_t i = 0; i < kPwmSpecs.size(); ++i) {
        if (!poll_fn()) {
            break;
        }
        rsp.pwm[i] = measureSinglePwm(capture_tick_hz, kPwmSpecs[i], poll_fn);
        if (rsp.pwm[i].pass == 0U) {
            all_ok = false;
        }
    }

    const bool clk_ok = poll_fn() && measureClkSysWindow(
        capture_tick_hz, rsp.clk_window_us, rsp.clk_measured_ticks, rsp.clk_expected_ticks, poll_fn);
    rsp.clk_pass = clk_ok ? 1U : 0U;
    if (!clk_ok) {
        all_ok = false;
    }

    HwLoopPinOps ops;
    const bool handoff_ok = poll_fn() && runGp0Handoff(ops);
    rsp.handoff_ok = handoff_ok ? 1U : 0U;
    if (!handoff_ok) {
        all_ok = false;
        for (size_t i = 0; i < kQuadSpecs.size(); ++i) {
            rsp.quad[i] = evaluateQuadCheck(
                capture_tick_hz, kQuadSpecs[i].target_edge_hz, kQuadSpecs[i].expected_dir, 0, 0, 0, 0, 0);
        }
    } else {
        for (size_t i = 0; i < kQuadSpecs.size(); ++i) {
            uint32_t underruns = 0U;
            if (!poll_fn()) {
                break;
            }
            rsp.quad[i] = measureSingleQuad(sys_clk_hz, capture_tick_hz, kQuadSpecs[i], underruns, poll_fn);
            rsp.quad_tx_underruns += underruns;
            if (rsp.quad[i].pass == 0U) {
                all_ok = false;
            }
        }
    }

    all_ok = all_ok && poll_fn();
    selfQualificationForceStop();
    rsp.overall_pass = all_ok ? 1U : 0U;
    rsp.status = all_ok ? Status::Ok : Status::ErrQualFailed;
    return rsp;
}

} // namespace drivelink::fixture::hw
