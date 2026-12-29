#include "doctest.h"

#include "stm32_nor/w25q64.hpp"
#include "stm32_nor/error_code.hpp"
#include "stm32_nor/partition.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace {

using namespace stm32_nor;

class FakeTransport final : public Transport {
public:
    FakeTransport() { flash.fill(0xffu); }

    Result transfer(const Command& cmd, std::span<const uint8_t> tx,
                    std::span<uint8_t> rx) override
    {
        if (cmd.opcode != 0x05u) {
            commands.push_back(cmd);
        }
        switch (cmd.opcode) {
        case 0x05:
            if (fail_status) {
                return Result::Io;
            }
            if (time_us < busy_until) {  // not the reads before a write starts
                time_us += stall_next_poll_us;  // the caller's task was preempted before this one
                stall_next_poll_us = 0;
            }
            rx[0] = static_cast<uint8_t>(sr1 | (time_us < busy_until ? 1u : 0u));
            break;
        case 0x35:
            rx[0] = sr2;
            break;
        case 0x9f:
            std::copy(id.begin(), id.end(), rx.begin());
            break;
        case 0x04:
            sr1 &= 0xfdu;
            break;
        case 0x06:
            if (!reject_wren) {
                sr1 |= 2u;
            }
            break;
        case 0x50:
            volatile_enable = true;
            break;
        case 0x01:
            REQUIRE(volatile_enable);
            REQUIRE((sr1 & 2u) == 0);
            REQUIRE(tx.size() == 2);
            if (!reject_status_write) {
                sr1 = tx[0];
                sr2 = tx[1];
            }
            volatile_enable = false;
            break;
        case 0x03:
        case 0x6b:
            CHECK(cmd.has_address);
            CHECK(cmd.quad_data == (cmd.opcode == 0x6b));
            CHECK(cmd.dummy_cycles == (cmd.opcode == 0x6b ? 8 : 0));
            REQUIRE(cmd.address + rx.size() <= flash.size());
            std::copy_n(flash.begin() + cmd.address, rx.size(), rx.begin());
            break;
        case 0x32:
            REQUIRE(cmd.has_address);
            REQUIRE(cmd.quad_data);
            REQUIRE((sr1 & 2u) != 0);
            REQUIRE(cmd.address + tx.size() <= flash.size());
            REQUIRE(cmd.address % W25q64::kPageSize + tx.size() <= W25q64::kPageSize);
            if (!protected_sector) {
                for (size_t i = 0; i < tx.size(); ++i) {
                    flash[cmd.address + i] &= tx[i];
                }
            }
            sr1 &= 0xfdu;
            if (operation_failed) {
                sr2 |= 4;
            }
            busy_until = time_us + 3'000;
            break;
        case 0x20:
            REQUIRE(cmd.has_address);
            REQUIRE_FALSE(cmd.quad_data);
            REQUIRE((sr1 & 2u) != 0);
            REQUIRE(cmd.address % W25q64::kSectorSize == 0);
            REQUIRE(cmd.address + W25q64::kSectorSize <= flash.size());
            if (!protected_sector) {
                std::fill_n(flash.begin() + cmd.address, W25q64::kSectorSize, 0xffu);
            }
            sr1 &= 0xfdu;
            if (operation_failed) {
                sr2 |= 4;
            }
            busy_until = time_us + erase_us;
            break;
        default:
            return Result::Io;
        }
        return Result::Ok;
    }

    uint64_t nowUs() const override { return time_us; }
    void waitUs(uint32_t minimum_us) override { time_us += minimum_us; }

    size_t count(uint8_t opcode) const
    {
        return static_cast<size_t>(std::count_if(commands.begin(), commands.end(),
            [opcode](const Command& cmd) { return cmd.opcode == opcode; }));
    }

    std::array<uint8_t, 2 * W25q64::kSectorSize> flash{};
    std::array<uint8_t, 3> id{0xefu, 0x40u, 0x17u};
    std::vector<Command> commands;
    uint64_t time_us = 0;
    uint64_t busy_until = 0;
    uint64_t stall_next_poll_us = 0;
    uint64_t erase_us = 400'000;
    uint8_t sr1 = 0;
    uint8_t sr2 = 0;
    bool volatile_enable = false;
    bool reject_wren = false;
    bool reject_status_write = false;
    bool fail_status = false;
    bool protected_sector = false;
    bool operation_failed = false;
};

}  // namespace

