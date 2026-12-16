// I2C v2 TIMINGR computation (see stm32_i2c/timing.hpp). Times are in
// picoseconds so a 120 MHz kernel clock (8333 ps) keeps its precision.
#include "stm32_i2c/timing.hpp"

namespace stm32_i2c {
namespace {

constexpr uint64_t kPsPerNs = 1000;
constexpr uint64_t kPsPerS = 1'000'000'000'000ULL;

constexpr uint64_t ceilDiv(uint64_t a, uint64_t b) noexcept { return (a + b - 1U) / b; }

} // namespace

const BusMode *busModeFor(uint32_t scl_hz) noexcept
{
    if (scl_hz == 0U) { return nullptr; }
    if (scl_hz <= kStandardMode.max_hz) { return &kStandardMode; }
    if (scl_hz <= kFastMode.max_hz) { return &kFastMode; }
    if (scl_hz <= kFastModePlus.max_hz) { return &kFastModePlus; }
    return nullptr;
}

Timing i2cTiming(uint32_t kernel_hz, uint32_t scl_hz) noexcept
{
    Timing out{};
    const BusMode *mode = busModeFor(scl_hz);
    if (mode == nullptr || kernel_hz == 0U) { return out; }

    // One kernel clock, rounded down and up: lower limits use the short one
    // and upper limits the long one, so rounding never breaks a limit.
    const uint64_t clk_lo = kPsPerS / kernel_hz;
    const uint64_t clk_hi = ceilDiv(kPsPerS, kernel_hz);
    const uint64_t af_min = kAnalogFilterMinNs * kPsPerNs;
    const uint64_t af_max = kAnalogFilterMaxNs * kPsPerNs;
    const uint64_t t_r = mode->t_r_max_ns * kPsPerNs;
    const uint64_t t_f = mode->t_f_max_ns * kPsPerNs;
    const uint64_t t_low = mode->t_low_min_ns * kPsPerNs;
    const uint64_t t_high = mode->t_high_min_ns * kPsPerNs;

    // RM0468: the kernel clock must be well above SCL (tI2CCLK < (tLOW -
    // tfilters) / 4 and < tHIGH).
    if (4U * clk_hi >= t_low - af_max || clk_hi >= t_high) { return out; }

    const uint64_t scldel_min = t_r + mode->t_su_dat_min_ns * kPsPerNs;
    const uint64_t hold_min = t_f + 0U; // tHD;DAT(min) = 0 for a master
    const int64_t sdadel_min = static_cast<int64_t>(hold_min) - static_cast<int64_t>(af_min) -
                               static_cast<int64_t>(3U * clk_lo);
    const int64_t sdadel_max = static_cast<int64_t>(mode->t_vd_dat_max_ns * kPsPerNs) -
                               static_cast<int64_t>(t_r) - static_cast<int64_t>(af_max) -
                               static_cast<int64_t>(4U * clk_hi);
    // The period with the fastest edges: tSCLL + tSCLH + 2 x (tAF + 2 tclk).
    const uint64_t period = ceilDiv(kPsPerS, scl_hz);
    const uint64_t sync_min = 2U * (af_min + 2U * clk_lo);

    for (uint32_t presc = 0; presc <= 15U; ++presc) {
        const uint64_t tp_lo = (presc + 1U) * clk_lo;
        const uint64_t tp_hi = (presc + 1U) * clk_hi;

        const uint64_t scldel = ceilDiv(scldel_min, tp_lo); // SCLDEL + 1
        if (scldel < 1U || scldel > 16U) { continue; }

        const uint64_t sdadel = sdadel_min <= 0 ? 0U : ceilDiv(static_cast<uint64_t>(sdadel_min), tp_lo);
        if (sdadel > 15U || static_cast<int64_t>(sdadel * tp_hi + clk_hi) > sdadel_max) { continue; }

        const uint64_t low_min = ceilDiv(t_low, tp_lo);   // SCLL + 1
        const uint64_t high_min = ceilDiv(t_high, tp_lo); // SCLH + 1
        const uint64_t total = period > sync_min ? ceilDiv(period - sync_min, tp_lo) : 0U;
        uint64_t low = (total * mode->t_low_min_ns) / (mode->t_low_min_ns + mode->t_high_min_ns);
        if (low < low_min) { low = low_min; }
        uint64_t high = total > low ? total - low : 0U;
        if (high < high_min) { high = high_min; }
        if (low > 256U || high > 256U) { continue; }

        out.valid = true;
        out.presc = static_cast<uint8_t>(presc);
        out.scldel = static_cast<uint8_t>(scldel - 1U);
        out.sdadel = static_cast<uint8_t>(sdadel);
        out.scll = static_cast<uint8_t>(low - 1U);
        out.sclh = static_cast<uint8_t>(high - 1U);
        out.timingr = (static_cast<uint32_t>(out.presc) << 28U) | (static_cast<uint32_t>(out.scldel) << 20U) |
                      (static_cast<uint32_t>(out.sdadel) << 16U) | (static_cast<uint32_t>(out.sclh) << 8U) |
                      out.scll;
        const uint64_t fastest = (low + high) * tp_lo + sync_min;
        out.max_hz = static_cast<uint32_t>(kPsPerS / fastest);
        return out;
    }
    return out;
}

} // namespace stm32_i2c
