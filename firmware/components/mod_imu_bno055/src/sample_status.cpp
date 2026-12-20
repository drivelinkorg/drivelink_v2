#include "mod_imu_bno055/sample_status.hpp"

#include <algorithm>

namespace mod_imu_bno055 {

void SampleStatus::age(int64_t now_us)
{
    age_us = last_sample_us < 0 ? UINT32_MAX : static_cast<uint32_t>(std::min<int64_t>(UINT32_MAX, std::max<int64_t>(0, now_us-last_sample_us)));
}

void SampleStatus::publish(bool is_valid, uint16_t availability, int64_t sample_us)
{
    valid = is_valid; available = availability; ++count; last_sample_us = sample_us; age_us = 0;
}

void SampleStatus::invalidate(int64_t now_us)
{
    valid = false;
    age(now_us);
}

void SampleStatus::readFailed(int64_t now_us, core_os::DiagCode code, uint8_t instance)
{
    invalidate(now_us);
    core_os::raiseDiag(code, instance);
}

void SampleStatus::readSucceeded(core_os::DiagCode code, uint8_t instance)
{
    core_os::clearDiag(code, instance);
}

} // namespace mod_imu_bno055
