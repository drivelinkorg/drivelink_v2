#pragma once

#include <array>

#include "stm32_nor/w25q64.hpp"

namespace stm32_octospi {

struct Pin {
    uint8_t port;
    uint8_t number;
    uint8_t af;
};

class Indirect final : public stm32_nor::Transport {
public:
    using Clock = uint64_t (*)();
    using Delay = void (*)(uint32_t);

    Indirect(Clock clock, Delay delay) : m_clock(clock), m_delay(delay) {}
    Indirect(const Indirect&) = delete;
    Indirect& operator=(const Indirect&) = delete;

    // CLK, NCS, IO0, IO1, IO2, IO3 on OCTOSPIM port 1.
    bool start(const std::array<Pin, 6>& pins, uint8_t prescaler);
    bool running() const { return m_running; }
    stm32_nor::Result transfer(const stm32_nor::Command& cmd, std::span<const uint8_t> tx,
                               std::span<uint8_t> rx) override;
    uint64_t nowUs() const override { return m_clock(); }
    void waitUs(uint32_t minimum_us) override { m_delay(minimum_us); }

private:
    stm32_nor::Result recover(stm32_nor::Result error);
    Clock m_clock;
    Delay m_delay;
    bool m_running = false;
};

}  // namespace stm32_octospi
