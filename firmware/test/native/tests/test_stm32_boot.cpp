#include "doctest.h"

#include "stm32_boot/app_vector.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/clock_plan.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_boot/timer_sample.hpp"
#include "stm32_boot/led_code.hpp"
#include "stm32_boot/loader_descriptor.hpp"

#include <cstring>
#include <set>

namespace {

using namespace stm32_boot;

constexpr H723ClockPlan makeValidWeAct480Plan() {
    H723ClockPlan plan{};
    plan.hse_hz = 25'000'000u;
    plan.supply = SupplyConfig::Ldo;
    plan.vos = VoltageScale::Vos0;
    plan.cpu_freq_boost = false;
    plan.pll1 = {
        .enabled = true,
        .m = 5u,
        .n = 96u,
        .p = 1u,
        .q = 10u,
        .r = 2u,
        .p_en = true,
        .q_en = true,
        .r_en = false,
        .input_range = PllInputRange::Range4To8MHz,
        .vco_range = PllVcoRange::Wide192To836MHz,
    };
    plan.dividers = {
        .d1cpre = 1u,
        .hpre = 2u,
        .d1ppre = 2u,
        .d2ppre1 = 2u,
        .d2ppre2 = 2u,
        .d3ppre = 2u,
    };
    plan.usb_source = UsbClockSource::Pll1Q;
    return plan;
}

}  // namespace

TEST_CASE("stm32_boot: HandoffBlock rejects power-on garbage, bad version, truncation, and bad CRC") {
    HandoffBlock block{};
    std::memset(&block, 0xA5, sizeof(block));

    CHECK_FALSE(validateHandoff(block));
    CHECK_FALSE(isDfuRequested(block));
    CrashInfo crash{};
    CHECK_FALSE(readCrash(block, crash));
    HandoffBlock decoded{};
    CHECK_FALSE(decodeHandoff(block, decoded));

    initEmptyHandoff(block, 0x12340001u);
    CHECK(validateHandoff(block));
    CHECK(block.reset_flags == 0x12340001u);
    CHECK_FALSE(isDfuRequested(block));
    CHECK_FALSE(readCrash(block, crash));

    // Single-bit flip in payload breaks CRC.
    block.reset_flags ^= 0x00000001u;
    CHECK_FALSE(validateHandoff(block));
    block.reset_flags ^= 0x00000001u;
    CHECK(validateHandoff(block));

    // Version 0 or truncated size is invalid even with recomputed CRC.
    HandoffBlock bad_ver = block;
    bad_ver.version = 0u;
    refreshHandoffCrc(bad_ver);
    CHECK_FALSE(validateHandoff(bad_ver));

    HandoffBlock truncated = block;
    truncated.size = kHandoffV1Size - 4u;
    truncated.crc32 = computeHandoffCrc32(truncated, truncated.size);
    CHECK_FALSE(validateHandoff(truncated));

    HandoffBlock unaligned = block;
    unaligned.size = kHandoffV1Size + 2u;
    CHECK_FALSE(validateHandoff(unaligned));
}

TEST_CASE("stm32_boot: HandoffBlock supports v1 and newer format versions") {
    HandoffBlock v1{};
    initEmptyHandoff(v1, 0x00800000u);
    setDfuRequest(v1);
    CHECK(validateHandoff(v1));
    HandoffBlock decoded{};
    CHECK(decodeHandoff(v1, decoded));
    CHECK(decoded.version == 1u);
    CHECK(decoded.size == kHandoffV1Size);
    CHECK(decoded.reset_flags == 0x00800000u);
    CHECK(isDfuRequested(decoded));

    // Newer v2 block preserves version, size, and trailing reserved words when decoded/updated.
    HandoffBlock v2 = v1;
    v2.version = 2u;
    v2.size = kHandoffV1Size + 16u;
    v2.early_pending = 7u;
    v2.early_failures = 0xCAFEBABEu;
    refreshHandoffCrc(v2);
    CHECK(validateHandoff(v2));
    CHECK(decodeHandoff(v2, decoded));
    CHECK(decoded.version == 2u);
    CHECK(decoded.size == kHandoffV1Size + 16u);
    CHECK(decoded.early_pending == 7u);
    CHECK(decoded.early_failures == 0xCAFEBABEu);
    CHECK(decoded.reset_flags == 0x00800000u);
    CHECK(isDfuRequested(decoded));

    clearDfuRequest(decoded);
    setResetFlags(decoded, 0x00010000u);
    CHECK(validateHandoff(decoded));
    CHECK(decoded.version == 2u);
    CHECK(decoded.size == kHandoffV1Size + 16u);
    CHECK(decoded.early_pending == 7u);
    CHECK(decoded.early_failures == 0xCAFEBABEu);
    CHECK(decoded.reset_flags == 0x00010000u);
    CHECK_FALSE(isDfuRequested(decoded));
}

TEST_CASE("stm32_boot: HandoffBlock DFU request and crash record round-trips") {
    HandoffBlock block{};
    initEmptyHandoff(block, 0x00200000u);

    setDfuRequest(block);
    CHECK(isDfuRequested(block));
    CHECK(block.reset_flags == 0x00200000u);

    clearDfuRequest(block);
    CHECK_FALSE(isDfuRequested(block));
    CHECK(validateHandoff(block));
    CHECK(block.reset_flags == 0x00200000u);

    CrashInfo in{};
    in.reason = CrashReason::UsageFault;
    in.pc = 0x08021234u;
    in.lr = 0x08021001u;
    in.psr = 0x61000000u;
    in.cfsr = 0x00010000u;
    in.hfsr = 0x00000000u;
    in.mmfar = 0x00000000u;
    in.bfar = 0x00000000u;
    in.sp = 0x20001F00u;
    in.extra = 42u;
    recordCrash(block, in);

    CrashInfo out{};
    CHECK(readCrash(block, out));
    CHECK(out.reason == CrashReason::UsageFault);
    CHECK(out.pc == in.pc);
    CHECK(out.lr == in.lr);
    CHECK(out.psr == in.psr);
    CHECK(out.cfsr == in.cfsr);
    CHECK(out.sp == in.sp);
    CHECK(out.extra == in.extra);
    CHECK(block.reset_flags == 0x00200000u);

    clearCrash(block);
    CHECK(validateHandoff(block));
    CHECK_FALSE(readCrash(block, out));
    CHECK(block.reset_flags == 0x00200000u);
}

