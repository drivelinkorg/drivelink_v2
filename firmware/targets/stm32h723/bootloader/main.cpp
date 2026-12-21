#include <cstdint>

#include "stm32h7xx.h"
#include "stm32h7xx_ll_iwdg.h"

#include "board_io.hpp"
#include "loader_update.hpp"
#include "stm32_boot/app_vector.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_boot/led_code.hpp"
#include "stm32_boot/loader_descriptor.hpp"
#include "stm32_cm7/fault_handlers.hpp"
#include "stm32_cm7/rom_jump.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "stm32_flash/internal_flash.hpp"
#include "target/memory_map.hpp"
#include "target_config.hpp"

namespace {

constexpr uint32_t kIwdgReloadCount = 4000; // Approximately four seconds.

// With IWDG1 started by the option bytes (IWDG1_SW clear) the window and the
// hold must refresh it, or a ~0.5 s hardware timeout cuts them short.
void refreshHardwareIwdg(bool hardware_iwdg) noexcept {
    if (hardware_iwdg) {
        IWDG1->KR = 0xAAAAu;
    }
}

bool startSoftwareIwdg() noexcept {
    LL_IWDG_Enable(IWDG1);
    LL_IWDG_EnableWriteAccess(IWDG1);
    LL_IWDG_SetPrescaler(IWDG1, LL_IWDG_PRESCALER_32);
    LL_IWDG_SetReloadCounter(IWDG1, kIwdgReloadCount);
    for (uint32_t i = 0u; i < 1'000'000u; ++i) {
        if (LL_IWDG_IsReady(IWDG1) != 0u) {
            LL_IWDG_ReloadCounter(IWDG1);
            return true;
        }
    }
    return false;
}

stm32_boot::ResetCause makeResetCause(uint32_t rsr) noexcept {
    return {
        .por_or_bor = (rsr & (RCC_RSR_PORRSTF | RCC_RSR_BORRSTF)) != 0u,
        .pin_reset = (rsr & RCC_RSR_PINRSTF) != 0u,
        .software_reset = (rsr & RCC_RSR_SFTRSTF) != 0u,
        .watchdog_reset = (rsr & RCC_RSR_IWDG1RSTF) != 0u,
        .other_reset = (rsr & (RCC_RSR_WWDG1RSTF | RCC_RSR_LPWRRSTF)) != 0u,
        .raw_rsr = rsr,
    };
}

// Polls SysTick's COUNTFLAG once per millisecond at the current SYSCLK, with no interrupt.
void startMillisecondTick() noexcept {
    SystemCoreClockUpdate();
    uint32_t reload = (SystemCoreClock >= 1000u) ? (SystemCoreClock / 1000u) : 64'000u;
    if (reload > 0x01000000u) {
        reload = 0x01000000u;
    }
    SysTick->LOAD = reload - 1u;
    SysTick->VAL = 0u;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
}

// The double-NRST window (multi_controller/D-150): a pin reset out of a hold shows the DFU
// arming pattern for kDfuWindowMs; a second pin reset inside it reaches
// loaderEarlyCheck() with the window mark set and jumps to ROM DFU. Runs on
// the reset clock before the update engine and leaves the LED, K1 and SysTick
// as it found them.
void runDfuWindow() noexcept {
    target_stm32h723::boardIoInit();
    startMillisecondTick();
    const bool hardware_iwdg = stm32_flash::hardwareIwdg();
    uint32_t elapsed_ms = 0u;
    while (elapsed_ms < stm32_boot::kDfuWindowMs) {
        if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0u) {
            ++elapsed_ms;
            refreshHardwareIwdg(hardware_iwdg);
        }
        target_stm32h723::ledSet(stm32_boot::ledStateAt(stm32_boot::LedCode::DfuArming, elapsed_ms));
    }
    SysTick->CTRL = 0u;
    SysTick->VAL = 0u;
    target_stm32h723::ledSet(false);
    target_stm32h723::resetLoaderIo();
}

} // namespace

// The boot ABI this loader follows, at memory_map.json's loader_descriptor
// offset: the app checks it first and holds on LoaderTooOld when it needs a
// newer loader; bench_fw.py reads it over ROM DFU before an app-only write.
extern "C" constinit const stm32_boot::LoaderDescriptorBytes drivelink_loader_descriptor
    __attribute__((section(".loader_descriptor"), used)) =
        stm32_boot::makeLoaderDescriptor(target_stm32h723::mem::kBootAbi);

extern "C" void loaderEarlyCheck(void) {
    // Minimal register-only entry: must not rely on .data, .bss, or PWR_CR3 writes.
    const uint32_t rsr = RCC->RSR;
    const bool is_por_or_bor = (rsr & (RCC_RSR_PORRSTF | RCC_RSR_BORRSTF)) != 0u;
    const bool entered_without_reset =
        (SCB->VTOR != target_stm32h723::mem::kLoaderFlashOrigin) ||
        ((RCC->AHB1ENR & RCC_AHB1ENR_USB1OTGHSEN) != 0u) ||
        ((RCC->CR & (RCC_CR_PLL1ON | RCC_CR_HSI48ON)) != 0u);

    stm32_boot::HandoffBlock block{};
    bool handoff_valid = false;
    if (!is_por_or_bor) {
        // SRAM4 holds uninitialized ECC after POR/BOR; never read before writing 32-bit words.
        handoff_valid = stm32_cm7::readHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                                   block, target_stm32h723::mem::eccFlushWord());
    }

    const auto action = stm32_boot::evaluateEarlyBoot(
        block, handoff_valid, makeResetCause(rsr), entered_without_reset);

    // Write the handoff block first, then clear RCC->RSR so a reset mid-POR cannot
    // clear PORRSTF before SRAM4 ECC is initialized.
    if (is_por_or_bor) {
        stm32_cm7::initializeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                          block, target_stm32h723::mem::eccFlushWord());
    } else {
        stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                     block, target_stm32h723::mem::eccFlushWord());
    }
    RCC->RSR |= RCC_RSR_RMVF;
    __DSB();

    if (action == stm32_boot::EarlyBootAction::NormalizeReset) {
        // Entered without a hardware reset (e.g. ROM DFU Go -s 0x08000000): reset MCU so
        // GPIOs (PA11/PA12), USB OTG core, clocks, VTOR, and NVIC return to reset defaults.
        NVIC_SystemReset();
        for (;;) {
        }
    }

    if (action == stm32_boot::EarlyBootAction::EnterRomDfu) {
        stm32_cm7::jumpToVectorTable(target_stm32h723::kRomDfuBase);
    }
}

