#include "self_qual_hw.hpp"

#include "board_pins.hpp"
#include "drivelink/fixture/self_qual.hpp"
#include "self_qual.pio.h"

#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "pico/time.h"

#include <array>
#include <cstdint>

namespace drivelink::fixture::hw {
namespace {

void releaseLoopPins()
{
    for (uint8_t pin : {pins::kLoopTx0, pins::kLoopTx1, pins::kLoopRx0, pins::kLoopRx1}) {
        gpio_init(pin);
        gpio_disable_pulls(pin);
        gpio_set_dir(pin, GPIO_IN);
    }
}

void initInputNoPull(uint8_t pin)
{
    gpio_init(pin);
    gpio_disable_pulls(pin);
    gpio_set_dir(pin, GPIO_IN);
}

struct PwmSpec {
    uint32_t target_hz;
    uint32_t target_duty_ppm;
    float clkdiv;
    uint16_t wrap;
    uint16_t level;
    uint32_t target_cycles;
    uint32_t timeout_ms;
};

// Nominal 150 MHz system clock configs for 1 kHz (50%), 20 kHz (25%), and 100 kHz (75%).
constexpr std::array<PwmSpec, 3> kPwmSpecs = {{
    {1000U, 500000U, 3.0f, 49999U, 25000U, 8U, 50U},
    {20000U, 250000U, 1.0f, 7499U, 1875U, 24U, 30U},
    {100000U, 750000U, 1.0f, 1499U, 1125U, 48U, 30U},
}};

PwmQualResult measureSinglePwm(uint32_t sys_clk_hz, const PwmSpec &spec)
{
    releaseLoopPins();
    initInputNoPull(pins::kLoopRx0);

    const uint slice = pwm_gpio_to_slice_num(pins::kLoopTx0);
    const uint chan = pwm_gpio_to_channel(pins::kLoopTx0);
    gpio_set_function(pins::kLoopTx0, GPIO_FUNC_PWM);
    pwm_config pcfg = pwm_get_default_config();
    pwm_config_set_clkdiv(&pcfg, spec.clkdiv);
    pwm_config_set_wrap(&pcfg, spec.wrap);
    pwm_init(slice, &pcfg, false);
    pwm_set_chan_level(slice, chan, spec.level);

    const PIO pio = pio1;
    const uint sm = 0;
    const uint offset = pio_add_program(pio, &pwm_measure_program);
    pio_sm_config c = pwm_measure_program_get_default_config(offset);
    sm_config_set_in_pins(&c, pins::kLoopRx0);
    sm_config_set_jmp_pin(&c, pins::kLoopRx0);
    sm_config_set_clkdiv(&c, 1.0f);
    pio_sm_init(pio, sm, offset, &c);
    pio_sm_clear_fifos(pio, sm);

    pio_sm_set_enabled(pio, sm, true);
    pwm_set_enabled(slice, true);

    const absolute_time_t deadline = make_timeout_time_ms(spec.timeout_ms);
    uint64_t high_sum = 0;
    uint64_t low_sum = 0;
    uint32_t captured = 0;
    bool skipped_first = false;

    while (captured < spec.target_cycles && !time_reached(deadline)) {
        if (pio_sm_get_rx_fifo_level(pio, sm) >= 2U) {
            const uint32_t raw_x = pio_sm_get(pio, sm);
            const uint32_t raw_y = pio_sm_get(pio, sm);
            if (!skipped_first) {
                skipped_first = true;
                continue;
            }
            const uint32_t high_ticks = (0xFFFFFFFFU - raw_x) * 2U + 2U;
            const uint32_t low_ticks = (0xFFFFFFFFU - raw_y) * 2U + 4U;
            high_sum += high_ticks;
            low_sum += low_ticks;
            ++captured;
        }
    }

    pwm_set_enabled(slice, false);
    pio_sm_set_enabled(pio, sm, false);
    pio_remove_program(pio, &pwm_measure_program, offset);
    releaseLoopPins();

    if (captured == 0) {
        return evaluatePwmCheck(sys_clk_hz, spec.target_hz, spec.target_duty_ppm, 0, 0, 0);
    }
    const uint32_t avg_high = static_cast<uint32_t>(high_sum / captured);
    const uint32_t avg_low = static_cast<uint32_t>(low_sum / captured);
    const uint32_t avg_period = avg_high + avg_low;
    return evaluatePwmCheck(
        sys_clk_hz, spec.target_hz, spec.target_duty_ppm, avg_period, avg_high, captured * 2U);
}

struct QuadSpec {
    uint32_t target_edge_hz;
    int8_t expected_dir;
    float gen_clkdiv;
    float sample_clkdiv;
    uint32_t sample_words;
    uint32_t timeout_ms;
};

// Generator runs 10 PIO cycles per state (4 states per cycle).
// - 1 kHz edge rate: gen_clkdiv = 15000 -> 150M / (15000*10) = 1000 Hz; sample @ 100 kHz (clkdiv 1500).
// - 50 kHz edge rate: gen_clkdiv = 300 -> 150M / (300*10) = 50000 Hz; sample @ 5 MHz (clkdiv 30).
constexpr std::array<QuadSpec, 2> kQuadSpecs = {{
    {1000U, 1, 15000.0f, 1500.0f, 160U, 50U},
    {50000U, -1, 300.0f, 30.0f, 320U, 20U},
}};

int8_t classifyTransition(uint8_t prev, uint8_t cur)
{
    // Forward (+1): 00 -> 01 -> 11 -> 10 -> 00
    // Reverse (-1): 00 -> 10 -> 11 -> 01 -> 00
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

QuadQualResult measureSingleQuad(uint32_t sys_clk_hz, const QuadSpec &spec)
{
    releaseLoopPins();
    initInputNoPull(pins::kLoopRx0);
    initInputNoPull(pins::kLoopRx1);

    const PIO gen_pio = pio0;
    const uint gen_sm = 0;
    const pio_program_t *gen_prog =
        (spec.expected_dir > 0) ? &quad_gen_fwd_program : &quad_gen_rev_program;
    const uint gen_off = pio_add_program(gen_pio, gen_prog);

    pio_gpio_init(gen_pio, pins::kLoopTx0);
    pio_gpio_init(gen_pio, pins::kLoopTx1);
    pio_sm_set_consecutive_pindirs(gen_pio, gen_sm, pins::kLoopTx0, 2, true);
    pio_sm_config gcfg = (spec.expected_dir > 0)
                             ? quad_gen_fwd_program_get_default_config(gen_off)
                             : quad_gen_rev_program_get_default_config(gen_off);
    sm_config_set_set_pins(&gcfg, pins::kLoopTx0, 2);
    sm_config_set_clkdiv(&gcfg, spec.gen_clkdiv);
    pio_sm_init(gen_pio, gen_sm, gen_off, &gcfg);

    const PIO cap_pio = pio1;
    const uint cap_sm = 0;
    const uint cap_off = pio_add_program(cap_pio, &quad_sample_program);
    pio_sm_config ccfg = quad_sample_program_get_default_config(cap_off);
    sm_config_set_in_pins(&ccfg, pins::kLoopRx0);
    sm_config_set_in_shift(&ccfg, true, true, 32);
    sm_config_set_fifo_join(&ccfg, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&ccfg, spec.sample_clkdiv);
    pio_sm_init(cap_pio, cap_sm, cap_off, &ccfg);
    pio_sm_clear_fifos(cap_pio, cap_sm);

    std::array<uint32_t, 320> words{};
    const uint32_t wanted = (spec.sample_words <= words.size()) ? spec.sample_words : static_cast<uint32_t>(words.size());
    uint32_t got = 0;

    pio_sm_set_enabled(gen_pio, gen_sm, true);
    sleep_us(20);
    pio_sm_set_enabled(cap_pio, cap_sm, true);

    const absolute_time_t deadline = make_timeout_time_ms(spec.timeout_ms);
    while (got < wanted && !time_reached(deadline)) {
        if (!pio_sm_is_rx_fifo_empty(cap_pio, cap_sm)) {
            words[got++] = pio_sm_get(cap_pio, cap_sm);
        }
    }

    pio_sm_set_enabled(cap_pio, cap_sm, false);
    pio_sm_set_enabled(gen_pio, gen_sm, false);
    pio_remove_program(cap_pio, &quad_sample_program, cap_off);
    pio_remove_program(gen_pio, gen_prog, gen_off);
    releaseLoopPins();

    if (got == 0) {
        return evaluateQuadCheck(sys_clk_hz, spec.target_edge_hz, spec.expected_dir, 0, 0, 0, 0);
    }

    const uint32_t dt_ticks = static_cast<uint32_t>(spec.sample_clkdiv);
    const uint32_t total_samples = got * 16U;
    uint8_t prev = static_cast<uint8_t>(words[0] & 0x03U);
    uint32_t fwd_edges = 0;
    uint32_t rev_edges = 0;

    uint32_t last_a_rise = 0;
    bool have_a_rise = false;
    uint64_t cycle_sum = 0;
    uint32_t cycle_count = 0;

    uint32_t last_lead_edge = 0;
    bool waiting_trail_edge = false;
    uint64_t phase_sum = 0;
    uint32_t phase_count = 0;

    for (uint32_t s = 1; s < total_samples; ++s) {
        const uint8_t cur = static_cast<uint8_t>((words[s >> 4U] >> ((s & 0x0FU) * 2U)) & 0x03U);
        if (cur == prev) {
            continue;
        }
        const int8_t step = classifyTransition(prev, cur);
        if (step > 0) {
            ++fwd_edges;
        } else if (step < 0) {
            ++rev_edges;
        }

        const bool a_changed = ((prev ^ cur) & 0x01U) != 0U;
        const bool b_changed = ((prev ^ cur) & 0x02U) != 0U;
        const bool a_rose = (prev & 0x01U) == 0U && (cur & 0x01U) != 0U;

        if (a_rose) {
            if (have_a_rise) {
                cycle_sum += (s - last_a_rise);
                ++cycle_count;
            }
            last_a_rise = s;
            have_a_rise = true;
        }

        if (spec.expected_dir > 0) {
            if (a_changed && !b_changed) {
                last_lead_edge = s;
                waiting_trail_edge = true;
            } else if (b_changed && !a_changed && waiting_trail_edge) {
                phase_sum += (s - last_lead_edge);
                ++phase_count;
                waiting_trail_edge = false;
            }
        } else {
            if (b_changed && !a_changed) {
                last_lead_edge = s;
                waiting_trail_edge = true;
            } else if (a_changed && !b_changed && waiting_trail_edge) {
                phase_sum += (s - last_lead_edge);
                ++phase_count;
                waiting_trail_edge = false;
            }
        }
        prev = cur;
    }

    int8_t dir = 0;
    if (fwd_edges > 0 && rev_edges == 0) {
        dir = 1;
    } else if (rev_edges > 0 && fwd_edges == 0) {
        dir = -1;
    }

    const uint32_t edges = fwd_edges + rev_edges;
    const uint32_t period_ticks =
        (cycle_count > 0) ? static_cast<uint32_t>((cycle_sum * dt_ticks) / cycle_count) : 0U;
    const uint32_t phase_ticks =
        (phase_count > 0) ? static_cast<uint32_t>((phase_sum * dt_ticks) / phase_count) : 0U;

    return evaluateQuadCheck(
        sys_clk_hz, spec.target_edge_hz, spec.expected_dir, edges, period_ticks, phase_ticks, dir);
}

} // namespace

SelfQualResponse runSelfQualification(uint32_t sys_clk_hz)
{
    SelfQualResponse rsp{};
    rsp.pwm_count = static_cast<uint8_t>(kPwmSpecs.size());
    rsp.quad_count = static_cast<uint8_t>(kQuadSpecs.size());

    bool all_ok = true;
    for (size_t i = 0; i < kPwmSpecs.size(); ++i) {
        rsp.pwm[i] = measureSinglePwm(sys_clk_hz, kPwmSpecs[i]);
        if (rsp.pwm[i].pass == 0) {
            all_ok = false;
        }
    }
    for (size_t i = 0; i < kQuadSpecs.size(); ++i) {
        rsp.quad[i] = measureSingleQuad(sys_clk_hz, kQuadSpecs[i]);
        if (rsp.quad[i].pass == 0) {
            all_ok = false;
        }
    }

    rsp.overall_pass = all_ok ? 1U : 0U;
    rsp.status = all_ok ? Status::Ok : Status::ErrQualFailed;
    return rsp;
}

} // namespace drivelink::fixture::hw
