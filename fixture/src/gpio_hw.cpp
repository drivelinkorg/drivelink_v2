#include "gpio_hw.hpp"

#include "board_pins.hpp"

#include "hardware/gpio.h"
#include "pico/time.h"

namespace drivelink::fixture::hw {
namespace {

PinGuard g_pin_guard;

void releasePinHiZ(uint8_t gpio)
{
    gpio_init(gpio);
    gpio_disable_pulls(gpio);
    gpio_set_dir(gpio, GPIO_IN);
}

/// Every pin a host may configure: not the reserved ones, and not the reset lines, which
/// reset_lines.cpp owns.
void releaseUserPins()
{
    for (uint8_t gpio = 0; gpio <= 28U; ++gpio) {
        if (pinPolicy(gpio) != PinPolicy::Reserved && pinPolicy(gpio) != PinPolicy::ResetOnly) {
            releasePinHiZ(gpio);
        }
    }
}

} // namespace

PinGuard &pinGuard()
{
    return g_pin_guard;
}

void gpioInitSafe()
{
    g_pin_guard.reset();
    releaseUserPins();
    // No command reaches this one, but its pad starts with a pull-down, which would load the F411's NRST.
    releasePinHiZ(pins::kF411Nrst);
    gpio_set_input_enabled(pins::kF411Nrst, false); // as in reset_lines.cpp
}

void gpioReleaseAll()
{
    releaseUserPins();
    g_pin_guard.releaseAllGpioOutputs();
}

GpioConfigResponse gpioConfigExecute(const GpioConfigRequest &req)
{
    GpioConfigResponse rsp{};
    rsp.pin = req.pin;
    rsp.mode = req.mode;

    const Status st = g_pin_guard.checkGpioConfig(req.pin, req.mode);
    if (st != Status::Ok || req.initial_level > 1U) {
        rsp.status = st == Status::Ok ? Status::ErrBadArg : st;
        return rsp;
    }

    if (req.mode == GpioMode::Output && (g_pin_guard.gpioOutputMask() & (1U << req.pin)) != 0U) {
        gpio_put(req.pin, req.initial_level != 0U);
        rsp.status = Status::Ok;
        rsp.level = gpio_get(req.pin) ? 1U : 0U;
        return rsp;
    }
    gpio_init(req.pin);
    gpio_disable_pulls(req.pin);
    switch (req.mode) {
    case GpioMode::InputHiZ:
        gpio_set_dir(req.pin, GPIO_IN);
        break;
    case GpioMode::InputPullUp:
        gpio_set_dir(req.pin, GPIO_IN);
        gpio_pull_up(req.pin);
        break;
    case GpioMode::InputPullDown:
        gpio_set_dir(req.pin, GPIO_IN);
        gpio_pull_down(req.pin);
        break;
    case GpioMode::Output:
        gpio_put(req.pin, req.initial_level != 0U);
        gpio_set_dir(req.pin, GPIO_OUT);
        break;
    }
    g_pin_guard.applyGpioConfig(req.pin, req.mode);
    rsp.status = Status::Ok;
    rsp.level = gpio_get(req.pin) ? 1U : 0U;
    return rsp;
}

GpioReadResponse gpioReadExecute(const GpioReadRequest &req)
{
    GpioReadResponse rsp{};
    const Status st = g_pin_guard.checkGpioReadMask(req.pin_mask);
    if (st != Status::Ok) {
        rsp.status = st;
        return rsp;
    }
    const uint32_t all = gpio_get_all();
    rsp.status = Status::Ok;
    rsp.levels_mask = all & req.pin_mask;
    rsp.uptime_us = time_us_64();
    return rsp;
}

GpioWriteResponse gpioWriteExecute(const GpioWriteRequest &req)
{
    GpioWriteResponse rsp{};
    rsp.pin = req.pin;
    const Status st = g_pin_guard.checkGpioWrite(req.pin);
    if (st != Status::Ok || req.level > 1U) {
        rsp.status = st == Status::Ok ? Status::ErrBadArg : st;
        return rsp;
    }
    const uint8_t lvl = req.level;
    gpio_put(req.pin, lvl != 0U);
    rsp.status = Status::Ok;
    rsp.level = lvl;
    rsp.uptime_us = time_us_64();
    return rsp;
}

} // namespace drivelink::fixture::hw