TEST_CASE("stm32_boot: isValidAppVectorTable validates SP and Thumb reset PC") {
    constexpr MemoryRange ram[] = {
        {0x20000000u, 0x20020000u},
        {0x24000000u, 0x24050000u},
    };
    constexpr uint32_t kAppStart = 0x08020000u;
    constexpr uint32_t kAppEnd = 0x08100000u;

    CHECK(isValidAppVectorTable(0x20002000u, 0x08020401u, ram, 2u, kAppStart, kAppEnd));
    CHECK(isValidAppVectorTable(0x24050000u, 0x080FFFFFu, ram, 2u, kAppStart, kAppEnd));

    CHECK_FALSE(isValidAppVectorTable(0xFFFFFFFFu, 0xFFFFFFFFu, ram, 2u, kAppStart, kAppEnd));
    CHECK_FALSE(isValidAppVectorTable(0x20002004u, 0x08020401u, ram, 2u, kAppStart, kAppEnd));  // 4-byte aligned SP
    CHECK_FALSE(isValidAppVectorTable(0x20000000u, 0x08020401u, ram, 2u, kAppStart, kAppEnd));  // SP at base (empty)
    CHECK_FALSE(isValidAppVectorTable(0x20020008u, 0x08020401u, ram, 2u, kAppStart, kAppEnd));  // SP past DTCM
    CHECK_FALSE(isValidAppVectorTable(0x20002000u, 0x08020400u, ram, 2u, kAppStart, kAppEnd));  // non-Thumb PC
    CHECK_FALSE(isValidAppVectorTable(0x20002000u, 0x08000401u, ram, 2u, kAppStart, kAppEnd));  // PC in loader
    CHECK_FALSE(isValidAppVectorTable(0x20002000u, 0x08100001u, ram, 2u, kAppStart, kAppEnd));  // PC past flash
}

TEST_CASE("stm32_boot: the loader descriptor names the boot ABI an app may rely on") {
    constexpr auto abi2 = makeLoaderDescriptor(2u);
    static_assert(loaderBootAbi(abi2) == 2u);
    CHECK(abi2 == LoaderDescriptorBytes{'D', 'L', 'L', 'O', 'A', 'D', 'R', '\n', 1, 2, 0, 0});

    // The loader's ABI or an older one runs; a newer one does not.
    CHECK(loaderSupports(abi2, 1u));
    CHECK(loaderSupports(abi2, 2u));
    CHECK_FALSE(loaderSupports(abi2, 3u));

    // A loader from before the descriptor has code at the offset: ABI 0, older than any app.
    LoaderDescriptorBytes code{0x80, 0xB5, 0x00, 0xAF, 0x02, 0x4B, 0x1B, 0x68, 0x01, 0x02, 0x00, 0x00};
    CHECK(loaderBootAbi(code) == 0u);
    CHECK_FALSE(loaderSupports(code, 1u));
    LoaderDescriptorBytes erased{};
    erased.fill(0xFFu);
    CHECK_FALSE(loaderSupports(erased, 1u));

    // A damaged magic, format 0 or ABI 0 reads as no descriptor.
    for (size_t i : {0u, 3u, 7u}) {
        auto bytes = abi2;
        bytes[i] ^= 0x01u;
        CHECK_MESSAGE(loaderBootAbi(bytes) == 0u, "byte ", i);
    }
    auto format0 = abi2;
    format0[8] = 0u;
    CHECK(loaderBootAbi(format0) == 0u);
    CHECK_FALSE(loaderSupports(makeLoaderDescriptor(0u), 0u));

    // A later format keeps bytes 0 to 9 and may use 10 and 11: an older app still reads its ABI.
    auto later = abi2;
    later[8] = 2u;
    later[10] = 0x5Au;
    later[11] = 0xA5u;
    CHECK(loaderBootAbi(later) == 2u);
    CHECK(loaderSupports(later, 2u));
}

TEST_CASE("stm32_boot: LED codes give distinct patterns per fault handler") {
    std::set<uint8_t> counts;
    for (LedCode code : {
             LedCode::HealthyHeartbeat,
             LedCode::LoaderNoValidApp,
             LedCode::ClockInitFail,
             LedCode::CrashHardFault,
             LedCode::CrashMemManage,
             LedCode::CrashBusFault,
             LedCode::CrashUsageFault,
             LedCode::CrashWatchdog,
             LedCode::CrashOther,
             LedCode::SelfTestPass,
             LedCode::SelfTestFail,
             LedCode::SelfTestTimingFail,
             LedCode::LoaderImageCorrupt,
             LedCode::LoaderNoAppNorFail,
             LedCode::LoaderTooOld,
         }) {
        CHECK(counts.insert(blinkCountForCode(code)).second);
    }
    // The update patterns are steady, not counted bursts.
    CHECK(blinkCountForCode(LedCode::UpdateInstalling) == 0u);
    CHECK(ledStateAt(LedCode::UpdateInstalling, 350u));
    CHECK_FALSE(ledStateAt(LedCode::UpdateInstalling, 450u));
    CHECK(ledStateAt(LedCode::UpdateRollingBack, 50u));
    CHECK_FALSE(ledStateAt(LedCode::UpdateRollingBack, 150u));
    CHECK(blinkCountForCode(LedCode::LinkRecovery) == 0u); // M14: 2 Hz, half on
    CHECK(ledStateAt(LedCode::LinkRecovery, 200u));
    CHECK_FALSE(ledStateAt(LedCode::LinkRecovery, 300u));
    CHECK(ledStateAt(LedCode::LinkRecovery, 700u));

    CHECK(ledCodeForCrash(CrashReason::HardFault) == LedCode::CrashHardFault);
    CHECK(ledCodeForCrash(CrashReason::MemManage) == LedCode::CrashMemManage);
    CHECK(ledCodeForCrash(CrashReason::BusFault) == LedCode::CrashBusFault);
    CHECK(ledCodeForCrash(CrashReason::UsageFault) == LedCode::CrashUsageFault);
    CHECK(ledCodeForCrash(CrashReason::Watchdog) == LedCode::CrashWatchdog);
    CHECK(ledCodeForCrash(CrashReason::ClockInitFail) == LedCode::ClockInitFail);
    CHECK(ledCodeForCrash(CrashReason::Assert) == LedCode::CrashOther);
    CHECK(ledCodeForCrash(CrashReason::UnexpectedException) == LedCode::CrashOther);

    // computeUnstackedSp accounts for basic (32 B) vs FPU (104 B) frame and xPSR bit-9 padding.
    CHECK(computeUnstackedSp(0x20001000u, 0xFFFFFFFDu, 0x01000000u) == 0x20001020u);
    CHECK(computeUnstackedSp(0x20001000u, 0xFFFFFFFDu, 0x01000200u) == 0x20001024u);
    CHECK(computeUnstackedSp(0x20001000u, 0xFFFFFFEDu, 0x01000000u) == 0x20001068u);
    CHECK(computeUnstackedSp(0x20001000u, 0xFFFFFFEDu, 0x01000200u) == 0x2000106Cu);

    // Healthy heartbeat: on at t=0, off at t=200.
    CHECK(ledStateAt(LedCode::HealthyHeartbeat, 0u));
    CHECK_FALSE(ledStateAt(LedCode::HealthyHeartbeat, 200u));

    CHECK(blinkCountForCode(LedCode::LoaderTooOld) == 15u);

    // CrashUsageFault = 7 blinks (7 * 300 ms = 2100 ms burst + 1100 ms pause).
    CHECK(ledStateAt(LedCode::CrashUsageFault, 50u));
    CHECK_FALSE(ledStateAt(LedCode::CrashUsageFault, 200u));
    CHECK(ledStateAt(LedCode::CrashUsageFault, 6u * 300u + 50u));
    CHECK_FALSE(ledStateAt(LedCode::CrashUsageFault, 7u * 300u + 50u));
}

