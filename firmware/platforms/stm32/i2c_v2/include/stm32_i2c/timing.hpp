#pragma once

#include <cstdint>

/// I2C v2 TIMINGR from the kernel clock and the requested SCL clock (pure,
/// host-testable). The formulas are RM0468's "I2C timings" section:
///
/// - tPRESC  = (PRESC + 1) x tI2CCLK
/// - tSCLDEL = (SCLDEL + 1) x tPRESC, at least tr(max) + tSU;DAT(min)
/// - tSDADEL = SDADEL x tPRESC (+ up to one tI2CCLK), between
///   tf(max) + tHD;DAT(min) - tAF(min) - 3 tI2CCLK and
///   tVD;DAT(max) - tr(max) - tAF(max) - 4 tI2CCLK (analog filter on, DNF = 0)
/// - tSCLL = (SCLL + 1) x tPRESC, at least tLOW(min)
/// - tSCLH = (SCLH + 1) x tPRESC, at least tHIGH(min)
/// - tSCL  = tSCLL + tSCLH + tSYNC1 + tSYNC2, where each tSYNC is at least
///   tAF(min) + 2 tI2CCLK (plus the bus's own rise or fall time).
///
/// The result never runs faster than requested: the SCL period is filled
/// assuming the fastest possible edges (tr = tf = 0), so a real bus with its
/// rise time runs a little slower. The low and high counts split the
/// period in the ratio of the mode's tLOW and tHIGH minima. The first
/// (finest) prescaler that satisfies every limit wins.
namespace stm32_i2c {

/// The I2C-bus specification limits (UM10204 Table 10) for one mode, in ns.
struct BusMode {
    uint32_t max_hz = 0;
    uint32_t t_low_min_ns = 0;
    uint32_t t_high_min_ns = 0;
    uint32_t t_su_dat_min_ns = 0;
    uint32_t t_vd_dat_max_ns = 0; ///< also the tHD;DAT limit the SDADEL window keeps
    uint32_t t_r_max_ns = 0;
    uint32_t t_f_max_ns = 0;
};

inline constexpr BusMode kStandardMode{100'000, 4700, 4000, 250, 3450, 1000, 300};
inline constexpr BusMode kFastMode{400'000, 1300, 600, 100, 900, 300, 300};
inline constexpr BusMode kFastModePlus{1'000'000, 500, 260, 50, 450, 120, 120};

/// The analog filter's delay range (DS13313 tAF), in ns.
inline constexpr uint32_t kAnalogFilterMinNs = 50;
inline constexpr uint32_t kAnalogFilterMaxNs = 260;

/// The mode an SCL clock falls in, or nullptr above 1 MHz or at 0.
const BusMode *busModeFor(uint32_t scl_hz) noexcept;

struct Timing {
    bool valid = false;
    uint32_t timingr = 0; ///< PRESC[31:28] SCLDEL[23:20] SDADEL[19:16] SCLH[15:8] SCLL[7:0]
    uint8_t presc = 0;
    uint8_t scldel = 0;
    uint8_t sdadel = 0;
    uint8_t sclh = 0;
    uint8_t scll = 0;
    /// The SCL clock with zero rise and fall time: the fastest the bus can
    /// run with this TIMINGR. Never above the request.
    uint32_t max_hz = 0;
};

/// TIMINGR for `scl_hz` from a `kernel_hz` I2C kernel clock. Invalid when
/// `scl_hz` is 0 or above 1 MHz, or no prescaler meets the limits (a
/// kernel clock too slow or too fast for the mode).
Timing i2cTiming(uint32_t kernel_hz, uint32_t scl_hz) noexcept;

} // namespace stm32_i2c
