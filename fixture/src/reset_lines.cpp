#include "reset_lines.hpp"

#include "board_pins.hpp"

#include "hardware/gpio.h"
#include "pico/time.h"

#include <array>
#include <cstddef>

namespace drivelink::fixture::hw {
namespace {

constexpr uint8_t kNoPin = 0xFFU;

struct TargetPins {
    uint8_t en_pin;
    uint8_t boot_pin; // kNoPin: the target has no boot line (the H723 NRST, target 2)
    bool en_low = false;
    bool boot_low = false;
};

std::array<TargetPins, static_cast<size_t>(TargetId::TargetCount)> g_targets = {{
    {pins::kMainEn, pins::kMainBoot, false, false},
    {pins::kAuxEn, pins::kAuxBoot, false, false},
    {pins::kH723Nrst, kNoPin, false, false},
}};

void initOpenDrainPin(uint8_t pin)
{
    if (pin == kNoPin) {
        return;
    }
    gpio_init(pin);
    gpio_disable_pulls(pin);
    gpio_put(pin, false);
    gpio_set_dir(pin, GPIO_IN);
    // Nothing reads a reset line; with the pad input buffer off a released line cannot latch
    // through the RP2350-E9 leakage (Fixture Protocol v3).
    gpio_set_input_enabled(pin, false);
}

void setOpenDrainPin(uint8_t pin, bool pull_low)
{
    if (pin == kNoPin) {
        return;
    }
    // Never drive a 1 onto target EN/BOOT/NRST lines: preload 0 and switch direction only.
    gpio_put(pin, false);
    gpio_set_dir(pin, pull_low ? GPIO_OUT : GPIO_IN);
}

bool delayServingPoll(uint32_t ms, bool (*poll_fn)())
{
    const absolute_time_t deadline = make_timeout_time_ms(ms);
    while (!time_reached(deadline)) {
        if (poll_fn && !poll_fn()) {
            return false;
        }
        sleep_us(100);
    }
    return !poll_fn || poll_fn();
}

uint8_t stateMask(const TargetPins &t)
{
    return static_cast<uint8_t>((t.en_low ? 0x01U : 0x00U) | (t.boot_low ? 0x02U : 0x00U));
}

} // namespace

void resetLinesInit()
{
    for (auto &t : g_targets) {
        initOpenDrainPin(t.en_pin);
        initOpenDrainPin(t.boot_pin);
        t.en_low = false;
        t.boot_low = false;
    }
}

void resetLinesReleaseAll()
{
    for (auto &t : g_targets) {
        setOpenDrainPin(t.boot_pin, false);
        setOpenDrainPin(t.en_pin, false);
        t.en_low = false;
        t.boot_low = false;
    }
}

uint8_t resetLinesState(uint8_t target_id)
{
    if (target_id >= g_targets.size()) {
        return 0;
    }
    return stateMask(g_targets[target_id]);
}

bool resetLinesAnyAsserted()
{
    for (const auto &t : g_targets) {
        if (t.en_low || t.boot_low) {
            return true;
        }
    }
    return false;
}

ResetTargetResponse resetLinesExecute(const ResetTargetRequest &req, bool (*poll_fn)())
{
    ResetTargetResponse rsp{};
    rsp.target_id = req.target_id;
    if (req.target_id >= g_targets.size()) {
        rsp.status = Status::ErrBadArg;
        return rsp;
    }

    auto &t = g_targets[req.target_id];
    if (req.pulse_ms == 0 || req.pulse_ms > kMaxResetPulseMs || req.boot_hold_ms > kMaxBootHoldMs) {
        rsp.status = Status::ErrBadArg;
        rsp.lines_state = stateMask(t);
        return rsp;
    }

    const auto wait = [&](uint32_t ms) {
        if (delayServingPoll(ms, poll_fn)) {
            return true;
        }
        resetLinesReleaseAll();
        rsp.status = Status::ErrBusy;
        rsp.lines_state = stateMask(t);
        return false;
    };

    switch (req.action) {
    case ResetAction::Release:
        setOpenDrainPin(t.boot_pin, false);
        setOpenDrainPin(t.en_pin, false);
        t.en_low = false;
        t.boot_low = false;
        break;

    case ResetAction::PulseReset:
        setOpenDrainPin(t.boot_pin, false);
        t.boot_low = false;
        setOpenDrainPin(t.en_pin, true);
        t.en_low = true;
        if (!wait(req.pulse_ms)) {
            return rsp;
        }
        setOpenDrainPin(t.en_pin, false);
        t.en_low = false;
        break;

    case ResetAction::EnterBootloader:
        if (t.boot_pin == kNoPin) {
            rsp.status = Status::ErrBadArg;
            rsp.lines_state = stateMask(t);
            return rsp;
        }
        setOpenDrainPin(t.boot_pin, true);
        t.boot_low = true;
        if (!wait(5) || !t.boot_low) {
            rsp.status = Status::ErrBusy;
            return rsp;
        }
        setOpenDrainPin(t.en_pin, true);
        t.en_low = true;
        if (!wait(req.pulse_ms)) {
            return rsp;
        }
        setOpenDrainPin(t.en_pin, false);
        t.en_low = false;
        if (req.boot_hold_ms > 0 && !wait(req.boot_hold_ms)) {
            return rsp;
        }
        setOpenDrainPin(t.boot_pin, false);
        t.boot_low = false;
        break;

    case ResetAction::HoldReset:
        setOpenDrainPin(t.en_pin, true);
        t.en_low = true;
        break;

    default:
        rsp.status = Status::ErrBadArg;
        rsp.lines_state = stateMask(t);
        return rsp;
    }

    rsp.status = Status::Ok;
    rsp.lines_state = stateMask(t);
    return rsp;
}

} // namespace drivelink::fixture::hw
