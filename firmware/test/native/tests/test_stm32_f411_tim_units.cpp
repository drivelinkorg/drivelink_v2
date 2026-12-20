// The F411 timer table (firmware/platforms/stm32/tim/src/tim_units_f411.cpp)
// against the hwcaps stm32f411ceux pins: every timer a pin names is in the
// table with the channel it names, and the table's encoder timers are the
// ones whose pins carry encoder functions. Built on ST's stm32f411xe.h
// (tests/stm32_f4_shim); the table's register addresses are only compared.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cstddef>
#include <set>

#include "drivelink/hwcaps/gen/mcus.hpp"
#include "drivelink/hwcaps/mcu.hpp"
#include "stm32_device.h"
#include "stm32_tim/timer.hpp"

namespace f4_shim {
GPIO_TypeDef gpio[kPorts];
RCC_TypeDef rcc;
uint32_t primask = 0;
void disableIrq() { primask = 1; }
} // namespace f4_shim

namespace {

namespace hw = drivelink::hwcaps;

bool isEncoder(hw::PinFunction fn) { return fn == hw::PinFunction::EncoderA || fn == hw::PinFunction::EncoderB; }

} // namespace

TEST_CASE("f411 tim table: TIM1..TIM5 and TIM9..TIM11, with TIM5 32-bit for the system clock")
{
    std::set<uint8_t> units;
    for (const auto &info : stm32_tim::units()) { units.insert(info.unit); }
    CHECK(units == std::set<uint8_t>{1, 2, 3, 4, 5, 9, 10, 11});
    const auto *tim5 = stm32_tim::findUnit(5);
    REQUIRE(tim5 != nullptr);
    CHECK(tim5->counter32);
    CHECK(tim5->bus == stm32_tim::Bus::Apb1);
}

TEST_CASE("f411 tim table: each timer's RCC registers are its bus's")
{
    constexpr uintptr_t kRcc = RCC_BASE;
    for (const auto &info : stm32_tim::units()) {
        CAPTURE(info.unit);
        const bool apb1 = info.bus == stm32_tim::Bus::Apb1;
        CHECK(info.rcc_enable == kRcc + (apb1 ? offsetof(RCC_TypeDef, APB1ENR) : offsetof(RCC_TypeDef, APB2ENR)));
        CHECK(info.rcc_reset == kRcc + (apb1 ? offsetof(RCC_TypeDef, APB1RSTR) : offsetof(RCC_TypeDef, APB2RSTR)));
        CHECK(info.main_output == (info.unit == 1));
    }
}

TEST_CASE("f411 tim table: matches the hwcaps stm32f411ceux pins")
{
    std::set<uint8_t> hw_timers;
    std::set<uint8_t> hw_encoders;
    for (const auto &pin : hw::kMcuStm32f411ceux.pins) {
        for (const auto &alt : pin.alt_funcs) {
            if (alt.peripheral != hw::PeripheralKind::Timer) { continue; }
            CAPTURE(pin.name);
            CAPTURE(alt.unit);
            const auto *info = stm32_tim::findUnit(alt.unit);
            REQUIRE(info != nullptr);
            CHECK(alt.channel >= 1);
            CHECK(alt.channel <= info->channels);
            hw_timers.insert(alt.unit);
            if (isEncoder(alt.fn)) { hw_encoders.insert(alt.unit); }
        }
    }
    std::set<uint8_t> table_timers;
    std::set<uint8_t> table_encoders;
    for (const auto &info : stm32_tim::units()) {
        table_timers.insert(info.unit);
        if (info.encoder) { table_encoders.insert(info.unit); }
    }
    CHECK(hw_timers == table_timers);
    CHECK(hw_encoders == table_encoders);
}
