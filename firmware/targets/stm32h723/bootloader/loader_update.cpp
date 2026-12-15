#include "loader_update.hpp"

#include <array>

#include "board_io.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "nor_bus.hpp"
#include "stm32_boot/app_vector.hpp"
#include "stm32_flash/internal_flash.hpp"
#include "stm32_nor/w25q64.hpp"
#include "stm32h7xx.h"
#include "target/memory_map.hpp"
#include "target_config.hpp"

namespace target_stm32h723 {
namespace {

namespace mm = target_stm32h723::mem;
using stm32_boot::LedCode;
using stm32_nor::Result;

constexpr uint32_t kIwdgRefresh = 0xAAAAu;
constexpr uint32_t kScratchBytes = 4096u;

// Reset-clock state: the loader never leaves HSI.
uint32_t g_cycles_per_us = 64u;
uint32_t g_last_cycles = 0u;
uint64_t g_cycles = 0u;
bool g_kick = false;
bool g_show = false;  // The LED shows a pattern once the engine starts copying.
LedCode g_led = LedCode::UpdateInstalling;

void kickIwdg() {
    if (g_kick) {
        IWDG1->KR = kIwdgRefresh;
    }
}

uint64_t cyclesNow() {
    const uint32_t now = DWT->CYCCNT;
    g_cycles += now - g_last_cycles;  // Wraps every 67 s at 64 MHz; called far more often.
    g_last_cycles = now;
    return g_cycles;
}

uint64_t clockUs() { return cyclesNow() / g_cycles_per_us; }

void showProgress() {
    if (g_show) {
        ledSet(stm32_boot::ledStateAt(g_led, static_cast<uint32_t>(clockUs() / 1000u)));
    }
}

void delayUs(uint32_t minimum) {
    const uint64_t start = clockUs();
    while (clockUs() - start < minimum) {
        kickIwdg();
        showProgress();
    }
}

class CycleCounter {
public:
    CycleCounter() : m_demcr(CoreDebug->DEMCR), m_ctrl(DWT->CTRL) {
        CoreDebug->DEMCR = m_demcr | CoreDebug_DEMCR_TRCENA_Msk;
        DWT->LAR = 0xC5ACCE55u;  // Cortex-M7 software lock.
        DWT->CTRL = m_ctrl | DWT_CTRL_CYCCNTENA_Msk;
        g_last_cycles = DWT->CYCCNT;
    }
    ~CycleCounter() {
        DWT->CTRL = m_ctrl;
        CoreDebug->DEMCR = m_demcr;
    }
    CycleCounter(const CycleCounter&) = delete;
    CycleCounter& operator=(const CycleCounter&) = delete;

private:
    uint32_t m_demcr;
    uint32_t m_ctrl;
};

class NorStore final : public fw_update::Store {
public:
    explicit NorStore(stm32_nor::W25q64& flash) : m_flash(flash) {}

    bool read(uint32_t address, std::span<uint8_t> out) override {
        return retry([&] { return m_flash.read(address, out); });
    }
    bool program(uint32_t address, std::span<const uint8_t> data) override {
        return retry([&] { return m_flash.program(address, data); });
    }
    bool eraseSector(uint32_t address) override {
        return retry([&] { return m_flash.eraseSector(address); });
    }

private:
    // A transport or verify failure needs a fresh probe before the next
    // command (see the NOR README); try the operation once more after it.
    template <typename Op>
    bool retry(Op op) {
        if (op() == Result::Ok) {
            return true;
        }
        return m_flash.probe() == Result::Ok && op() == Result::Ok;
    }

