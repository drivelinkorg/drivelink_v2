// diag::native::restart(): what a reset does to a board's diagnostics, for a process that boots several times.

#include "diag_reporter_rig.hpp"

using namespace diag_reporter_test;

namespace {
void countCall(void *calls, diag::Code) { ++*static_cast<int *>(calls); }
} // namespace

TEST_CASE("Diagnostics restart: nothing of the last boot is listed, queued, latched or blocking ARM")
{
    int disarms = 0;
    {
        Rig last;
        diag::setDisarmHandler(&disarms, countCall);
        last.startAndBoot();
        last.hold();
        // As much as a reset can cut off: queued, latched and counted, none of it sent.
        for (uint32_t i = 0; i < 20; ++i) { diag::report(kRecord, 1, i, 0); }
        diag::raise(kBlocking, 0);
        for (size_t i = 0; i < kInstanceSlots; ++i) { diag::count(kCounter, 1, static_cast<uint8_t>(i)); }
        diag::raise(kDisarming, 200); // finds no slot
        diag::setCounterPeriodMs(200);
        diag::setPollMs(10);
        CHECK(diag::blocksArm());
        CHECK(diag::disarmsActive());
        CHECK(disarms == 1);
        // The boot ends without the clean-up of ~Rig(), which takes the handler out.
        g_gate.open();
        last.reporter.reset();
        diag::setDisarmHandler(&disarms, countCall);
        diag::report(kRecord, 1, 0, 0);
        diag::raise(kDisarming, 1);
        disarms = 0;
        diag::native::restart();
        CHECK(diag::counterPeriodMs() == 1000);
        CHECK(diag::pollMs() == 20);
        CHECK_FALSE(diag::blocksArm());
        CHECK_FALSE(diag::disarmsActive());
        CHECK(diag::activeErrorCount() == 0);
        diag::raise(kDisarming);
        CHECK(disarms == 0); // the last boot's core is gone
    }
    Rig next;
    CHECK_FALSE(diag::blocksArm());
    next.startAndBoot();
    CHECK(next.quiet());
    CHECK(next.entries().empty());
    Rig::advanceMs(60000);
    CHECK(next.quiet()); // no counter delta either
}

TEST_CASE("Diagnostics restart: the instance slots are free again")
{
    Rig last;
    for (int boot = 0; boot < 3; ++boot) {
        CAPTURE(boot);
        diag::native::restart();
        // Other instances each time, so one that kept its slot would leave too few.
        for (size_t i = 0; i < kInstanceSlots; ++i) { diag::count(kCounter, 1, static_cast<uint8_t>(i + 10U * boot)); }
        const auto &table = diag::detail::table();
        CHECK(table.read(codes::diag::kRecordDropped.slot).count == 0);
        diag::count(kCounter, 1, 254);
        CHECK(table.read(codes::diag::kRecordDropped.slot).count == 1);
    }
}
