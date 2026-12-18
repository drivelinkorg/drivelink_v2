// The HELLO identity helpers: the version string and the per-boot session id.

#include <array>
#include <cstdint>

#include "doctest.h"

#include "drivelink/aux_common/identity.hpp"

using namespace drivelink::aux_common;

TEST_CASE("identity: version strings")
{
    Version v;
    CHECK(parseVersion("0.2.1", v));
    CHECK(v.major == 0);
    CHECK(v.minor == 2);
    CHECK(v.patch == 1);
    CHECK(parseVersion("12.34.56+gabc1234.dirty", v));
    CHECK(v.major == 12);
    CHECK(v.minor == 34);
    CHECK(v.patch == 56);
    CHECK(parseVersion("1.0.0-rc1", v));

    const Version keep = v;
    const std::array<const char *, 9> bad_versions{"", "1", "1.2", "1.2.", "1..3", "a.b.c", "1.2.3x", "1.2.65536",
                                                   nullptr};
    for (const char *bad : bad_versions) {
        CAPTURE(bad == nullptr ? "(null)" : bad);
        CHECK_FALSE(parseVersion(bad, v));
        CHECK(v.major == keep.major);
        CHECK(v.patch == keep.patch);
    }
}

TEST_CASE("identity: the session id changes every boot and is never 0")
{
    CHECK(nextSessionId(0, 0x00001234U) == 0x1234);
    CHECK(nextSessionId(0x1234, 0x56781234U) == 0x5678); // same as last boot: the high half
    CHECK(nextSessionId(0, 0x56780000U) == 0x5678);      // 0: the high half
    CHECK(nextSessionId(0x1234, 0x12341234U) == 0x1235); // both halves taken: step past
    CHECK(nextSessionId(0xFFFF, 0xFFFFFFFFU) == 1);      // wraps past 0
    CHECK(nextSessionId(0, 0) == 1);
    for (uint32_t r : {0U, 1U, 0xFFFFU, 0x10000U, 0xDEADBEEFU}) {
        for (uint16_t prev : {uint16_t{0}, uint16_t{1}, uint16_t{0xBEEF}, uint16_t{0xFFFF}}) {
            const uint16_t id = nextSessionId(prev, r);
            CHECK(id != 0);
            CHECK(id != prev);
        }
    }
}
