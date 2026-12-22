#include "shared_region.hpp"

namespace {

constinit drivelink::aux_bootloader::SharedBlock s_shared __attribute__((section(".shared_block"), used));

} // namespace

drivelink::aux_bootloader::SharedBlock &aux_f411::sharedBlock() { return s_shared; }

uint16_t aux_f411::takeSessionId(const SessionNoise &noise)
{
    drivelink::aux_bootloader::SharedBlock &shared = sharedBlock();
    const uint16_t id = sessionId(previousSession(shared.session_magic, shared.last_session), noise);
    shared.last_session = id;
    shared.session_magic = kSessionMagic;
    return id;
}