TEST_CASE("stm32_boot: H723ClockPlan validates 480 MHz VOS0 and rejects invalid trees") {
    constexpr auto valid = validateH723ClockPlan(makeValidWeAct480Plan());
    static_assert(valid.valid);
    static_assert(valid.sysclk_hz == 480'000'000u);
    static_assert(valid.cpu_hz == 480'000'000u);
    static_assert(valid.axi_hz == 240'000'000u);
    static_assert(valid.apb1_hz == 120'000'000u);
    static_assert(valid.apb2_hz == 120'000'000u);
    static_assert(valid.apb3_hz == 120'000'000u);
    static_assert(valid.apb4_hz == 120'000'000u);
    static_assert(valid.apb1_tim_hz == 240'000'000u);
    static_assert(valid.apb2_tim_hz == 240'000'000u);
    static_assert(valid.usb_hz == 48'000'000u);
    static_assert(valid.flash.valid);
    static_assert(valid.flash.wait_states == 3u);
    static_assert(valid.flash.wrhighfreq == 3u);

    CHECK(valid.valid);

    // VOS1 cannot run CPU at 480 MHz (400 MHz limit).
    auto vos1_over = makeValidWeAct480Plan();
    vos1_over.vos = VoltageScale::Vos1;
    CHECK_FALSE(validateH723ClockPlan(vos1_over).valid);
    CHECK(validateH723ClockPlan(vos1_over).error == ClockError::CpuFreqExceeded);

    // 960 MHz VCO exceeds 836 MHz wide VCO limit.
    auto vco_over = makeValidWeAct480Plan();
    vco_over.pll1.n = 192u;
    vco_over.pll1.p = 2u;
    vco_over.pll1.q = 20u;
    CHECK(validateH723ClockPlan(vco_over).error == ClockError::InvalidPllVcoRange);

    // Wrong PLL input range for 5 MHz ref.
    auto bad_in = makeValidWeAct480Plan();
    bad_in.pll1.input_range = PllInputRange::Range2To4MHz;
    CHECK(validateH723ClockPlan(bad_in).error == ClockError::InvalidPllInputRange);

    // Wide VCO rejects Range1To2MHz; Medium VCO rejects >= 2 MHz input range.
    auto bad_wide = makeValidWeAct480Plan();
    bad_wide.pll1.m = 25u;  // 1 MHz ref
    bad_wide.pll1.n = 480u;
    bad_wide.pll1.input_range = PllInputRange::Range1To2MHz;
    bad_wide.pll1.vco_range = PllVcoRange::Wide192To836MHz;
    CHECK(validateH723ClockPlan(bad_wide).error == ClockError::InvalidPllVcoRange);

    auto bad_med = makeValidWeAct480Plan();
    bad_med.pll1.vco_range = PllVcoRange::Medium150To420MHz;
    bad_med.pll1.n = 60u;
    CHECK(validateH723ClockPlan(bad_med).error == ClockError::InvalidPllVcoRange);

    // HSE limit allows 50 MHz (DS13313) and rejects 51 MHz.
    auto hse50 = makeValidWeAct480Plan();
    hse50.hse_hz = 50'000'000u;
    hse50.pll1.m = 10u;  // 5 MHz ref
    CHECK(validateH723ClockPlan(hse50).valid);
    auto hse51 = hse50;
    hse51.hse_hz = 51'000'000u;
    CHECK(validateH723ClockPlan(hse51).error == ClockError::InvalidHse);

    // USB clock not exactly 48 MHz.
    auto bad_usb = makeValidWeAct480Plan();
    bad_usb.pll1.q = 12u;
    CHECK(validateH723ClockPlan(bad_usb).error == ClockError::InvalidUsbClock);

    // Odd PLL1 P != 1 is invalid on STM32H7.
    auto odd_p = makeValidWeAct480Plan();
    odd_p.pll1.p = 3u;
    CHECK(validateH723ClockPlan(odd_p).error == ClockError::InvalidPllConfig);

    // Flash timing table checks across VOS0..VOS3 (RM0468 Table 16: WRHIGHFREQ == wait_states).
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 70'000'000u).wait_states == 0u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 70'000'000u).wrhighfreq == 0u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 140'000'000u).wait_states == 1u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 140'000'000u).wrhighfreq == 1u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 210'000'000u).wait_states == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 210'000'000u).wrhighfreq == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 240'000'000u).wait_states == 3u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos0, 240'000'000u).wrhighfreq == 3u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos1, 200'000'000u).wait_states == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos1, 200'000'000u).wrhighfreq == 2u);
    CHECK_FALSE(deriveH723FlashTiming(VoltageScale::Vos1, 201'000'000u).valid);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos2, 150'000'000u).wait_states == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos2, 150'000'000u).wrhighfreq == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos3, 85'000'000u).wait_states == 2u);
    CHECK(deriveH723FlashTiming(VoltageScale::Vos3, 85'000'000u).wrhighfreq == 2u);
}