TEST_CASE("W25Q64 uses the shared JV/FV volatile quad enable sequence")
{
    FakeTransport transport;
    transport.sr1 = 0x42u;
    transport.sr2 = 0x20u;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    REQUIRE(transport.commands.size() == 6);
    CHECK(transport.commands[1].opcode == 0x04);
    CHECK(transport.commands[3].opcode == 0x50);
    CHECK(transport.commands[4].opcode == 0x01);
    CHECK(transport.sr1 == 0x40);
    CHECK(transport.sr2 == 0x22);
    CHECK(transport.count(0x06) == 0);
    REQUIRE(nor.probe() == Result::Ok);
    CHECK(transport.count(0x01) == 1);
}

TEST_CASE("W25Q64 probe refuses unexpected ID, transport errors and failed QE readback")
{
    FakeTransport transport;
    W25q64 nor(transport);
    transport.id[2] = 0x18;
    REQUIRE(nor.probe() == Result::UnsupportedDevice);
    CHECK(transport.count(0x01) == 0);

    transport.id[2] = 0x17;
    transport.fail_status = true;
    CHECK(nor.probe() == Result::Io);
    transport.fail_status = false;
    transport.reject_status_write = true;
    CHECK(nor.probe() == Result::VerifyFailed);
    CHECK(nor.eraseSector(0) == Result::NotReady);
    CHECK(transport.count(0x20) == 0);
}

TEST_CASE("W25Q64 probe accepts the documented WeAct flash variants")
{
    for (const auto id : {std::array<uint8_t, 3>{0xef, 0x70, 0x17},
                          std::array<uint8_t, 3>{0x85, 0x20, 0x17}}) {
        FakeTransport transport;
        transport.id = id;
        W25q64 nor(transport);
        CHECK(nor.probe() == Result::Ok);
        CHECK(transport.count(0x06) == 0);
        CHECK(transport.count(0x50) == 1);
        CHECK(transport.count(0x01) == 1);
    }
}

TEST_CASE("W25Q64 probe waits for an interrupted erase with a finite timeout")
{
    FakeTransport transport;
    W25q64 nor(transport);
    transport.busy_until = 400'000;
    REQUIRE(nor.probe() == Result::Ok);
    CHECK(transport.nowUs() >= 400'000);
    transport.busy_until = transport.nowUs() + 5'000'000;
    transport.commands.clear();
    CHECK(nor.probe() == Result::Timeout);
    CHECK(transport.nowUs() < 1'000'000);
    CHECK(transport.commands.empty());
}

TEST_CASE("W25Q64 counts a finished program or erase whose status poll came after the timeout")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    const std::array<uint8_t, 4> data{0x12u, 0x34u, 0x56u, 0x78u};
    // The page program takes 3 ms; its first status poll comes 20 ms later, past the 5 ms timeout.
    transport.stall_next_poll_us = 20'000;
    CHECK(nor.program(0, data) == Result::Ok);
    CHECK(std::equal(data.begin(), data.end(), transport.flash.begin()));
    // The same for a sector erase polled past its 500 ms timeout.
    transport.stall_next_poll_us = 600'000;
    CHECK(nor.eraseSector(0) == Result::Ok);
    CHECK(transport.flash[0] == 0xffu);
    // A flash still busy at the timeout is still a timeout.
    transport.erase_us = 5'000'000;
    const auto start = transport.nowUs();
    CHECK(nor.eraseSector(W25q64::kSectorSize) == Result::Timeout);
    CHECK(transport.nowUs() - start >= 500'000);
    CHECK(transport.nowUs() - start < 600'000);
}

TEST_CASE("W25Q64 splits page programs and verifies data on both read paths")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    const std::array<uint8_t, 4> data{0x5au, 0x96u, 0x00u, 0x12u};
    REQUIRE(nor.program(254, data) == Result::Ok);
    CHECK(transport.count(0x32) == 2);
    std::array<uint8_t, 4> actual{};
    REQUIRE(nor.read(254, actual) == Result::Ok);
    CHECK(actual == data);
    REQUIRE(nor.readSingle(254, actual) == Result::Ok);
    CHECK(actual == data);

    CHECK(nor.program(254, std::array<uint8_t, 1>{0xff}) == Result::WriteRejected);
    CHECK(nor.program(254, std::array<uint8_t, 1>{0x00}) == Result::WriteRejected);
    CHECK(nor.program(254, std::array<uint8_t, 1>{0x5a}) == Result::Ok);
    CHECK(transport.count(0x32) == 2);
    REQUIRE(nor.eraseSector(0) == Result::Ok);
    REQUIRE(nor.read(254, actual) == Result::Ok);
    CHECK(actual == std::array<uint8_t, 4>{0xffu, 0xffu, 0xffu, 0xffu});
}

TEST_CASE("W25Q64 rejects invalid ranges before issuing commands")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    transport.commands.clear();
    std::array<uint8_t, 2> data{};
    CHECK(nor.program(W25q64::kCapacity - 1u, data) == Result::InvalidRange);
    CHECK(nor.read(0xffff'ffffu, data) == Result::InvalidRange);
    CHECK(nor.eraseSector(1) == Result::InvalidRange);
    CHECK(nor.eraseSector(W25q64::kCapacity) == Result::InvalidRange);
    CHECK(nor.read(W25q64::kCapacity, {}) == Result::Ok);
    CHECK(transport.commands.empty());
}

TEST_CASE("W25Q64 verifies write enable and detects ignored program and erase")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    transport.reject_wren = true;
    CHECK(nor.eraseSector(0) == Result::WriteRejected);
    CHECK(transport.count(0x20) == 0);
    transport.reject_wren = false;
    REQUIRE(nor.probe() == Result::Ok);
    transport.protected_sector = true;
    CHECK(nor.program(1, std::array<uint8_t, 1>{0x00}) == Result::VerifyFailed);
    REQUIRE(nor.probe() == Result::Ok);
    transport.flash[0] = 0x00;
    CHECK(nor.eraseSector(0) == Result::VerifyFailed);
}

TEST_CASE("NOR partition translates offsets and prevents writes across its boundaries")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    Partition part(nor, W25q64::kSectorSize, W25q64::kSectorSize);
    std::array<uint8_t, 2> data{};
    CHECK(part.program(W25q64::kSectorSize - 1, data) == Result::InvalidRange);
    CHECK(part.eraseSector(W25q64::kSectorSize) == Result::InvalidRange);
    CHECK(part.readSingle(UINT32_MAX, data) == Result::InvalidRange);
    REQUIRE(part.program(W25q64::kSectorSize - 2, data) == Result::Ok);
    CHECK(transport.flash.back() == 0);
    CHECK(transport.flash[W25q64::kSectorSize - 1] == 0xff);
}

