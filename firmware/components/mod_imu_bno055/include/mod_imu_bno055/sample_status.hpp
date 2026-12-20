#pragma once

#include <cstdint>

#include "core_os/diag_sink.hpp"

namespace mod_imu_bno055 {

// The model-independent state of an IMU's published sample (imu_i2c D-26):
// validity, age, count and availability bits, each bound to its signal by
// the owning State. I2 moves it into mod_imu_i2c.
struct SampleStatus {
    bool valid = false;
    uint32_t age_us = UINT32_MAX, count = 0;
    uint16_t available = 0;
    int64_t last_sample_us = -1;

    /// Age at `now_us`: UINT32_MAX before the first sample, otherwise the
    /// time since the last one, saturated to 0..UINT32_MAX.
    void age(int64_t now_us);
    /// A complete sample timestamped `sample_us`: one more count, age 0.
    void publish(bool is_valid, uint16_t availability, int64_t sample_us);
    /// The sample stops being valid; its age keeps advancing.
    void invalidate(int64_t now_us);
    /// A failed read: invalidate and raise the read-failure diagnostic.
    void readFailed(int64_t now_us, core_os::DiagCode code, uint8_t instance);
    /// A successful read clears the read-failure diagnostic.
    static void readSucceeded(core_os::DiagCode code, uint8_t instance);
    /// A read's sample time: the midpoint of the read interval.
    static int64_t readMidpointUs(int64_t before_us, int64_t after_us)
    {
        return before_us + (after_us - before_us) / 2;
    }
};

} // namespace mod_imu_bno055
