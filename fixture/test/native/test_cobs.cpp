#include "doctest.h"

#include "drivelink/fixture/cobs.hpp"

#include <array>
#include <cstdint>
#include <cstring>

using drivelink::fixture::CobsStreamCollector;
using drivelink::fixture::cobsDecode;
using drivelink::fixture::cobsEncode;
using drivelink::fixture::cobsMaxEncodedSize;

TEST_CASE("fixture COBS encode and decode round-trips")
{
    std::array<uint8_t, 64> enc{};
    std::array<uint8_t, 64> dec{};

    SUBCASE("empty input")
    {
        const size_t elen = cobsEncode(nullptr, 0, enc.data(), enc.size());
        REQUIRE(elen == 1);
        CHECK(enc[0] == 0x01);
        const size_t dlen = cobsDecode(enc.data(), elen, dec.data(), dec.size());
        CHECK(dlen == 0);
    }

    SUBCASE("single zero byte")
    {
        const uint8_t in[1] = {0x00};
        const size_t elen = cobsEncode(in, sizeof(in), enc.data(), enc.size());
        REQUIRE(elen == 2);
        CHECK(enc[0] == 0x01);
        CHECK(enc[1] == 0x01);
        const size_t dlen = cobsDecode(enc.data(), elen, dec.data(), dec.size());
        REQUIRE(dlen == 1);
        CHECK(dec[0] == 0x00);
    }

    SUBCASE("all zeros")
    {
        const uint8_t in[4] = {0x00, 0x00, 0x00, 0x00};
        const size_t elen = cobsEncode(in, sizeof(in), enc.data(), enc.size());
        REQUIRE(elen == 5);
        for (size_t i = 0; i < 5; ++i) {
            CHECK(enc[i] == 0x01);
        }
        const size_t dlen = cobsDecode(enc.data(), elen, dec.data(), dec.size());
        REQUIRE(dlen == sizeof(in));
        CHECK(std::memcmp(dec.data(), in, sizeof(in)) == 0);
    }

    SUBCASE("254 non-zero block boundary and 255-byte run")
    {
        std::array<uint8_t, 300> raw{};
        std::array<uint8_t, 310> encoded{};
        std::array<uint8_t, 300> decoded{};

        for (size_t len : {size_t{253}, size_t{254}, size_t{255}, size_t{300}}) {
            for (size_t i = 0; i < len; ++i) {
                raw[i] = static_cast<uint8_t>((i % 250U) + 1U);
            }
            const size_t elen = cobsEncode(raw.data(), len, encoded.data(), encoded.size());
            REQUIRE(elen > 0);
            REQUIRE(elen <= cobsMaxEncodedSize(len));
            for (size_t i = 0; i < elen; ++i) {
                CHECK(encoded[i] != 0x00);
            }
            const size_t dlen = cobsDecode(encoded.data(), elen, decoded.data(), decoded.size());
            REQUIRE(dlen == len);
            CHECK(std::memcmp(decoded.data(), raw.data(), len) == 0);
        }
    }

    SUBCASE("malformed COBS inputs return zero")
    {
        const uint8_t truncated[2] = {0x05, 0x11};
        CHECK(cobsDecode(truncated, sizeof(truncated), dec.data(), dec.size()) == 0);

        const uint8_t embedded_zero[2] = {0x02, 0x00};
        CHECK(cobsDecode(embedded_zero, sizeof(embedded_zero), dec.data(), dec.size()) == 0);

        const uint8_t zero_code[2] = {0x00, 0x11};
        CHECK(cobsDecode(zero_code, sizeof(zero_code), dec.data(), dec.size()) == 0);

        const uint8_t ok[2] = {0x02, 0x42};
        CHECK(cobsDecode(ok, sizeof(ok), dec.data(), 0) == 0);
        CHECK(cobsEncode(ok, sizeof(ok), enc.data(), 2) == 0);
    }
}

TEST_CASE("fixture COBS stream collector resyncs and rejects overflow")
{
    CobsStreamCollector<8> collector;
    using Res = CobsStreamCollector<8>::FeedResult;

    // Leading empty delimiters are ignored.
    CHECK(collector.feed(0x00) == Res::NeedMore);
    CHECK(collector.feed(0x00) == Res::NeedMore);

    // Valid 3-byte frame.
    CHECK(collector.feed(0x02) == Res::NeedMore);
    CHECK(collector.feed(0x41) == Res::NeedMore);
    CHECK(collector.feed(0x01) == Res::NeedMore);
    CHECK(collector.feed(0x00) == Res::FrameReady);
    REQUIRE(collector.frameSize() == 3);
    CHECK(collector.frameData()[0] == 0x02);
    CHECK(collector.frameData()[1] == 0x41);
    CHECK(collector.frameData()[2] == 0x01);

    // Overflow (> 8 encoded bytes before 0x00) reports Overflow on delimiter and recovers cleanly.
    for (int i = 0; i < 10; ++i) {
        CHECK(collector.feed(0x11) == Res::NeedMore);
    }
    CHECK(collector.feed(0x00) == Res::Overflow);

    // Next valid frame arrives cleanly after overflow recovery.
    CHECK(collector.feed(0x02) == Res::NeedMore);
    CHECK(collector.feed(0x99) == Res::NeedMore);
    CHECK(collector.feed(0x00) == Res::FrameReady);
    REQUIRE(collector.frameSize() == 2);
    CHECK(collector.frameData()[1] == 0x99);
}