TEST_CASE("stm32_boot: H723ClockPlan derives and checks the SPI, I2C and USART kernel clocks (M11, M14)") {
    // Reset selectors: SPI1-3 on PLL1Q, SPI4/5 on PCLK2, I2C on PCLK1/PCLK4.
    constexpr auto reset = validateH723ClockPlan(makeValidWeAct480Plan());
    static_assert(reset.valid);
    static_assert(reset.spi123_hz == 48'000'000u);
    static_assert(reset.spi45_hz == 120'000'000u);
    static_assert(reset.i2c1235_hz == 120'000'000u);
    static_assert(reset.i2c4_hz == 120'000'000u);
    static_assert(reset.usart16910_hz == 120'000'000u); // PCLK2 (M14)
    static_assert(reset.usart234578_hz == 120'000'000u); // PCLK1

    // multi_controller/D-163: PLL2 at 800 MHz VCO, P = Q = 80 MHz for SPI1-3 and SPI4/5.
    auto pll2 = makeValidWeAct480Plan();
    pll2.pll2 = {
        .enabled = true,
        .m = 5u,
        .n = 160u,
        .p = 10u,
        .q = 10u,
        .r = 2u,
        .p_en = true,
        .q_en = true,
        .r_en = false,
        .input_range = PllInputRange::Range4To8MHz,
        .vco_range = PllVcoRange::Wide192To836MHz,
    };
    pll2.kernel.spi123 = Spi123ClockSource::Pll2P;
    pll2.kernel.spi45 = Spi45ClockSource::Pll2Q;
    const auto with_pll2 = validateH723ClockPlan(pll2);
    CHECK(with_pll2.valid);
    CHECK(with_pll2.spi123_hz == 80'000'000u);
    CHECK(with_pll2.spi45_hz == 80'000'000u);
    CHECK(with_pll2.i2c1235_hz == 120'000'000u);
    CHECK(with_pll2.cpu_hz == 480'000'000u);
    CHECK(with_pll2.usb_hz == 48'000'000u);

    // A selector that names a disabled PLL output is refused.
    auto p_off = pll2;
    p_off.pll2.p_en = false;
    CHECK(validateH723ClockPlan(p_off).error == ClockError::InvalidKernelClock);
    auto pll2_off = pll2;
    pll2_off.pll2.enabled = false;
    CHECK(validateH723ClockPlan(pll2_off).error == ClockError::InvalidKernelClock);
    auto pll3_r = makeValidWeAct480Plan();
    pll3_r.kernel.i2c1235 = I2c1235ClockSource::Pll3R;
    CHECK(validateH723ClockPlan(pll3_r).error == ClockError::InvalidKernelClock);
    auto i2c4_pll3 = makeValidWeAct480Plan();
    i2c4_pll3.kernel.i2c4 = I2c4ClockSource::Pll3R;
    CHECK(validateH723ClockPlan(i2c4_pll3).error == ClockError::InvalidKernelClock);

    // Unmodelled inputs are refused; oscillators and HSE are known.
    auto per_ck = makeValidWeAct480Plan();
    per_ck.kernel.spi123 = Spi123ClockSource::PerCk;
    CHECK(validateH723ClockPlan(per_ck).error == ClockError::InvalidKernelClock);
    auto i2s = makeValidWeAct480Plan();
    i2s.kernel.spi123 = Spi123ClockSource::I2sCkin;
    CHECK(validateH723ClockPlan(i2s).error == ClockError::InvalidKernelClock);
    auto osc = makeValidWeAct480Plan();
    osc.kernel.spi45 = Spi45ClockSource::Hse;
    osc.kernel.i2c1235 = I2c1235ClockSource::Hsi;
    osc.kernel.i2c4 = I2c4ClockSource::Csi;
    const auto with_osc = validateH723ClockPlan(osc);
    CHECK(with_osc.valid);
    CHECK(with_osc.spi45_hz == 25'000'000u);
    CHECK(with_osc.i2c1235_hz == 64'000'000u);
    CHECK(with_osc.i2c4_hz == 4'000'000u);

    // The USART kernel clocks (M14): the oscillators, PLL2Q, and a disabled PLL3.
    auto usart = pll2;
    usart.kernel.usart16910 = UsartClockSource::Hsi;
    usart.kernel.usart234578 = UsartClockSource::Pll2Q;
    const auto with_usart = validateH723ClockPlan(usart);
    CHECK(with_usart.valid);
    CHECK(with_usart.usart16910_hz == 64'000'000u);
    CHECK(with_usart.usart234578_hz == 80'000'000u);
    usart.kernel.usart16910 = UsartClockSource::Csi;
    CHECK(validateH723ClockPlan(usart).usart16910_hz == 4'000'000u);
    usart.kernel.usart234578 = UsartClockSource::Pll3Q;
    CHECK(validateH723ClockPlan(usart).error == ClockError::InvalidKernelClock);

    // The selector values are the RCC field encodings.
    static_assert(static_cast<uint8_t>(Spi123ClockSource::Pll2P) == 1u);
    static_assert(static_cast<uint8_t>(Spi123ClockSource::PerCk) == 4u);
    static_assert(static_cast<uint8_t>(Spi45ClockSource::Pll2Q) == 1u);
    static_assert(static_cast<uint8_t>(Spi45ClockSource::Hse) == 5u);
    static_assert(static_cast<uint8_t>(I2c1235ClockSource::Csi) == 3u);
    static_assert(static_cast<uint8_t>(UsartClockSource::Pll3Q) == 2u);
    static_assert(static_cast<uint8_t>(UsartClockSource::Csi) == 4u);
}

