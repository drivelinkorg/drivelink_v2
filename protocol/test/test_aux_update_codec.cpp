#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "drivelink/protocol/aux_update_codec.hpp"

namespace p = drivelink::protocol;
namespace au = drivelink::protocol::aux_update;
namespace defs = drivelink::protocol::defs;

namespace {

au::Begin sampleBegin(std::string_view name = "f411_i2c_100khz")
{
    au::Begin b;
    b.node = {0x48, 3};
    b.size = 0x00012A30;
    for (size_t i = 0; i < b.sha256.size(); ++i) {
        b.sha256[i] = static_cast<uint8_t>(0x20 + i);
    }
    b.target = {2, 0x0304, {}};
    std::copy(name.begin(), name.end(), b.target.name.begin());
    return b;
}

au::Status sampleStatus()
{
    au::Status s;
    s.state = defs::AuxUpdateState::Receiving;
    s.error = defs::AuxUpdateError::None;
    s.node = {0x48, 1};
    s.size = 70000;
    s.next_offset = 2048;
    s.programmed = 1020;
    s.free = 1020;
    s.chunk = au::kChunkBytes;
    s.erase_done = 3;
    s.erase_total = 5;
    s.hold_reason = 5;
    s.error_detail = 0x01020304;
    s.sha256.fill(0xA5);
    s.kind = defs::AuxUpdateKind::Recovery;
    return s;
}

template <size_t N>
std::array<uint8_t, N> bytesOf(const auto &value, auto write)
{
    std::array<uint8_t, N> bytes{};
    p::wire::Writer w(bytes.data(), bytes.size());
    write(w, value);
    CHECK(w.ok());
    CHECK(w.size() == N);
    return bytes;
}

/// One byte less or more than the body is refused, without a change to `out`.
template <size_t N>
void checkExactLength(const std::array<uint8_t, N> &bytes, auto read, auto &out)
{
    CHECK_FALSE(read(bytes, N - 1U, out));
    std::array<uint8_t, N + 1U> longer{};
    std::copy(bytes.begin(), bytes.end(), longer.begin());
    CHECK_FALSE(read(longer, longer.size(), out));
}

} // namespace

TEST_CASE("AuxUpdate BEGIN: layout, round trip, exact length and malformed input")
{
    const auto begin = sampleBegin();
    const auto bytes = bytesOf<au::kBeginBytes>(begin, au::writeBegin);
    CHECK(bytes[0] == 0x48);
    CHECK(bytes[1] == 3);
    CHECK(bytes[2] == 0x30);
    CHECK(bytes[6] == 0x20);
    CHECK(bytes[38] == 2);
    CHECK(bytes[39] == 0x04);
    CHECK(bytes[40] == 0x03);
    CHECK(bytes[41] == 'f');

    const auto read = [](const auto &data, size_t len, au::Begin &out) {
        p::wire::Reader r(data.data(), len);
        return au::readBegin(r, out);
    };
    au::Begin out;
    REQUIRE(read(bytes, bytes.size(), out));
    CHECK(out == begin);
    CHECK(out.target.imageName() == "f411_i2c_100khz");

    au::Begin untouched;
    checkExactLength(bytes, read, untouched);

    auto bad = bytes;
    std::fill_n(bad.begin() + 2, 4, uint8_t{0}); // size 0
    CHECK_FALSE(read(bad, bad.size(), untouched));
    bad = bytes;
    std::fill(bad.begin() + 41, bad.end(), uint8_t{0}); // no name
    CHECK_FALSE(read(bad, bad.size(), untouched));
    bad = bytes;
    bad[42] = 0; // bytes after the name's end
    CHECK_FALSE(read(bad, bad.size(), untouched));
    bad = bytes;
    bad[42] = ' ';
    CHECK_FALSE(read(bad, bad.size(), untouched));
    CHECK(untouched == au::Begin{});

    // A name that fills the field has no NUL.
    const auto full = sampleBegin("sixteen_byte_nam");
    REQUIRE(read(bytesOf<au::kBeginBytes>(full, au::writeBegin), au::kBeginBytes, out));
    CHECK(out.target.imageName().size() == p::kImageNameBytes);
}

TEST_CASE("AuxUpdate WRITE answer: round trip and exact length")
{
    const au::WriteAck ack{0x01020304, 0x0506};
    const auto bytes = bytesOf<au::kWriteAckBytes>(ack, au::writeWriteAck);
    CHECK(bytes == std::array<uint8_t, 6>{4, 3, 2, 1, 6, 5});
    au::WriteAck out;
    p::wire::Reader r(bytes.data(), bytes.size());
    REQUIRE(au::readWriteAck(r, out));
    CHECK(out == ack);
    p::wire::Reader short_r(bytes.data(), bytes.size() - 1U);
    CHECK_FALSE(au::readWriteAck(short_r, out));
}

