#include "doctest.h"

#include "mod_bus/i2c_register_client.hpp"

#include <array>
#include <cstdint>
#include <vector>

// The shared I2C register client (imu_i2c/D-26) over a scripted I2cRegisters.

namespace {

struct Transfer {
    uint8_t address;
    std::vector<uint8_t> tx;
    size_t rx_bytes;
};

struct ScriptedRegisters final : mod_bus::I2cRegisters {
    core_os::Err attach_error = 0;
    bool recovers = false;
    unsigned attaches = 0, detaches = 0, recoveries = 0;
    uint8_t attached_address = 0, detached_address = 0;
    mod_bus::RegisterBudget attached_budget{};
    std::vector<Transfer> transfers;
    std::array<uint8_t, 4> reply{0xA0, 0xA1, 0xA2, 0xA3};
    std::vector<uint32_t> delays;

    core_os::Err attachRegisters(uint8_t address, mod_bus::RegisterBudget budget) override
    {
        ++attaches;
        attached_address = address;
        attached_budget = budget;
        return attach_error;
    }
    void setRegisterBudget(uint8_t, mod_bus::RegisterBudget) override {}
    void detachRegisters(uint8_t address) override
    {
        ++detaches;
        detached_address = address;
    }
    bool recoverStartupFault() override
    {
        ++recoveries;
        return recovers;
    }
    core_os::Err transferRegisters(uint8_t address, std::span<const uint8_t> tx, std::span<uint8_t> rx) override
    {
        transfers.push_back({address, {tx.begin(), tx.end()}, rx.size()});
        for (size_t i = 0; i < rx.size(); ++i) {
            rx[i] = reply[i % reply.size()];
        }
        return 0;
    }
    void delayMs(uint32_t ms) override { delays.push_back(ms); }
};

constexpr uint8_t kAddress = 0x28;
constexpr mod_bus::RegisterBudget kBudget{.transfers = 3, .bytes = 54};
constexpr uint32_t kBusStage = 2;

/// An init callback that fails the first `failures` calls at `stage`.
struct ScriptedInit {
    unsigned failures = 0, calls = 0;
    uint32_t stage = 3;
    core_os::Err error = -107;
    core_os::Err operator()(uint32_t &out_stage)
    {
        out_stage = stage;
        return calls++ < failures ? error : 0;
    }
};

/// A client bound to a scripted bus at `kAddress`.
struct ClientRig {
    ScriptedRegisters bus;
    mod_bus::I2cRegisterClient client;
    ClientRig() { client.bind(bus, kAddress); }

    /// The bus saw exactly one transfer, to `kAddress`, with this shape.
    void checkOneTransfer(const std::vector<uint8_t> &tx, size_t rx_bytes) const
    {
        REQUIRE(bus.transfers.size() == 1);
        CHECK(bus.transfers[0].address == kAddress);
        CHECK(bus.transfers[0].tx == tx);
        CHECK(bus.transfers[0].rx_bytes == rx_bytes);
    }
};

} // namespace

TEST_CASE("Register client start: an attach error reports the bus stage and runs no init")
{
    ScriptedRegisters bus;
    bus.attach_error = -5;
    ScriptedInit init;
    const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
    CHECK_FALSE(r);
    CHECK(r.err == -5);
    CHECK(r.stage == kBusStage);
    CHECK(init.calls == 0);
    CHECK(bus.detaches == 0);
    CHECK(bus.recoveries == 0);
}

TEST_CASE("Register client start: success attaches once with the requested budget")
{
    ScriptedRegisters bus;
    ScriptedInit init;
    const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
    CHECK(r);
    CHECK(r.err == 0);
    CHECK(bus.attaches == 1);
    CHECK(bus.attached_address == kAddress);
    CHECK((bus.attached_budget == kBudget));
    CHECK(init.calls == 1);
    CHECK(bus.recoveries == 0);
    CHECK(bus.detaches == 0);
}

TEST_CASE("Register client start: an init failure with recovery retries once")
{
    ScriptedRegisters bus;
    bus.recovers = true;

    SUBCASE("and the retry succeeds")
    {
        ScriptedInit init{.failures = 1};
        const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
        CHECK(r);
        CHECK(init.calls == 2);
        CHECK(bus.recoveries == 1);
        CHECK(bus.detaches == 0);
    }
    SUBCASE("and the retry fails, so it detaches")
    {
        ScriptedInit init{.failures = 2};
        const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
        CHECK_FALSE(r);
        CHECK(r.err == -107);
        CHECK(init.calls == 2);
        CHECK(bus.recoveries == 1);
        CHECK(bus.detaches == 1);
        CHECK(bus.detached_address == kAddress);
    }
}

TEST_CASE("Register client start: an init failure without recovery detaches without a retry")
{
    ScriptedRegisters bus;
    ScriptedInit init{.failures = 1};
    const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
    CHECK_FALSE(r);
    CHECK(init.calls == 1);
    CHECK(bus.recoveries == 1);
    CHECK(bus.detaches == 1);
    CHECK(bus.detached_address == kAddress);
}

TEST_CASE("Register client start: the stage init reports passes through")
{
    ScriptedRegisters bus;
    ScriptedInit init{.failures = 1, .stage = 4, .error = -9};
    const auto r = mod_bus::startRegisterClient(bus, kAddress, kBudget, kBusStage, init);
    CHECK(r.err == -9);
    CHECK(r.stage == 4);
}

TEST_CASE("Register client: a write carries the register byte first")
{
    ClientRig rig;
    const std::array<uint8_t, 2> payload{0x11, 0x22};
    CHECK(rig.client.write(0x3D, payload) == 0);
    rig.checkOneTransfer({0x3D, 0x11, 0x22}, 0);
}

TEST_CASE("Register client: a write takes up to 22 payload bytes")
{
    ClientRig rig;
    auto &bus = rig.bus;
    auto &client = rig.client;
    std::array<uint8_t, mod_bus::kMaxRegisterWriteBytes + 1> payload{};
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<uint8_t>(i + 1);
    }
    static_assert(mod_bus::kMaxRegisterWriteBytes == 22);

    CHECK(client.write(0x55, {payload.data(), 22}) == 0);
    REQUIRE(bus.transfers.size() == 1);
    CHECK(bus.transfers[0].tx.size() == 23);
    CHECK(bus.transfers[0].tx.front() == 0x55);
    CHECK(bus.transfers[0].tx.back() == 22);

    CHECK(client.write(0x55, payload) == -1);
    CHECK(client.write(0x55, {}) == -1);
    CHECK(bus.transfers.size() == 1); // the refused writes reached no bus
}

TEST_CASE("Register client: a read sends one select byte and reads after it")
{
    ClientRig rig;
    std::array<uint8_t, 3> out{};
    CHECK(rig.client.read(0x08, out) == 0);
    rig.checkOneTransfer({0x08}, 3);
    CHECK(out == std::array<uint8_t, 3>{0xA0, 0xA1, 0xA2});

    rig.client.delayMs(7);
    CHECK(rig.bus.delays == std::vector<uint32_t>{7});
}