TEST_CASE("stm32_boot: the third consecutive early failure holds in recovery") {
    stm32_boot::HandoffBlock block{};
    stm32_boot::initEmptyHandoff(block, 0);
    CHECK_FALSE(stm32_boot::countStartupFailure(block, false));
    for (uint32_t n = 1; n <= stm32_boot::kEarlyFailureLimit; ++n) {
        stm32_boot::markStartupPending(block);
        stm32_boot::HandoffBlock copied{};
        REQUIRE(stm32_boot::decodeHandoff(block, copied));
        block = copied;
        CHECK(stm32_boot::countStartupFailure(block, true) == (n == stm32_boot::kEarlyFailureLimit));
        CHECK(block.early_failures == n);
        CHECK(stm32_boot::validateHandoff(block));
    }
    CHECK_FALSE(stm32_boot::countStartupFailure(block, false));
    stm32_boot::markStartupPending(block);
    CHECK_FALSE(stm32_boot::countStartupFailure(block, true));
    stm32_boot::markStartupPending(block);
    stm32_boot::markStartupHealthy(block);
    CHECK_FALSE(stm32_boot::countStartupFailure(block, true));
    CHECK(block.early_failures == 0);
}

TEST_CASE("stm32_boot: clock samples extend across an unhandled TIM6 wrap") {
    using stm32_boot::extendedTimerUs;
    CHECK(extendedTimerUs(0, 65535, false) == 65535);
    CHECK(extendedTimerUs(0, 0, true) == 65536);
    CHECK(extendedTimerUs(1, 1, false) == 65537);
    CHECK(extendedTimerUs(65536, 0, false) == (int64_t{1} << 32));
    CHECK_FALSE(overflowDeltaMissedWrap(480u * 65536u, 480u * 65536u));
    CHECK_FALSE(overflowDeltaMissedWrap(480u * 65536u + 5000u, 480u * 65536u));
    CHECK(overflowDeltaMissedWrap(2u * 480u * 65536u, 480u * 65536u));
    CHECK_FALSE(overflowDeltaMissedWrap(1000u, 0u));
}