TEST_CASE("AuxUpdate STATUS: round trip, exact length and malformed input")
{
    const auto status = sampleStatus();
    const auto bytes = bytesOf<au::kStatusBytes>(status, au::writeStatus);
    const auto read = [](const auto &data, size_t len, au::Status &out) {
        p::wire::Reader r(data.data(), len);
        return au::readStatus(r, out);
    };
    au::Status out;
    REQUIRE(read(bytes, bytes.size(), out));
    CHECK(out == status);
    CHECK(bytes[59] == 1); // the kind comes last

    au::Status untouched;
    checkExactLength(bytes, read, untouched);
    auto bad = bytes;
    bad[0] = 8; // no such state
    CHECK_FALSE(read(bad, bad.size(), untouched));
    bad = bytes;
    bad[1] = 13; // no such error
    CHECK_FALSE(read(bad, bad.size(), untouched));
    bad = bytes;
    bad[59] = 2; // no such kind
    CHECK_FALSE(read(bad, bad.size(), untouched));
    auto past = status;
    past.next_offset = past.size + 1U;
    CHECK_FALSE(read(bytesOf<au::kStatusBytes>(past, au::writeStatus), au::kStatusBytes, untouched));
    past = status;
    past.programmed = past.next_offset + 1U;
    CHECK_FALSE(read(bytesOf<au::kStatusBytes>(past, au::writeStatus), au::kStatusBytes, untouched));
    CHECK(untouched == au::Status{});
}

TEST_CASE("AuxUpdate: which states are active")
{
    using S = defs::AuxUpdateState;
    for (const S s : {S::Entering, S::Erasing, S::Receiving, S::Verifying, S::Starting}) {
        CHECK(au::isActive(s));
    }
    for (const S s : {S::Idle, S::Done, S::Error}) {
        CHECK_FALSE(au::isActive(s));
    }
}

TEST_CASE("AuxUpdate: the link an image name stands for")
{
    CHECK(au::imageLink("f411_spi") == au::ImageLink{false, 0});
    CHECK(au::imageLink("f411_i2c") == au::ImageLink{true, 400'000});
    CHECK(au::imageLink("f411_i2c_100khz") == au::ImageLink{true, 100'000});
    CHECK(au::imageLink("f411_boot_spi") == au::ImageLink{false, 0, true});
    CHECK(au::imageLink("f411_boot_i2c") == au::ImageLink{true, 0, true});
    // The ESP32-S3 aux has no bootloader to take an update, but its file says its bus (distribution/D-31).
    CHECK(au::imageLink("s3aux_spi") == au::ImageLink{false, 0});
    CHECK(au::imageLink("s3aux_i2c") == au::ImageLink{true, 400'000});
    CHECK(au::imageLink("s3aux_i2c_100khz") == au::ImageLink{true, 100'000});
    CHECK_FALSE(au::imageLink("s3aux_i2c_custom"));
    CHECK_FALSE(au::imageLink("f411_boot_i2c_100"));
    CHECK_FALSE(au::imageLink("f411_hang"));
    CHECK_FALSE(au::imageLink("_spi"));
    CHECK_FALSE(au::imageLink("stm32h723"));
    CHECK_FALSE(au::imageLink(""));
}

TEST_CASE("AuxUpdate: an update takes apps and a recovery takes bootloaders, each for its bus")
{
    using K = defs::AuxUpdateKind;
    const auto fits = [](std::string_view name, K kind, bool i2c, uint32_t hz) {
        const auto image = au::imageLink(name);
        REQUIRE(image);
        return image->fits(kind, i2c, hz);
    };
    CHECK(fits("f411_spi", K::Update, false, 10'000'000));
    CHECK(fits("f411_i2c", K::Update, true, 400'000));
    CHECK_FALSE(fits("f411_i2c", K::Update, true, 100'000));
    CHECK_FALSE(fits("f411_i2c", K::Update, false, 400'000));
    CHECK_FALSE(fits("f411_spi", K::Recovery, false, 10'000'000));
    CHECK(fits("f411_boot_spi", K::Recovery, false, 10'000'000));
    CHECK_FALSE(fits("f411_boot_spi", K::Recovery, true, 400'000));
    CHECK_FALSE(fits("f411_boot_spi", K::Update, false, 10'000'000));
    CHECK(fits("f411_boot_i2c", K::Recovery, true, 100'000));
    CHECK(fits("f411_boot_i2c", K::Recovery, true, 400'000));
}