int main() {
    stm32_cm7::configureFaultHandlers(
        target_stm32h723::mem::handoffBlock(), target_stm32h723::mem::eccFlushWord());
    __enable_irq();

    stm32_boot::HandoffBlock block{};
    if (!stm32_cm7::readHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                    block, target_stm32h723::mem::eccFlushWord())) {
        stm32_boot::initEmptyHandoff(block, 0u);
    }

    // Install, roll back or check the app before the startup guard (M9a).
    // The mark written first lets the next boot see a fault inside the
    // engine; after kLoaderEngineFaultLimit such boots the loader holds on
    // the crash's LED code instead of resetting forever.
    const auto cause = makeResetCause(block.reset_flags);
    if (stm32_boot::openDfuWindow(block, cause)) {
        stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                     block, target_stm32h723::mem::eccFlushWord());
        runDfuWindow();
        stm32_boot::closeDfuWindow(block);
    }
    target_stm32h723::LoaderUpdate update{};
    const bool engine_allowed = stm32_boot::beginLoaderEngine(block, cause);
    stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                 block, target_stm32h723::mem::eccFlushWord());
    if (engine_allowed) {
        update = target_stm32h723::runLoaderUpdate();
        stm32_boot::endLoaderEngine(block);
    }
    // The app reports a resumed install or rollback once (OtaLoaderResumed, multi_controller/D-154).
    stm32_boot::setLoaderResume(block, static_cast<uint8_t>(update.decision.resumed_phase),
                                update.decision.resumed_sector);
    // A skipped engine leaves app_valid false: the image may be half
    // installed, so it is never launched blind.
    bool app_valid = false;
    if (engine_allowed && update.engine_ran) {
        app_valid = update.decision.launch;
        if (update.decision.image_changed) {
            stm32_boot::clearStartupGuard(block);
        }
    } else if (engine_allowed) {
        // No NOR: decide from the vector table alone, as before M9a.
        const auto* app_vec =
            reinterpret_cast<const volatile uint32_t*>(target_stm32h723::mem::kAppFlashOrigin);
        app_valid = stm32_boot::isValidAppVectorTable(
            app_vec[0],
            app_vec[1],
            target_stm32h723::mem::kAppRamRanges,
            sizeof(target_stm32h723::mem::kAppRamRanges) /
                sizeof(target_stm32h723::mem::kAppRamRanges[0]),
            target_stm32h723::mem::kAppFlashOrigin,
            target_stm32h723::mem::kAppFlashEnd);
    }

    const auto decision = stm32_boot::evaluateLoaderBoot(block, cause, app_valid);
    stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                 block, target_stm32h723::mem::eccFlushWord());

    if (decision.launch_app) {
        if (startSoftwareIwdg()) {
            stm32_cm7::jumpToVectorTable(target_stm32h723::mem::kAppFlashOrigin);
        }
        NVIC_SystemReset();
    }

    // No app to launch: quiesce ROM state, set VTOR, and poll SysTick at current SYSCLK.
    __disable_irq();
    SysTick->CTRL = 0u;
    for (uint32_t i = 0u; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); ++i) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SCB->VTOR = target_stm32h723::mem::kLoaderFlashOrigin;
    __DSB();
    __ISB();

    target_stm32h723::boardIoInit();
    startMillisecondTick();

    stm32_boot::CrashInfo crash{};
    const auto code = decision.hold_recovery ? decision.recovery_led
                      : !engine_allowed      ? (stm32_boot::readCrash(block, crash)
                                                    ? stm32_boot::ledCodeForCrash(crash.reason)
                                                    : stm32_boot::LedCode::CrashOther)
                                             : target_stm32h723::holdLedCode(update);
    // A pin reset out of this hold opens the double-NRST window (multi_controller/D-150).
    stm32_boot::markLoaderHold(block);
    stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                 block, target_stm32h723::mem::eccFlushWord());
    const bool hardware_iwdg = stm32_flash::hardwareIwdg();
    uint32_t elapsed_ms = 0u;
    uint32_t pressed_ms = 0u;
    for (;;) {
        if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0u) {
            ++elapsed_ms;
            refreshHardwareIwdg(hardware_iwdg);
            pressed_ms = target_stm32h723::keyPressed() ? pressed_ms + 1 : 0;
            if (pressed_ms >= 2000) {
                stm32_boot::prepareDfuRequest(block);
                stm32_cm7::writeHandoffBlock(*target_stm32h723::mem::handoffBlock(),
                                              block, target_stm32h723::mem::eccFlushWord());
                NVIC_SystemReset();
            }
        }
        target_stm32h723::ledSet(
            stm32_boot::ledStateAt(code, elapsed_ms));
    }
}
