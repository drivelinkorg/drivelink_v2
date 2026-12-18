#pragma once

#include <algorithm>
#include <optional>

#include "drivelink/aux_common/time.hpp"

namespace drivelink::aux_common {

/// Keep a one-shot wake timer aligned to the earliest closed-loop deadline
/// (ChannelBank::nextControlDeadline). `program(delay_us)` starts the timer
/// once after `delay_us` (at least 1) and returns false on a failure.
/// program(0) stops the timer. A failed operation leaves it untrusted, so
/// the independent poll wake retries even if there is no next deadline.
class ControlTimer {
public:
    template<class Program>
    bool update(std::optional<TimeUs> deadline, TimeUs now, Program program)
    {
        if (m_programmed && deadline == m_deadline) {
            return true;
        }
        const uint32_t delay = deadline ? std::max<uint32_t>(1U, sinceUs(*deadline, now)) : 0U;
        m_programmed = program(delay);
        m_deadline = deadline;
        return m_programmed;
    }

private:
    std::optional<TimeUs> m_deadline;
    bool m_programmed = true; // starts stopped
};

} // namespace drivelink::aux_common
