#pragma once
#include <cstdint>
#include <span>

// Fills `buf` with the bytes of a linear congruential generator; `state` carries
// the generator on to the next call. The fuzz rounds use it for repeatable noise.
inline void fillNoise(std::span<uint8_t> buf, uint32_t &state)
{
    for (auto &b : buf) {
        state = state * 1664525U + 1013904223U;
        b = static_cast<uint8_t>(state >> 24U);
    }
}
