#pragma once

// vdev as a device of an older core version (--core-version, distribution/D-44). The current core runs,
// and this rewrites the frames between it and the socket. It covers what an update uses: GET_INFO, the
// OTA family, DISARM, REBOOT and the diag events. Other replies get the older version number and keep
// the current layout, because no host asks an older device for them.
// Pure logic. host/test/test_vdev_link.cpp checks it with the frames of the real firmware.

#include <cstdint>
#include <span>
#include <vector>

namespace vdev
{

class OlderCore
{
public:
    /// Throws std::runtime_error for a version that it doesn't know.
    explicit OlderCore(unsigned version);
    uint8_t version() const { return m_core; }

    /// A whole frame from the client, changed in place to what the current core reads. A request of any
    /// other version becomes one that the core refuses.
    void toDevice(std::span<uint8_t> frame) const;
    /// What the client gets for a whole frame of the current core. Never longer.
    std::vector<uint8_t> fromDevice(std::span<const uint8_t> frame) const;

private:
    uint8_t m_core = 0, m_diag = 0;
};

} // namespace vdev
