#pragma once

// The app's link transport: the runtime's Transport over one of the F411's
// RTOS-free transports (SpiTransport, I2cTransport), timed by core_os's
// clock and waking the link task from the transport's interrupt.

#include <utility>

#include "core_os/clock.hpp"
#include "core_os/types.hpp"
#include "drivelink/aux_runtime/transport.hpp"
#include "transport_glue.hpp"

namespace aux_f411 {

template <typename Link>
class RuntimeTransport final : public drivelink::aux_runtime::Transport {
public:
    /// The transport's own constructor arguments (its pins, ...).
    template <typename... Args>
    explicit RuntimeTransport(Args &&...args) : m_link(std::forward<Args>(args)...)
    {
    }

    std::span<const drivelink::aux_runtime::NamedCounter> counters() const override { return m_link.counters(); }
    [[nodiscard]] core_os::Err start(drivelink::aux_common::LinkSlave &slave, drivelink::aux_runtime::Wake &wake) override
    {
        m_wake = &wake;
        return m_link.start(slave, LinkHooks{nowUs, ready, this});
    }
    void service(int64_t now_us) override { m_link.service(now_us); }
    void replyChanged(int64_t now_us) override { m_link.replyChanged(now_us); }

private:
    static int64_t nowUs() { return core_os::nowUs(); }
    static void ready(void *ctx) { static_cast<RuntimeTransport *>(ctx)->m_wake->fromIsr(); }

    drivelink::aux_runtime::Wake *m_wake = nullptr;
    Link m_link;
};

} // namespace aux_f411