    stm32_nor::W25q64& m_flash;
};

class LoaderPlatform final : public fw_update::Platform {
public:
    bool vectorValid(uint32_t initial_sp, uint32_t reset_pc) const override {
        return stm32_boot::isValidAppVectorTable(initial_sp, reset_pc, mm::kAppRamRanges,
                                                 sizeof(mm::kAppRamRanges) / sizeof(mm::kAppRamRanges[0]),
                                                 mm::kAppFlashOrigin, mm::kAppFlashEnd);
    }
    void kick() override {
        kickIwdg();
        showProgress();
    }
    void progress(fw_update::Phase phase, uint8_t sector) override {
        (void)sector;
        g_led = phase == fw_update::Phase::Rollback ? LedCode::UpdateRollingBack : LedCode::UpdateInstalling;
        g_show = true;
        kick();
    }
};

void stopLoaderIo() {
    // Return OCTOSPI1, its I/O manager and every port the loader touched (the
    // NOR pins, the LED and K1) to reset state, so the app starts as before M9a.
    constexpr uint32_t kGpioClocks =
        RCC_AHB4ENR_GPIOBEN | RCC_AHB4ENR_GPIOCEN | RCC_AHB4ENR_GPIODEN | RCC_AHB4ENR_GPIOEEN;
    constexpr uint32_t kGpioResets =
        RCC_AHB4RSTR_GPIOBRST | RCC_AHB4RSTR_GPIOCRST | RCC_AHB4RSTR_GPIODRST | RCC_AHB4RSTR_GPIOERST;
    RCC->AHB3RSTR = RCC->AHB3RSTR | RCC_AHB3RSTR_OSPI1RST | RCC_AHB3RSTR_IOMNGRRST;
    RCC->AHB4RSTR = RCC->AHB4RSTR | kGpioResets;
    (void)RCC->AHB4RSTR;
    RCC->AHB3RSTR = RCC->AHB3RSTR & ~(RCC_AHB3RSTR_OSPI1RST | RCC_AHB3RSTR_IOMNGRRST);
    RCC->AHB4RSTR = RCC->AHB4RSTR & ~kGpioResets;
    (void)RCC->AHB4RSTR;
    RCC->AHB3ENR = RCC->AHB3ENR & ~(RCC_AHB3ENR_OSPI1EN | RCC_AHB3ENR_IOMNGREN);
    RCC->AHB4ENR = RCC->AHB4ENR & ~kGpioClocks;
    (void)RCC->AHB4ENR;
}

// stopLoaderIo() resets ports B to E; the NOR pins must be among them. The
// hold path runs boardIoInit() again for the LED and K1.
constexpr bool norPinsOnResetPorts() {
    for (const auto pin : kNorPins) {
        if (pin.port != 1u && pin.port != 3u && pin.port != 4u) {
            return false;
        }
    }
    return true;
}
static_assert(norPinsOnResetPorts());

alignas(32) std::array<uint8_t, kScratchBytes> g_scratch;

}  // namespace

LoaderUpdate runLoaderUpdate() {
    LoaderUpdate update{};
    SystemCoreClockUpdate();
    g_cycles_per_us = SystemCoreClock / 1'000'000u;
    if (g_cycles_per_us == 0u) {
        return update;
    }
    g_kick = stm32_flash::hardwareIwdg();
    boardIoInit();
    {
        CycleCounter counter;
        stm32_octospi::Indirect bus{clockUs, delayUs};
        stm32_nor::W25q64 nor{bus};
        if (bus.start(kNorPins, kLoaderNorPrescaler) && nor.probe() == Result::Ok) {
            NorStore store{nor};
            stm32_flash::Region region{};
            const bool region_ok =
                stm32_flash::regionFor(stm32_flash::kH723, mm::kAppFlashOrigin, mm::kAppFlashSize, region);
            if (region_ok) {
                stm32_flash::InternalFlash app{region, g_kick};
                LoaderPlatform platform;
                const fw_update::EngineConfig config{
                    .mcu_kind = static_cast<uint8_t>(drivelink::hwcaps::McuKind::Stm32h723),
                    .board_id = static_cast<uint16_t>(kSelectedBoard.board_id),
                    .layout = {.staging = mm::nor::kStaging.offset,
                               .previous = mm::nor::kPrevious.offset,
                               .slot_size = mm::nor::kStaging.size,
                               .journal = mm::nor::kBootState.offset},
                };
                update.decision = fw_update::runBoot(app, store, config, platform, g_scratch);
                update.engine_ran = true;
            }
        }
    }
    ledSet(false);
    stopLoaderIo();
    return update;
}

void resetLoaderIo() { stopLoaderIo(); }

LedCode holdLedCode(const LoaderUpdate& update) {
    if (!update.engine_ran) {
        return LedCode::LoaderNoAppNorFail;
    }
    return update.decision.hold == fw_update::Hold::CorruptImage ? LedCode::LoaderImageCorrupt
                                                                  : LedCode::LoaderNoValidApp;
}

}  // namespace target_stm32h723
