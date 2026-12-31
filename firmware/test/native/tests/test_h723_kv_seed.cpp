// The `kv` region that tools/renode_h723.py puts into the emulated NOR, read back as a boot reads it.
#include "doctest.h"

#include <algorithm>
#include <vector>

#include "core/link_settings.hpp"
#include "core_os/kv_store.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "kv_region.hpp"

namespace {

const auto &kBoard = drivelink::hwcaps::kBoardWeactMiniStm32h723;

} // namespace

TEST_CASE("h723 kv seed: a boot finds the UART link confirmed and no trial")
{
    REQUIRE(h723_kv_seed::seed());
    // Only the region's bytes go to the emulator, so the store is mounted again on a copy of them.
    const std::vector<uint8_t> file(h723_kv_seed::region().begin(), h723_kv_seed::region().end());
    std::ranges::fill(h723_kv_seed::region(), uint8_t{0});
    CHECK_FALSE(h723_kv_seed::mount());
    std::ranges::copy(file, h723_kv_seed::region().begin());
    REQUIRE(h723_kv_seed::mount());

    core_os::KvStore store;
    const auto records = core::linkstore::load(store, kBoard);
    CHECK(records.gen != 0); // a record, not the fallback for a missing one
    CHECK(records.state == core::linkstore::TrialState::None);
    CHECK(records.confirmed.uart());
    CHECK(core::linkValid(records.confirmed, kBoard));
    // The factory link of this board is USB, which the emulator doesn't have.
    core::LinkSettings factory = core::factoryLink(kBoard);
    CHECK_FALSE(factory.uart());
    factory.transport = drivelink::hwcaps::LinkTransport::Uart;
    CHECK(records.confirmed == factory);

    const auto boot = core::bootLink(store, false, kBoard);
    CHECK(boot.running == records.confirmed);
    CHECK_FALSE(boot.trial);
}