TEST_CASE("Puya completion distinguishes EP_FAIL from successful read-back")
{
    FakeTransport transport;
    transport.id = {0x85, 0x20, 0x17};
    transport.sr2 = 4; // Previous command failure is historical at probe time.
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    REQUIRE(nor.verifyIdentity() == Result::Ok);
    transport.operation_failed = true;
    CHECK(nor.eraseSector(0) == Result::VerifyFailed); // Already reads as erased.
    CHECK_FALSE(nor.ready());
    REQUIRE(nor.probe() == Result::Ok);
    const std::array<uint8_t, 1> bytes{0x0f};
    CHECK(nor.program(0, bytes) == Result::VerifyFailed);
    CHECK(transport.flash[0] == 0x0f);
}

TEST_CASE("An identity change prevents treating an all-ones scan as blank")
{
    FakeTransport transport;
    W25q64 nor(transport);
    REQUIRE(nor.probe() == Result::Ok);
    transport.id.fill(0xff);
    CHECK(nor.verifyIdentity() == Result::VerifyFailed);
    CHECK_FALSE(nor.ready());
}

TEST_CASE("A NOR error code names the operation and result below littlefs's errors")
{
    // A probe keeps the -100 - result that kvInit() has always reported.
    CHECK(errorCode(Operation::Probe, Result::Timeout) == -105);
    CHECK(errorCode(Operation::Read, Result::Io) == -120);
    CHECK(errorCode(Operation::Program, Result::Timeout) == -137);
    CHECK(errorCode(Operation::Erase, Result::VerifyFailed) == -155);
    CHECK(errorCode(Operation::Verify, Result::VerifyFailed) == -171);
    // Distinct for every pair, and every one is below LFS_ERR_CORRUPT (-84).
    std::vector<int32_t> seen;
    for (uint8_t op = 0; op <= static_cast<uint8_t>(Operation::Verify); ++op) {
        for (uint8_t r = 1; r <= static_cast<uint8_t>(Result::VerifyFailed); ++r) {
            const auto code = errorCode(static_cast<Operation>(op), static_cast<Result>(r));
            CHECK(code < -84);
            CHECK(isErrorCode(code));
            CHECK(std::find(seen.begin(), seen.end(), code) == seen.end());
            seen.push_back(code);
        }
    }
    CHECK_FALSE(isErrorCode(-5));
    CHECK_FALSE(isErrorCode(-84));
    CHECK_FALSE(isErrorCode(-172));
}
