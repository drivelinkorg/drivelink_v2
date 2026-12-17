// The STM32 USART baud arithmetic and the driver's SPSC byte ring (pure).
#include "doctest.h"

#include <array>
#include <cstdint>
#include <vector>

#include "stm32_usart/ring.hpp"
#include "stm32_usart/usart_math.hpp"

using stm32_usart::usartBaud;

TEST_CASE("stm32_usart: every link rate on the H723's 120 MHz kernel clock")
{
    struct Case {
        uint32_t baud;
        uint32_t brr;
    };
    // The link.baud rates (115200 .. 3 Mbaud) at PCLK1/PCLK2, the reset selectors.
    constexpr std::array<Case, 8> kCases{{{115'200, 1042},
                                          {230'400, 521},
                                          {460'800, 260},
                                          {921'600, 130},
                                          {1'000'000, 120},
                                          {1'500'000, 80},
                                          {2'000'000, 60},
                                          {3'000'000, 40}}};
    for (const Case &c : kCases) {
        CAPTURE(c.baud);
        const auto s = usartBaud(120'000'000, c.baud);
        CHECK(s.ok);
        CHECK(s.brr == c.brr);
        CHECK(s.error_ppm < 2'000U); // every one under 0.2%
    }
    static_assert(usartBaud(120'000'000, 921'600).error_ppm == 1'600U); // 130 vs 130.21
    static_assert(usartBaud(120'000'000, 3'000'000).error_ppm == 0U);
    static_assert(usartBaud(120'000'000, 3'000'000).actual_baud == 3'000'000U);
}

TEST_CASE("stm32_usart: BRR range and the 2% limit")
{
    static_assert(usartBaud(120'000'000, 7'500'000).ok);        // BRR 16, the least
    static_assert(!usartBaud(120'000'000, 8'000'000).ok);       // BRR 15
    static_assert(!usartBaud(120'000'000, 1'200).ok);           // BRR 100000 > 0xFFFF
    static_assert(usartBaud(120'000'000, 2'400).brr == 50'000U);
    static_assert(!usartBaud(0, 115'200).ok);
    static_assert(!usartBaud(120'000'000, 0).ok);
    // CSI (4 MHz) at 230400: BRR 17, 2.12% fast: refused. At 115200: 0.47%.
    static_assert(usartBaud(4'000'000, 230'400).brr == 17U);
    static_assert(usartBaud(4'000'000, 230'400).error_ppm > stm32_usart::kMaxBaudErrorPpm);
    static_assert(!usartBaud(4'000'000, 230'400).ok);
    static_assert(usartBaud(4'000'000, 115'200).ok);
    // HSI (64 MHz) at 3 Mbaud: BRR 21, 1.56% slow (21 x 3M = 63M of 64M): within the limit.
    static_assert(usartBaud(64'000'000, 3'000'000).ok);
    static_assert(usartBaud(64'000'000, 3'000'000).error_ppm == 15'625U);
}

TEST_CASE("stm32_usart: the ring keeps order across the wrap and takes all or nothing")
{
    stm32_usart::Ring<8> ring;
    CHECK(ring.empty());
    CHECK(ring.space() == 8U);
    uint8_t b = 0;
    CHECK_FALSE(ring.pop(b));
    for (uint8_t i = 0; i < 8; ++i) {
        CHECK(ring.push(i));
    }
    CHECK_FALSE(ring.push(8));
    CHECK(ring.space() == 0U);
    std::array<uint8_t, 5> out{};
    CHECK(ring.pop(out) == 5U);
    CHECK(out == std::array<uint8_t, 5>{0, 1, 2, 3, 4});
    const std::vector<uint8_t> more{10, 11, 12, 13, 14, 15};
    CHECK_FALSE(ring.pushAll(more)); // 5 free
    CHECK(ring.size() == 3U);
    CHECK(ring.pushAll(std::span<const uint8_t>(more).first(5)));
    std::array<uint8_t, 16> all{};
    CHECK(ring.pop(all) == 8U);
    CHECK(std::vector<uint8_t>(all.begin(), all.begin() + 8) == std::vector<uint8_t>{5, 6, 7, 10, 11, 12, 13, 14});
    CHECK(ring.empty());
    // Many wraps.
    for (int round = 0; round < 1000; ++round) {
        CHECK(ring.push(static_cast<uint8_t>(round)));
        CHECK(ring.pop(b));
        CHECK(b == static_cast<uint8_t>(round));
    }
    ring.push(1);
    ring.reset();
    CHECK(ring.empty());
}
