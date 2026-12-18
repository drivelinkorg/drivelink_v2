// The exchange-start estimates: the SPI NSS edge ring and the I2C start from
// bit times.

#include <array>
#include <cstdint>

#include "doctest.h"

#include "drivelink/aux_common/exchange_start.hpp"

using namespace drivelink::aux_common;

TEST_CASE("exchange start, SPI: the exchange starts at the latest NSS edge at or before its end")
{
    std::array<int64_t, 4> ring{};
    int64_t out = -1;
    CHECK_FALSE(latestEdgeAtOrBefore(ring, 0, 100, out));

    // Pushes 0..5 at times 10, 20, ... 60: the ring keeps 30..60.
    for (uint32_t i = 0; i < 6; ++i) {
        ring[i % ring.size()] = static_cast<int64_t>(10 * (i + 1));
    }
    CHECK(latestEdgeAtOrBefore(ring, 6, 100, out));
    CHECK(out == 60);
    CHECK(latestEdgeAtOrBefore(ring, 6, 55, out));
    CHECK(out == 50);
    CHECK(latestEdgeAtOrBefore(ring, 6, 50, out)); // at the end itself
    CHECK(out == 50);
    CHECK(latestEdgeAtOrBefore(ring, 6, 30, out));
    CHECK(out == 30);
    out = -1;
    CHECK_FALSE(latestEdgeAtOrBefore(ring, 6, 25, out)); // 20 has left the ring
    CHECK(out == -1);
    // An edge with no transfer (the master clocked while no reply was
    // queued) is skipped by time, not by count.
    CHECK(latestEdgeAtOrBefore(ring, 6, 45, out));
    CHECK(out == 40);
}

TEST_CASE("exchange start, I2C: exchange start from the first request byte, with the fallback")
{
    // 29-byte request at 400 kHz: a byte time is 22.5 µs.
    CHECK(i2cByteTimesUs(1, 400000) == 22);
    CHECK(i2cByteTimesUs(2, 400000) == 45);
    CHECK(i2cByteTimesUs(29, 400000) == 652);
    CHECK(i2cByteTimesUs(31, 400000) == 697);

    I2cStartInput in;
    in.request_bytes = 29;
    in.clock_hz = 400000;
    in.first_byte_us = 10045; // START at 10000
    in.have_first_byte = true;
    in.match_us = 10045 + 652;
    I2cStart s = i2cExchangeStart(in);
    CHECK(s.from_first_byte);
    CHECK(s.start_us == 10000);

    // A slower real clock (6 %) still passes the check.
    in.match_us = 10045 + 691;
    CHECK(i2cExchangeStart(in).from_first_byte);
    // 25 % either way is the limit.
    in.match_us = 10045 + 489; // 652 * 0.75 = 489
    CHECK(i2cExchangeStart(in).from_first_byte);
    in.match_us = 10045 + 488;
    CHECK_FALSE(i2cExchangeStart(in).from_first_byte);
    in.match_us = 10045 + 815; // 652 * 1.25 = 815
    CHECK(i2cExchangeStart(in).from_first_byte);
    in.match_us = 10045 + 816;
    s = i2cExchangeStart(in);
    CHECK_FALSE(s.from_first_byte);
    CHECK(s.start_us == 10045 + 816 - 697); // the match minus 31 byte times

    // A stale first byte (from before a bus fault) falls back.
    in.first_byte_us = 2000;
    in.match_us = 10045 + 652;
    s = i2cExchangeStart(in);
    CHECK_FALSE(s.from_first_byte);
    CHECK(s.start_us == 10045 + 652 - 697);
    // A first byte after the match, or none at all, too.
    in.first_byte_us = 20000;
    CHECK_FALSE(i2cExchangeStart(in).from_first_byte);
    in.first_byte_us = 10045;
    in.have_first_byte = false;
    CHECK_FALSE(i2cExchangeStart(in).from_first_byte);
    // No clock or an empty request can't be judged.
    in.have_first_byte = true;
    in.clock_hz = 0;
    CHECK_FALSE(i2cExchangeStart(in).from_first_byte);
}