TEST_CASE("stm32_boot: pure boot policy handles consecutive faults, hangs, mixed failures, and idempotence") {
    HandoffBlock block{};
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00020001u};
    constexpr ResetCause kFaultReset{.pin_reset = true, .software_reset = true, .raw_rsr = 0x01000001u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04000001u};
    constexpr ResetCause kPinReset{.pin_reset = true, .raw_rsr = 0x00400000u};

    // Cold boot launches app with healthy heartbeat.
    CHECK(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
    auto dec = evaluateLoaderBoot(block, kPor, true);
    CHECK(dec.launch_app);
    CHECK_FALSE(dec.hold_recovery);
    CHECK(block.early_pending == 1u);
    CHECK(block.early_failures == 0u);
    CHECK(block.boot_seq == 1u);
    CHECK(appBootLedCode(block) == LedCode::HealthyHeartbeat);

    // Three consecutive early faults hold on the third with UsageFault LED.
    for (uint32_t attempt = 1u; attempt <= 3u; ++attempt) {
        recordFaultCrash(block, {.reason = CrashReason::UsageFault, .pc = 0x08021000u + attempt});
        CHECK(evaluateEarlyBoot(block, true, kFaultReset, false) == EarlyBootAction::Continue);
        dec = evaluateLoaderBoot(block, kFaultReset, true);
        CHECK(block.early_failures == attempt);
        if (attempt < 3u) {
            CHECK(dec.launch_app);
            CHECK_FALSE(dec.hold_recovery);
            CHECK(appBootLedCode(block) == LedCode::CrashUsageFault);
        } else {
            CHECK_FALSE(dec.launch_app);
            CHECK(dec.hold_recovery);
            CHECK(dec.recovery_led == LedCode::CrashUsageFault);
        }
    }

    // Reprocessing the already-consumed failure (early_pending == 0) does not double-increment.
    const uint32_t seq_before = block.boot_seq;
    dec = evaluateLoaderBoot(block, kFaultReset, true);
    CHECK_FALSE(dec.launch_app);
    CHECK(dec.hold_recovery);
    CHECK(block.early_failures == 3u);
    CHECK(block.boot_seq == seq_before);

    // Physical NRST from recovery clears the guard, preserves crash history, and launches app cleanly.
    CHECK(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(block, kPinReset, true);
    CHECK(dec.launch_app);
    CHECK_FALSE(dec.hold_recovery);
    CHECK(block.early_failures == 0u);
    CHECK(appBootLedCode(block) == LedCode::HealthyHeartbeat);
    CrashInfo retained{};
    CHECK(readCrash(block, retained));
    CHECK(retained.reason == CrashReason::UsageFault);
    CHECK(retained.pc == 0x08021003u);

    // Three consecutive hangs/watchdog resets hold on the third with Watchdog LED.
    for (uint32_t attempt = 1u; attempt <= 3u; ++attempt) {
        CHECK(evaluateEarlyBoot(block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
        dec = evaluateLoaderBoot(block, kWatchdogReset, true);
        CHECK(block.early_failures == attempt);
        if (attempt < 3u) {
            CHECK(dec.launch_app);
            CHECK(appBootLedCode(block) == LedCode::CrashWatchdog);
        } else {
            CHECK(dec.hold_recovery);
            CHECK(dec.recovery_led == LedCode::CrashWatchdog);
        }
    }

    // Mixed fault + watchdog failures hold on the third failure.
    CHECK(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(block, kPinReset, true);
    REQUIRE(dec.launch_app);

    recordFaultCrash(block, {.reason = CrashReason::BusFault, .pc = 0x08022222u});
    CHECK(evaluateEarlyBoot(block, true, kFaultReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(block, kFaultReset, true);
    CHECK(dec.launch_app);
    CHECK(block.early_failures == 1u);

    CHECK(evaluateEarlyBoot(block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(block, kWatchdogReset, true);
    CHECK(dec.launch_app);
    CHECK(block.early_failures == 2u);

    recordFaultCrash(block, {.reason = CrashReason::MemManage, .pc = 0x08023333u});
    CHECK(evaluateEarlyBoot(block, true, kFaultReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(block, kFaultReset, true);
    CHECK_FALSE(dec.launch_app);
    CHECK(dec.hold_recovery);
    CHECK(dec.recovery_led == LedCode::CrashMemManage);
}

TEST_CASE("stm32_boot: pure boot policy handles K1 DFU, BOOT0 ROM-Go, intentional reboot, and supervisor watchdog") {
    HandoffBlock block{};
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00020001u};
    constexpr ResetCause kSoftReset{.pin_reset = true, .software_reset = true, .raw_rsr = 0x01000001u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04000001u};

    // Put loader into recovery hold with a retained HardFault.
    CHECK(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
    REQUIRE(evaluateLoaderBoot(block, kPor, true).launch_app);
    for (int i = 0; i < 3; ++i) {
        recordFaultCrash(block, {.reason = CrashReason::HardFault, .pc = 0x08024444u});
        REQUIRE(evaluateEarlyBoot(block, true, kSoftReset, false) == EarlyBootAction::Continue);
        (void)evaluateLoaderBoot(block, kSoftReset, true);
    }
    REQUIRE(block.early_failures == 3u);

    // K1 DFU from recovery clears the guard, enters ROM DFU, and preserves crash history.
    HandoffBlock dfu_block = block;
    prepareDfuRequest(dfu_block);
    CHECK(evaluateEarlyBoot(dfu_block, true, kSoftReset, false) == EarlyBootAction::EnterRomDfu);
    CHECK(dfu_block.early_failures == 0u);
    CrashInfo crash{};
    CHECK(readCrash(dfu_block, crash));
    CHECK(crash.reason == CrashReason::HardFault);

    // BOOT0 DFU followed by programmer Go (-s 0x08000000): entered_without_reset == true
    // requests NormalizeReset and next SFTRSTF launches replacement app cleanly.
    CHECK(evaluateEarlyBoot(block, true, kPor, true) == EarlyBootAction::NormalizeReset);
    CHECK(block.reset_intent == static_cast<uint32_t>(ResetIntent::RomGoNormalize));
    HandoffBlock held_block{};
    CHECK(evaluateEarlyBoot(held_block, false, kPor, false) == EarlyBootAction::Continue);
    REQUIRE(evaluateLoaderBoot(held_block, kPor, true).launch_app);
    for (int i = 0; i < 3; ++i) {
        recordFaultCrash(held_block, {.reason = CrashReason::UsageFault, .pc = 0x08025555u});
        REQUIRE(evaluateEarlyBoot(held_block, true, kSoftReset, false) == EarlyBootAction::Continue);
        (void)evaluateLoaderBoot(held_block, kSoftReset, true);
    }
    REQUIRE(held_block.early_failures == 3u);
    CHECK(evaluateEarlyBoot(held_block, true, kSoftReset, true) == EarlyBootAction::NormalizeReset);
    CHECK(evaluateEarlyBoot(held_block, true, kSoftReset, false) == EarlyBootAction::Continue);
    auto dec = evaluateLoaderBoot(held_block, kSoftReset, true);
    CHECK(dec.launch_app);
    CHECK_FALSE(dec.hold_recovery);
    CHECK(held_block.early_failures == 0u);
    CHECK(appBootLedCode(held_block) == LedCode::HealthyHeartbeat);
    CHECK(readCrash(held_block, crash));
    CHECK(crash.reason == CrashReason::UsageFault);

    // Healthy startup followed by intentional reboot preserves historical crash without showing fault LED.
    markStartupHealthy(held_block);
    prepareIntentionalReboot(held_block, true);
    CHECK(evaluateEarlyBoot(held_block, true, kSoftReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(held_block, kSoftReset, true);
    CHECK(dec.launch_app);
    CHECK(held_block.early_failures == 0u);
    CHECK(appBootLedCode(held_block) == LedCode::HealthyHeartbeat);
    CHECK(readCrash(held_block, crash));
    CHECK(crash.reason == CrashReason::UsageFault);

    // Watchdog reset without a current-boot record synthesizes CrashReason::Watchdog.
    markStartupHealthy(held_block);
    CHECK(evaluateEarlyBoot(held_block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(held_block, kWatchdogReset, true);
    CHECK(dec.launch_app);
    CHECK(readCrash(held_block, crash));
    CHECK(crash.reason == CrashReason::Watchdog);

    // Watchdog reset with matching current-boot supervisor record preserves it.
    recordCrash(held_block, {.reason = CrashReason::Assert, .pc = 0x08029999u, .extra = 0x4C494E4Bu});
    CHECK(evaluateEarlyBoot(held_block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
    dec = evaluateLoaderBoot(held_block, kWatchdogReset, true);
    CHECK(dec.launch_app);
    CHECK(readCrash(held_block, crash));
    CHECK(crash.reason == CrashReason::Assert);
    CHECK(crash.pc == 0x08029999u);
    CHECK(crash.extra == 0x4C494E4Bu);
}

TEST_CASE("stm32_boot: handoff v5 keeps the crashed image's ELF SHA and migrates v4 records") {
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00A00000u};
    constexpr ResetCause kFaultReset{.pin_reset = true, .software_reset = true, .raw_rsr = 0x01400000u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04400000u};
    ElfDigest elf{};
    for (size_t i = 0; i < elf.size(); ++i) {
        elf[i] = static_cast<uint8_t>(0xA0u + i);
    }

    // A v4 record with a crash migrates with its fields intact and a zero ELF SHA.
    HandoffBlock block{};
    initEmptyHandoff(block, 0u);
    upgradeHandoffToNamedWatchdog(block);
    block.boot_seq = 7u;
    refreshHandoffCrc(block);
    recordSupervisorWatchdog(block, WatchdogName{'l', 'o', 'o', 'p', '1'});
    block.bench_starve = 0x5354u;
    refreshHandoffCrc(block);
    REQUIRE(block.version == kHandoffNamedWatchdogVersion);
    CHECK(readCrashElf(block) == ElfDigest{});
    upgradeHandoffToCrashIdentity(block);
    REQUIRE(validateHandoff(block));
    CHECK(block.version == kHandoffCrashIdentityVersion);
    CHECK(block.size == kHandoffCrashIdentitySize);
    CHECK(block.bench_starve == 0x5354u);
    CHECK(block.crash_boot_seq == 7u);
    CHECK(readWatchdogName(block)[0] == 'l');
    CHECK(readCrashElf(block) == ElfDigest{});

    // A v5 block survives decode with the size it declares.
    HandoffBlock decoded{};
    REQUIRE(decodeHandoff(block, decoded));
    CHECK(decoded.version == kHandoffCrashIdentityVersion);
    HandoffBlock truncated = block;
    truncated.size = kHandoffNamedWatchdogSize;
    refreshHandoffCrc(truncated);
    CHECK_FALSE(validateHandoff(truncated));

    // Each launch clears the published SHA; a fault records the published one.
    HandoffBlock fresh{};
    CHECK(evaluateEarlyBoot(fresh, false, kPor, false) == EarlyBootAction::Continue);
    REQUIRE(evaluateLoaderBoot(fresh, kPor, true).launch_app);
    CHECK(fresh.version == kHandoffBootPolicyVersion); // the loader never upgrades it
    setAppElf(fresh, elf);
    CHECK(fresh.version == kHandoffCrashIdentityVersion);
    recordFaultCrash(fresh, {.reason = CrashReason::BusFault, .pc = 0x08031000u});
    CHECK(readCrashElf(fresh) == elf);
    REQUIRE(evaluateEarlyBoot(fresh, true, kFaultReset, false) == EarlyBootAction::Continue);
    REQUIRE(evaluateLoaderBoot(fresh, kFaultReset, true).launch_app);
    CHECK(readCrashElf(fresh) == elf); // the crash keeps its image across the next launch
    for (auto word : fresh.app_elf) {
        CHECK(word == 0u);
    }

    // A watchdog before the new image publishes its SHA records zero, never the old one.
    REQUIRE(evaluateEarlyBoot(fresh, true, kWatchdogReset, false) == EarlyBootAction::Continue);
    REQUIRE(evaluateLoaderBoot(fresh, kWatchdogReset, true).launch_app);
    CrashInfo crash{};
    REQUIRE(readCrash(fresh, crash));
    CHECK(crash.reason == CrashReason::Watchdog);
    CHECK(readCrashElf(fresh) == ElfDigest{});

    // The supervisor's named watchdog keeps the publishing image's SHA.
    setAppElf(fresh, elf);
    recordSupervisorWatchdog(fresh, WatchdogName{'d', 'i', 'a', 'g'});
    CHECK(readCrashElf(fresh) == elf);
    clearCrash(fresh);
    CHECK(readCrashElf(fresh) == ElfDigest{});
}

TEST_CASE("stm32_boot: an image the loader changed starts with a clear startup guard") {
    HandoffBlock block{};
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00020001u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04000001u};

    CHECK(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
    CHECK(evaluateLoaderBoot(block, kPor, true).launch_app);
    // Two early watchdog resets of the old image.
    for (uint32_t attempt = 1u; attempt <= 2u; ++attempt) {
        CHECK(evaluateEarlyBoot(block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
        CHECK(evaluateLoaderBoot(block, kWatchdogReset, true).launch_app);
        CHECK(block.early_failures == attempt);
    }

    // The next watchdog reset would hold, but the loader installs a new image first.
    CHECK(evaluateEarlyBoot(block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
    clearStartupGuard(block);
    CHECK(validateHandoff(block));
    CHECK(block.early_failures == 0u);
    CHECK(block.early_pending == 0u);
    const auto dec = evaluateLoaderBoot(block, kWatchdogReset, true);
    CHECK(dec.launch_app);
    CHECK_FALSE(dec.hold_recovery);
    CHECK(block.early_failures == 0u);
    CHECK(block.early_pending == 1u);
}

TEST_CASE("stm32_boot: the loader skips an update engine that faults two boots in a row") {
    HandoffBlock block{};
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00020001u};
    constexpr ResetCause kFaultReset{.pin_reset = true, .software_reset = true, .raw_rsr = 0x01000001u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04000001u};
    constexpr ResetCause kPinReset{.pin_reset = true, .raw_rsr = 0x00400000u};

    CHECK(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
    CHECK(beginLoaderEngine(block, kPor));
    CHECK(validateHandoff(block));
    CHECK((block.boot_flags & kBootFlagLoaderEngine) != 0u);

    SUBCASE("an engine that returns clears its mark, and a later reset runs it") {
        endLoaderEngine(block);
        CHECK(validateHandoff(block));
        CHECK((block.boot_flags & (kBootFlagLoaderEngine | kBootFlagEngineFaultMask)) == 0u);
        CHECK(beginLoaderEngine(block, kFaultReset));
        CHECK(beginLoaderEngine(block, kFaultReset) == true);  // The first cut-short boot counts one.
        endLoaderEngine(block);
        CHECK(beginLoaderEngine(block, kWatchdogReset));
    }

    SUBCASE("two cut-short boots hold, and the boot after the hold runs it again") {
        // The fault handler reset the MCU with the mark still set.
        CHECK(beginLoaderEngine(block, kFaultReset));
        CHECK(beginLoaderEngine(block, kWatchdogReset) == false);
        CHECK(validateHandoff(block));
        CHECK((block.boot_flags & kBootFlagLoaderEngine) == 0u);
        // The hold reset by a watchdog or a reflash: the mark is clear, so it runs.
        CHECK(beginLoaderEngine(block, kWatchdogReset));
        endLoaderEngine(block);
        CHECK((block.boot_flags & kBootFlagEngineFaultMask) == 0u);
    }

    SUBCASE("a pin reset or power-on retries an engine that was cut short") {
        CHECK(beginLoaderEngine(block, kFaultReset));
        CHECK(beginLoaderEngine(block, kPinReset));
        CHECK(beginLoaderEngine(block, kFaultReset));
        CHECK(beginLoaderEngine(block, kPor));
    }

    SUBCASE("the startup guard and crash flags are untouched") {
        block.boot_flags |= kBootFlagCurrentBootCrashed;
        block.early_failures = 2u;
        refreshHandoffCrc(block);
        CHECK(beginLoaderEngine(block, kFaultReset));
        endLoaderEngine(block);
        CHECK((block.boot_flags & kBootFlagCurrentBootCrashed) != 0u);
        CHECK(block.early_failures == 2u);
    }
}

TEST_CASE("stm32_boot: a double pin reset out of a loader hold requests ROM DFU (multi_controller/D-150)") {
    HandoffBlock block{};
    constexpr ResetCause kPor{.por_or_bor = true, .pin_reset = true, .raw_rsr = 0x00020001u};
    constexpr ResetCause kSoftReset{.pin_reset = true, .software_reset = true, .raw_rsr = 0x01400000u};
    constexpr ResetCause kWatchdogReset{.pin_reset = true, .watchdog_reset = true, .raw_rsr = 0x04400000u};
    constexpr ResetCause kPinReset{.pin_reset = true, .raw_rsr = 0x00400000u};
    constexpr ResetCause kWindowWatchdog{.pin_reset = true, .other_reset = true, .raw_rsr = 0x10400000u};
    constexpr ResetCause kLowPower{.pin_reset = true, .other_reset = true, .raw_rsr = 0x40400000u};
    static_assert(isExternalPinReset(kPinReset));
    static_assert(!isExternalPinReset(kPor) && !isExternalPinReset(kSoftReset) &&
                  !isExternalPinReset(kWatchdogReset) && !isExternalPinReset(kWindowWatchdog) &&
                  !isExternalPinReset(kLowPower));
    static_assert((kBootFlagLoaderHold & (kBootFlagCurrentBootCrashed | kBootFlagNamedWatchdog |
                                          kBootFlagLoaderEngine | kBootFlagEngineFaultMask)) == 0u);
    static_assert((kBootFlagDfuWindow & (kBootFlagLoaderHold | kBootFlagEngineFaultMask)) == 0u);

    // A loader with no valid app holds.
    REQUIRE(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
    CHECK_FALSE(openDfuWindow(block, kPor));
    CHECK_FALSE(evaluateLoaderBoot(block, kPor, false).launch_app);
    markLoaderHold(block);
    CHECK(validateHandoff(block));
    CHECK((block.boot_flags & kBootFlagLoaderHold) != 0u);

    SUBCASE("one pin reset shows the window, then retries as before") {
        block.early_failures = kEarlyFailureLimit;  // the 3-failure hold
        refreshHandoffCrc(block);
        REQUIRE(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
        CHECK(openDfuWindow(block, kPinReset));
        CHECK(validateHandoff(block));
        CHECK((block.boot_flags & kBootFlagDfuWindow) != 0u);
        CHECK((block.boot_flags & kBootFlagLoaderHold) == 0u);
        closeDfuWindow(block);
        CHECK(validateHandoff(block));
        CHECK((block.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);
        // The loader then runs as for any pin reset: the startup guard clears and a valid app launches.
        const auto retry = evaluateLoaderBoot(block, kPinReset, true);
        CHECK(retry.launch_app);
        CHECK(block.early_failures == 0u);
        // A later pin reset (after the window, the loader running normally) is an ordinary reset.
        CHECK(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
        CHECK_FALSE(openDfuWindow(block, kPinReset));
    }

    SUBCASE("a second pin reset inside the window jumps to ROM DFU, keeping crash history") {
        block.early_failures = kEarlyFailureLimit;
        refreshHandoffCrc(block);
        recordCrash(block, {.reason = CrashReason::UsageFault});
        REQUIRE(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
        REQUIRE(openDfuWindow(block, kPinReset));
        // The second NRST arrives before closeDfuWindow().
        CHECK(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::EnterRomDfu);
        CHECK(validateHandoff(block));
        CHECK((block.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);
        CHECK(block.early_failures == 0u);
        CrashInfo crash{};
        CHECK(readCrash(block, crash));
        CHECK(crash.reason == CrashReason::UsageFault);
        // ROM DFU's Go re-enters the loader without a reset; nothing is left armed.
        CHECK(evaluateEarlyBoot(block, true, kPinReset, true) == EarlyBootAction::NormalizeReset);
        CHECK_FALSE(openDfuWindow(block, kSoftReset));
    }

    SUBCASE("power-on, software, watchdog (IWDG and WWDG) and low-power resets ignore both marks") {
        for (const auto& cause : {kSoftReset, kWatchdogReset, kWindowWatchdog, kLowPower}) {
            CAPTURE(cause.raw_rsr);
            HandoffBlock held = block;
            REQUIRE(evaluateEarlyBoot(held, true, cause, false) == EarlyBootAction::Continue);
            CHECK_FALSE(openDfuWindow(held, cause));
            CHECK((held.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);

            HandoffBlock windowed = block;
            REQUIRE(evaluateEarlyBoot(windowed, true, kPinReset, false) == EarlyBootAction::Continue);
            REQUIRE(openDfuWindow(windowed, kPinReset));
            CHECK(evaluateEarlyBoot(windowed, true, cause, false) == EarlyBootAction::Continue);
            CHECK((windowed.boot_flags & kBootFlagDfuWindow) == 0u);
        }
        REQUIRE(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
        REQUIRE(openDfuWindow(block, kPinReset));
        CHECK(evaluateEarlyBoot(block, false, kPor, false) == EarlyBootAction::Continue);
        CHECK((block.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);
    }

    SUBCASE("a stale or torn mark is ignored") {
        REQUIRE(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
        REQUIRE(openDfuWindow(block, kPinReset));
        HandoffBlock torn = block;
        torn.boot_flags ^= 1u << 30;  // Word written without its CRC: the block is rejected.
        CHECK_FALSE(validateHandoff(torn));
        HandoffBlock fresh{};
        CHECK(evaluateEarlyBoot(fresh, false, kPinReset, false) == EarlyBootAction::Continue);
        CHECK((fresh.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);
        // The window outlives one boot at most: a pin reset after a boot that never closed it
        // (the window mark already consumed by evaluateEarlyBoot) only retries.
        REQUIRE(evaluateEarlyBoot(block, true, kWatchdogReset, false) == EarlyBootAction::Continue);
        CHECK(evaluateEarlyBoot(block, true, kPinReset, false) == EarlyBootAction::Continue);
    }

    SUBCASE("K1's DFU request clears both marks") {
        prepareDfuRequest(block);
        CHECK((block.boot_flags & (kBootFlagDfuWindow | kBootFlagLoaderHold)) == 0u);
        CHECK(evaluateEarlyBoot(block, true, kSoftReset, false) == EarlyBootAction::EnterRomDfu);
    }
}
