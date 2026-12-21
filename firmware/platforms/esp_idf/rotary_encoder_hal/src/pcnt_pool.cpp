#include "pcnt_pool.hpp"
#include "pool_mutex.hpp"
#include "sdkconfig.h"
#include "driver/pulse_cnt.h"
#include <algorithm>

namespace rotary_encoder_hal {
namespace detail {

/// The shortest filter: one APB clock cycle (12.5 ns at 80 MHz). The driver
/// rounds a shorter one down to zero cycles.
static constexpr uint32_t kMinGlitchNs = 13;

bool PcntPool::s_taken[kMaxUnits] = {};

namespace {

/// How far a unit's setup got. A failure undoes every stage reached, in
/// reverse order (unwind()).
enum class Built : uint8_t { Nothing, Unit, ChannelA, ChannelB, HighWatch, LowWatch, Enabled };

/// One quadrature channel of `unit`: edges on `edge_pin`, the direction from
/// `level_pin`'s level (kept when high, inverted when low). `built` becomes
/// `stage` once the channel exists.
esp_err_t addChannel(pcnt_unit_handle_t unit, pcnt_channel_handle_t &channel, gpio_num_t edge_pin, gpio_num_t level_pin,
                     pcnt_channel_edge_action_t on_rise, pcnt_channel_edge_action_t on_fall, Built &built, Built stage)
{
    pcnt_chan_config_t cfg = {};
    cfg.edge_gpio_num = edge_pin;
    cfg.level_gpio_num = level_pin;
    esp_err_t ret = pcnt_new_channel(unit, &cfg, &channel);
    if (ret != ESP_OK) { return ret; }
    built = stage;
    ret = pcnt_channel_set_edge_action(channel, on_rise, on_fall);
    return ret == ESP_OK
               ? pcnt_channel_set_level_action(channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE)
               : ret;
}

/// Set up `out` on the PCNT driver, recording each finished stage in `built`:
/// the unit with its accumulator, the glitch filter, channel A (edge on A,
/// level from B), channel B (edge on B, level from A), the two watch points
/// for accumulator overflow, then enable, clear and start.
esp_err_t build(gpio_num_t pin_a, gpio_num_t pin_b, uint32_t glitch_ns, PcntUnit &out, Built &built)
{
    pcnt_unit_config_t unit_cfg = {};
    unit_cfg.high_limit = CONFIG_ENCODER_HAL_PCNT_HIGH_LIMIT;
    unit_cfg.low_limit = CONFIG_ENCODER_HAL_PCNT_LOW_LIMIT;
    unit_cfg.flags.accum_count = true;
    esp_err_t ret = pcnt_new_unit(&unit_cfg, &out.unit);
    if (ret != ESP_OK) { return ret; }
    built = Built::Unit;

    // A new unit starts with the glitch filter off.
    if (glitch_ns > 0) {
        pcnt_glitch_filter_config_t filter_cfg = {};
        filter_cfg.max_glitch_ns = std::max(glitch_ns, kMinGlitchNs);
        ret = pcnt_unit_set_glitch_filter(out.unit, &filter_cfg);
        if (ret != ESP_OK) { return ret; }
    }

    // Channel A counts edges on A with the level from B; channel B the reverse.
    ret = addChannel(out.unit, out.channel_a, pin_a, pin_b, PCNT_CHANNEL_EDGE_ACTION_DECREASE,
                     PCNT_CHANNEL_EDGE_ACTION_INCREASE, built, Built::ChannelA);
    if (ret != ESP_OK) { return ret; }
    ret = addChannel(out.unit, out.channel_b, pin_b, pin_a, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                     PCNT_CHANNEL_EDGE_ACTION_DECREASE, built, Built::ChannelB);
    if (ret != ESP_OK) { return ret; }

    ret = pcnt_unit_add_watch_point(out.unit, CONFIG_ENCODER_HAL_PCNT_HIGH_LIMIT);
    if (ret != ESP_OK) { return ret; }
    built = Built::HighWatch;
    ret = pcnt_unit_add_watch_point(out.unit, CONFIG_ENCODER_HAL_PCNT_LOW_LIMIT);
    if (ret != ESP_OK) { return ret; }
    built = Built::LowWatch;

    // INIT -> ENABLED, count from zero, ENABLED -> RUNNING.
    ret = pcnt_unit_enable(out.unit);
    if (ret != ESP_OK) { return ret; }
    built = Built::Enabled;
    ret = pcnt_unit_clear_count(out.unit);
    return ret == ESP_OK ? pcnt_unit_start(out.unit) : ret;
}

/// Undo the stages `build()` finished, last first.
void unwind(const PcntUnit &out, Built built)
{
    if (built >= Built::Enabled) { pcnt_unit_disable(out.unit); }
    if (built >= Built::LowWatch) { pcnt_unit_remove_watch_point(out.unit, CONFIG_ENCODER_HAL_PCNT_LOW_LIMIT); }
    if (built >= Built::HighWatch) { pcnt_unit_remove_watch_point(out.unit, CONFIG_ENCODER_HAL_PCNT_HIGH_LIMIT); }
    if (built >= Built::ChannelB) { pcnt_del_channel(out.channel_b); }
    if (built >= Built::ChannelA) { pcnt_del_channel(out.channel_a); }
    if (built >= Built::Unit) { pcnt_del_unit(out.unit); }
}

} // namespace

esp_err_t PcntPool::allocate(int slot, gpio_num_t pin_a, gpio_num_t pin_b, uint32_t glitch_ns, PcntUnit &out)
{
    if (slot < 0 || slot >= kMaxUnits) {
        return ESP_ERR_INVALID_ARG;
    }
    const SemaphoreHandle_t mtx = rtos_util::poolMutex<PcntPool>();
    xSemaphoreTake(mtx, portMAX_DELAY);

    if (s_taken[slot]) {
        xSemaphoreGive(mtx);
        return ESP_ERR_INVALID_STATE;
    }
    Built built = Built::Nothing;
    const esp_err_t ret = build(pin_a, pin_b, glitch_ns, out, built);
    if (ret != ESP_OK) {
        unwind(out, built);
    } else {
        s_taken[slot] = true;
        out.slot = slot;
    }
    xSemaphoreGive(mtx);
    return ret;
}

esp_err_t PcntPool::deallocate(const PcntUnit &unit)
{
    const SemaphoreHandle_t mtx = rtos_util::poolMutex<PcntPool>();
    xSemaphoreTake(mtx, portMAX_DELAY);

    pcnt_unit_stop(unit.unit);
    pcnt_unit_disable(unit.unit);
    pcnt_unit_remove_watch_point(unit.unit, CONFIG_ENCODER_HAL_PCNT_HIGH_LIMIT);
    pcnt_unit_remove_watch_point(unit.unit, CONFIG_ENCODER_HAL_PCNT_LOW_LIMIT);
    pcnt_del_channel(unit.channel_b);
    pcnt_del_channel(unit.channel_a);
    pcnt_del_unit(unit.unit);

    if (unit.slot >= 0 && unit.slot < kMaxUnits) {
        s_taken[unit.slot] = false;
    }

    xSemaphoreGive(mtx);
    return ESP_OK;
}

} // namespace detail
} // namespace rotary_encoder_hal
