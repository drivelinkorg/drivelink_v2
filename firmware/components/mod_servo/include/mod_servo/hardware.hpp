#pragma once

#include "core_os/hardware_open.hpp" // core_os::openOrNull(), for the adapters
#include "core_os/types.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>

/// The driver seam of `actuator.servo_pwm`. The module logic (`src/servo_pwm.cpp`)
/// is pure; the device backends implement this (the S3's
/// `module_adapters_idf/src/servo_hw_idf.cpp` over `servo_hal` (LEDC), the
/// H723's `platforms/stm32/module_adapters` over stm32_tim), `host/vdev` links a
/// simulator, and the native tests link a fake. Nothing here logs.
namespace mod_servo::hw {

inline constexpr uint32_t kDutyResolutionBits = 14;
inline constexpr uint32_t kMaxDutyTicks = (1U << kDutyResolutionBits) - 1U;

/// One RC PWM servo output (a 14-bit LEDC channel on the S3, a 16-bit-tick
/// timer channel on STM32).
/// Created forced low (stopped). Its destructor forces the PWM output low and
/// releases the channel (and timer reference).
class ServoOutput {
public:
    virtual ~ServoOutput() = default;

    /// Write 14-bit duty ticks and enable PWM output. Non-blocking,
    /// allocation-free, thread-safe with `stop()` (serialized per channel by
    /// the backend).
    [[nodiscard]] virtual core_os::Err writeDuty(uint32_t duty_ticks) = 0;

    /// Force the PWM output idle-low (stop pulses). Non-blocking,
    /// allocation-free, idempotent; may run on the monitor concurrently with
    /// `writeDuty()`.
    [[nodiscard]] virtual core_os::Err stop() = 0;

    /// Duty tick resolution in bits (14 on ESP32-S3 LEDC, 16 on STM32).
    virtual uint32_t resolutionBits() const = 0;

    /// The pulse, in duty ticks, that an output its own watchdog guards falls
    /// back to (an aux servo, README.md "Fallback pulse"): the park pulse while hold_park
    /// holds, 0 (stop pulses) otherwise. The logic calls it from the owning
    /// loop whenever the value changes, and never with 0 first: a backend
    /// starts with a fallback of 0. That loop need not be the one that sends
    /// the backend's frames, so a backend keeps the value where its sender
    /// reads it safely (an atomic). Nothing local has such a watchdog: a
    /// no-op by default.
    virtual void setFallback(uint32_t duty_ticks) { (void)duty_ticks; }

    /// Called by the logic once per tick from the owning loop, before the
    /// tick's output, for a backend that has loop-side work of its own (the
    /// aux backend's ConfigRejected). Bounded, no lock wait. A no-op by
    /// default.
    virtual void poll() {}
};

/// Setup time only (allocates). Created forced low (stopped). `unit` is the
/// PWM channel the layout names and `ledc_timer` its frequency timer
/// (`kNoUnit` where the MCU has none, multi_controller/D-70): the backend takes those and no
/// other. On failure: returns nullptr and sets `err` to the driver error (on
/// the device an esp_err_t: ESP_ERR_INVALID_STATE when the channel is taken
/// or the timer runs at another frequency, ESP_ERR_INVALID_ARG when the MCU
/// has no such channel or timer).
std::unique_ptr<ServoOutput> openServoPwm(uint8_t unit, uint8_t ledc_timer, uint8_t pwm_pin, uint16_t pwm_freq_hz,
                                          core_os::Err &err);

} // namespace mod_servo::hw
