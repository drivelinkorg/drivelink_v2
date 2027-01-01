#include "rtos_native/clock_rule.hpp"

#include <algorithm>

namespace rtos_util::native {

int64_t ClockRule::limitUs(const ClockHolder &holder)
{
    return holder.m_in_body ? std::max(holder.m_body_us, holder.m_wait_us) : holder.m_next_us;
}

void ClockRule::runFrom(ClockHolder &holder, int64_t held_us)
{
    holder.m_hung_us = 0;
    holder.m_body_us = held_us + std::max(1U, holder.m_period_us / kBodyShare);
    if (holder.m_next_us > held_us) { holder.m_body_us = std::min(holder.m_body_us, holder.m_next_us); }
}

int64_t ClockRule::limitUs() const
{
    int64_t limit = INT64_MAX;
    for (const ClockHolder *h = m_first; h != nullptr; h = h->m_following) {
        if (!h->m_released) { limit = std::min(limit, limitUs(*h)); }
    }
    return limit;
}

int64_t ClockRule::now(int64_t pc_us, ClockHolder *body)
{
    // A limit can lie in the past, after a wait in a body or a release: time then stands still.
    m_last_us = std::max(m_last_us, std::min({free(pc_us), limitUs(), steadyLimitUs(pc_us)}));
    if (body == nullptr || !body->m_added || !body->m_in_body || body->m_released) { return m_last_us; }
    const bool holds = limitUs(*body) <= m_last_us && free(pc_us) > m_last_us;
    if (!holds) {
        body->m_reads = 0;
        return m_last_us;
    }
    body->m_reads = body->m_read_us == m_last_us ? body->m_reads + 1U : 1U;
    body->m_read_us = m_last_us;
    if (body->m_reads >= kSpinReads) {
        body->m_released = true;
        dropLag(pc_us, m_last_us);
        return now(pc_us);
    }
    return m_last_us;
}

int64_t ClockRule::steadyLimitUs(int64_t pc_us) const
{
    const int64_t since = std::max<int64_t>(0, pc_us - m_steady_pc_us);
    return m_steady && since < kSteadyUs ? m_steady_us + since : INT64_MAX;
}

void ClockRule::beginSteady(int64_t pc_us)
{
    m_steady_us = now(pc_us);
    m_steady_pc_us = pc_us;
    m_steady = true;
}

void ClockRule::dropLag(int64_t pc_us, int64_t held_us)
{
    m_behind_us += std::max<int64_t>(0, free(pc_us) - held_us - kCatchUpUs);
}

int64_t ClockRule::waitUs(int64_t pc_us, int64_t deadline_us, bool &held)
{
    held = false;
    if (now(pc_us) >= deadline_us) { return 0; }
    const int64_t left = deadline_us - free(pc_us);
    held = left <= 0;
    if (held) { lookAtBodies(pc_us); }
    if (!held) { return left; }
    const int64_t steady_left = deadline_us - steadyLimitUs(pc_us);
    return steady_left > 0 ? std::min(steady_left, kLookAgainUs) : kLookAgainUs;
}

void ClockRule::lookAtBodies(int64_t pc_us)
{
    const int64_t step = std::clamp<int64_t>(pc_us - m_look_us, 0, kLookCountsUs);
    m_look_us = std::max(m_look_us, pc_us);
    bool released = false;
    for (ClockHolder *h = m_first; h != nullptr; h = h->m_following) {
        if (!h->m_in_body || h->m_released || limitUs(*h) > m_last_us) { continue; }
        h->m_hung_us += step;
        h->m_released = h->m_hung_us >= kHungUs;
        released |= h->m_released;
    }
    if (released) { dropLag(pc_us, m_last_us); }
}

void ClockRule::start(ClockHolder &holder, int64_t pc_us, uint32_t period_us, bool holds)
{
    holder = {};
    holder.m_period_us = period_us;
    holder.m_next_us = now(pc_us) + period_us;
    holder.m_added = holds;
    if (holds) {
        holder.m_following = m_first;
        m_first = &holder;
    }
}

void ClockRule::stop(ClockHolder &holder, int64_t pc_us)
{
    if (!holder.m_added) { return; }
    const int64_t held = now(pc_us);
    ClockHolder **link = &m_first;
    while (*link != &holder) { link = &(*link)->m_following; }
    *link = holder.m_following;
    holder.m_added = false;
    dropLag(pc_us, held);
}

void ClockRule::restart(ClockHolder &holder, int64_t pc_us, uint32_t period_us)
{
    const int64_t held = now(pc_us);
    holder.m_period_us = period_us;
    holder.m_next_us = held + period_us;
    if (holder.m_added) { dropLag(pc_us, held); }
}

uint32_t ClockRule::begin(ClockHolder &holder, int64_t pc_us)
{
    const int64_t held = now(pc_us);
    if (held < holder.m_next_us) { return 0; }
    // Every deadline that went by. While the holder holds, that is one, unless its last body waited or stalled.
    const auto elapsed = static_cast<uint32_t>(1 + (held - holder.m_next_us) / holder.m_period_us);
    holder.m_next_us += static_cast<int64_t>(elapsed) * holder.m_period_us;
    holder.m_in_body = true;
    runFrom(holder, held);
    if (holder.m_added) { dropLag(pc_us, held); }
    return elapsed;
}

void ClockRule::end(ClockHolder &holder, int64_t pc_us)
{
    const int64_t held = now(pc_us); // it stands from here on, if the body went past its next deadline
    holder.m_in_body = false;
    holder.m_released = false;
    holder.m_reads = 0;
    if (holder.m_added) { dropLag(pc_us, held); }
}

void ClockRule::beginWait(ClockHolder &holder, int64_t pc_us, int64_t deadline_us)
{
    const int64_t held = now(pc_us);
    holder.m_wait_us = deadline_us;
    if (holder.m_added) { dropLag(pc_us, held); }
}

void ClockRule::endWait(ClockHolder &holder, int64_t pc_us)
{
    runFrom(holder, now(pc_us));
    holder.m_wait_us = 0;
}

} // namespace rtos_util::native
