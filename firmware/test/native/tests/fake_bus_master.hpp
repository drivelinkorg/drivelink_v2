#pragma once

#include <array>
#include <optional>
#include <vector>

#include "bus_master/i2c_clear.hpp"
#include "bus_master/i2c.hpp"
#include "core_os/types.hpp"

namespace fake_bus_master {

inline constexpr core_os::Err kAborted = 1;
inline constexpr core_os::Err kTimeout = 2;
inline constexpr core_os::Err kDriverError = 3;
inline constexpr core_os::Err kUnavailablePort = 4;
inline constexpr std::array<uint8_t, 4> kSpiReply{4, 3, 2, 1};
inline constexpr uint8_t kI2cReplyByte = 0x42;
inline constexpr int64_t kI2cCallUs = 1'000;

/// The BOOT0 output of the open bus.
struct Boot0State {
    uint8_t pin = 0xFF; ///< 0xFF while none is driven
    bool high = false;
};

struct SpiState {
    uint8_t unit = 0xFF; ///< the unit the last open named
    bool pending = false;
    bool ready = false;
    std::optional<int64_t> edge_us;
    unsigned polls = 0;
    unsigned close_errors = 0;
    uint32_t dma_errors = 0;
    std::optional<uint32_t> actual_hz;        ///< the clock an open runs at; without it the requested one
    bool closed_pending = false;
    uint32_t max_hz = 0;                      ///< the last transfer's limit, 0 for none
    std::vector<uint8_t> tx;                  ///< and its bytes
};

enum class I2cOperation { Open, Close, Add, Remove, Clear };

struct I2cCall {
    I2cOperation operation;
    uint8_t address = 0;
    bool operator==(const I2cCall &) const = default;
};

struct I2cState {
    std::vector<I2cCall> calls;
    core_os::Err transfer_error = core_os::kOk;
    unsigned remove_errors = 0;
    bus_master::I2cDriverCounts transfer_counts{};
    uint8_t low_lines = 0;
    uint8_t low_after_transfer = 0;
    bus_master::I2cClearResult clear_result{};
    uint32_t slept_ms = 0;                ///< bus_master::sleepMs() total
    uint8_t opened_unit = 0xFF;           ///< the unit, SDA and SCL of the last open
    uint8_t opened_sda = 0xFF;
    uint8_t opened_scl = 0xFF;
    uint32_t added_hz = 0;                ///< the clock of the last add
    uint16_t timeout_ms = 0;              ///< requested timeout of the last transfer
    core_os::Err (*transfer)(uint8_t, std::span<const uint8_t>, std::span<uint8_t>) = nullptr;
    void (*sleep)(uint32_t) = nullptr;
    std::vector<std::vector<uint8_t>> writes; ///< the TX of each transfer
    size_t rx_len = 0;                        ///< the RX length of the last one
};

extern Boot0State boot0;
extern SpiState spi;
extern I2cState i2c;

} // namespace fake_bus_master
