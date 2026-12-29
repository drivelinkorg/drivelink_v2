#include "diag_restart.hpp"

#include <memory>

#include "diag.hpp"
#include "diag_internal.hpp"
#include "drivelink/protocol/gen/type_system.hpp"

namespace diag::native {

namespace {

namespace defs = drivelink::protocol::defs;

uint32_t defaultOf(uint16_t param) { return defs::findItem(defs::system::kDesc, param)->default_bits; }

} // namespace

void restart()
{
    init();
    setDisarmHandler(nullptr, nullptr);
    detail::QueuedEvent last;
    while (detail::peekEvent(last)) { detail::popEvent(); }
    // In place, because the functions of diag.cpp hold this very object.
    auto &table = detail::table();
    std::destroy_at(&table);
    std::construct_at(&table);
    setCounterPeriodMs(defaultOf(defs::system::kDiagCounterPeriodMs));
    setPollMs(defaultOf(defs::system::kDiagPollMs));
}

} // namespace diag::native
