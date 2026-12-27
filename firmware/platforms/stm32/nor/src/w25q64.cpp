#include "stm32_nor/w25q64.hpp"

#include <algorithm>
#include <array>

namespace stm32_nor {
namespace {

constexpr uint8_t kReadSr1 = 0x05u;
constexpr uint8_t kReadSr2 = 0x35u;
constexpr uint8_t kBusy = 1u << 0;
constexpr uint8_t kWriteEnabled = 1u << 1;
constexpr uint8_t kQuadEnabled = 1u << 1;
constexpr uint8_t kSr1ConfigBits = 0xfcu;
// S10 is reserved on Winbond and EP_FAIL on Puya. S15 indicates suspend.
constexpr uint8_t kSr2ConfigBits = 0x7bu;
constexpr uint8_t kPuyaEraseProgramFail = 1u << 2;
constexpr uint8_t kSuspended = 1u << 7;
constexpr std::array<uint8_t, 3> kPuyaId{0x85u, 0x20u, 0x17u};
constexpr uint32_t kProgramTimeoutUs = 5'000;
constexpr uint32_t kEraseTimeoutUs = 500'000;
constexpr uint32_t kStatusTimeoutUs = 50'000;
constexpr uint32_t kStatusPollUs = 50;
constexpr std::array kSupportedIds{
    std::array<uint8_t, 3>{0xefu, 0x40u, 0x17u},  // Winbond FV/JV
    std::array<uint8_t, 3>{0xefu, 0x70u, 0x17u},  // Winbond JV-DTR in SDR mode
    kPuyaId,  // Puya PY25Q64HA
};

bool inRange(uint32_t offset, size_t length)
{
    return offset <= W25q64::kCapacity && length <= W25q64::kCapacity - offset;
}

}  // namespace

Result W25q64::readStatus(uint8_t opcode, uint8_t& status)
{
    return m_transport.transfer({opcode}, {}, {&status, 1});
}

Result W25q64::waitReady(uint32_t timeout_us, uint8_t& status)
{
    const auto start_us = m_transport.nowUs();
    for (;;) {
        const auto result = readStatus(kReadSr1, status);
        if (result != Result::Ok) {
            return result;
        }
        // A finished operation counts even when this poll came late: the caller's task may have been
        // preempted past the timeout while the flash completed.
        if ((status & kBusy) == 0) {
            return Result::Ok;
        }
        const auto elapsed = m_transport.nowUs() - start_us;
        if (elapsed >= timeout_us) {
            return Result::Timeout;
        }
        // Long erases can yield. Short page programs use a sub-tick poll.
        const uint32_t poll_us = timeout_us == kEraseTimeoutUs ? 1'000 : kStatusPollUs;
        m_transport.waitUs(static_cast<uint32_t>(std::min<uint64_t>(poll_us, timeout_us - elapsed)));
    }
}

Result W25q64::probe()
{
    m_ready = false;
    // Also covers Puya tVSL and Winbond's power-on write inhibit when the
    // loader reaches this function immediately after the rails stabilize.
    m_transport.waitUs(5'000);
    // The MCU can reset while the external flash is still erasing.
    uint8_t sr1 = 0;
    auto result = waitReady(kEraseTimeoutUs, sr1);
    if (result != Result::Ok) {
        return result;
    }

    std::array<uint8_t, 3> id{};
    result = m_transport.transfer({0x9fu}, {}, id);
    if (result != Result::Ok) {
        return result;
    }
    if (std::find(kSupportedIds.begin(), kSupportedIds.end(), id) == kSupportedIds.end()) {
        return Result::UnsupportedDevice;
    }

    if ((sr1 & kWriteEnabled) != 0) {
        result = m_transport.transfer({0x04u}, {}, {});  // WRDI
        if (result != Result::Ok) {
            return result;
        }
        result = readStatus(kReadSr1, sr1);
        if (result != Result::Ok) {
            return result;
        }
        if ((sr1 & kWriteEnabled) != 0) {
            return Result::WriteRejected;
        }
    }
    uint8_t sr2 = 0;
    result = readStatus(kReadSr2, sr2);
    if (result != Result::Ok) {
        return result;
    }
    if ((sr2 & kSuspended) != 0) {
        return Result::NotReady;
    }
    if ((sr2 & kQuadEnabled) == 0) {
        result = m_transport.transfer({0x50u}, {}, {});
        if (result != Result::Ok) {
            return result;
        }
        const std::array<uint8_t, 2> bytes{
            static_cast<uint8_t>(sr1 & kSr1ConfigBits),
            static_cast<uint8_t>((sr2 & kSr2ConfigBits) | kQuadEnabled),
        };
        result = m_transport.transfer({0x01u}, bytes, {});
        if (result != Result::Ok) {
            return result;
        }
        const auto start = m_transport.nowUs();
        m_transport.waitUs(1);  // Winbond volatile refresh is bounded by tSHSL2.
        for (;;) {
            uint8_t actual_sr1 = 0;
            uint8_t actual_sr2 = 0;
            result = readStatus(kReadSr1, actual_sr1);
            if (result == Result::Ok) {
                result = readStatus(kReadSr2, actual_sr2);
            }
            if (result != Result::Ok) {
                return result;
            }
            if (m_transport.nowUs() - start > kStatusTimeoutUs) {
                return Result::Timeout;
            }
            if ((actual_sr1 & kBusy) == 0 && (actual_sr2 & kQuadEnabled) != 0) {
                if (actual_sr1 != bytes[0] ||
                    (actual_sr2 & (kSr2ConfigBits | kSuspended)) != bytes[1]) {
                    return Result::VerifyFailed;
                }
                break;
            }
            if (id != kPuyaId || m_transport.nowUs() - start >= kStatusTimeoutUs) {
                return Result::VerifyFailed;
            }
            // Puya documents volatile WRSR without the Winbond refresh bound.
            m_transport.waitUs(kStatusPollUs);
        }
    }
    m_id = id;
    m_ready = true;
    return Result::Ok;
}

Result W25q64::verifyIdentity()
{
    if (!m_ready) {
        return Result::NotReady;
    }
    std::array<uint8_t, 3> id{};
    uint8_t sr1 = 0;
    uint8_t sr2 = 0;
    auto result = m_transport.transfer({0x9fu}, {}, id);
    if (result == Result::Ok) {
        result = readStatus(kReadSr1, sr1);
    }
    if (result == Result::Ok) {
        result = readStatus(kReadSr2, sr2);
    }
    if (result == Result::Ok && (id != m_id || (sr1 & (kBusy | kWriteEnabled)) ||
                                 (sr2 & (kQuadEnabled | kSuspended)) != kQuadEnabled)) {
        result = Result::VerifyFailed;
    }
    m_ready = result == Result::Ok;
    return result;
}

Result W25q64::readData(uint32_t offset, std::span<uint8_t> data, bool quad)
{
    if (!inRange(offset, data.size())) {
        return Result::InvalidRange;
    }
    if (!m_ready) {
        return Result::NotReady;
    }
    if (data.empty()) {
        return Result::Ok;
    }
    const Command cmd = quad ? Command{0x6bu, 8, true, true, offset}
                             : Command{0x03u, 0, true, false, offset};
    const auto result = m_transport.transfer(cmd, {}, data);
    m_ready = result == Result::Ok;
    return result;
}

Result W25q64::read(uint32_t offset, std::span<uint8_t> data)
{
    return readData(offset, data, true);
}

Result W25q64::readSingle(uint32_t offset, std::span<uint8_t> data)
{
    return readData(offset, data, false);
}

Result W25q64::beginWrite()
{
    const auto result = m_transport.transfer({0x06u}, {}, {});  // WREN
    if (result != Result::Ok) {
        return result;
    }
    uint8_t sr1 = 0;
    const auto status = readStatus(kReadSr1, sr1);
    if (status != Result::Ok) {
        return status;
    }
    return (sr1 & (kWriteEnabled | kBusy)) == kWriteEnabled ? Result::Ok : Result::WriteRejected;
}

Result W25q64::finishWrite(uint32_t timeout_us)
{
    uint8_t sr1 = 0;
    const auto result = waitReady(timeout_us, sr1);
    if (result != Result::Ok) {
        return result;
    }
    if (m_id == kPuyaId) {
        uint8_t sr2 = 0;
        const auto sr_result = readStatus(kReadSr2, sr2);
        if (sr_result != Result::Ok) {
            return sr_result;
        }
        if ((sr2 & kPuyaEraseProgramFail) != 0) {
            return Result::VerifyFailed;
        }
    }
    return (sr1 & kWriteEnabled) == 0 ? Result::Ok : Result::WriteRejected;
}

Result W25q64::modify(const Command& command, std::span<const uint8_t> data, uint32_t timeout_us)
{
    auto result = beginWrite();
    if (result == Result::Ok) {
        result = m_transport.transfer(command, data, {});
    }
    if (result == Result::Ok) {
        result = finishWrite(timeout_us);
    }
    if (result != Result::Ok) {
        m_ready = false;
    }
    return result;
}

Result W25q64::program(uint32_t offset, std::span<const uint8_t> data)
{
    if (!inRange(offset, data.size())) {
        return Result::InvalidRange;
    }
    if (!m_ready) {
        return Result::NotReady;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): each pass fills what it compares
    std::array<uint8_t, kPageSize> scratch;
    while (!data.empty()) {
        const size_t count = std::min<size_t>(kPageSize - offset % kPageSize, data.size());
        const auto chunk = data.first(count);
        const auto verify = std::span{scratch}.first(count);
        auto result = readSingle(offset, verify);
        if (result != Result::Ok) {
            return result;
        }
        if (std::equal(chunk.begin(), chunk.end(), verify.begin())) {
            offset += static_cast<uint32_t>(count);
            data = data.subspan(count);
            continue;
        }
        // Quad Page Program is specified for previously erased locations.
        // Keep programming to one command per page chunk.
        if (!std::all_of(verify.begin(), verify.end(), [](uint8_t b) { return b == 0xffu; })) {
            return Result::WriteRejected;
        }
        result = modify({0x32u, 0, true, true, offset}, chunk, kProgramTimeoutUs);
        if (result != Result::Ok) {
            return result;
        }
        result = readSingle(offset, verify);
        if (result != Result::Ok) {
            return result;
        }
        if (!std::equal(chunk.begin(), chunk.end(), verify.begin())) {
            m_ready = false;
            return Result::VerifyFailed;
        }
        offset += static_cast<uint32_t>(count);
        data = data.subspan(count);
    }
    return Result::Ok;
}

Result W25q64::eraseSector(uint32_t offset)
{
    if (!inRange(offset, kSectorSize) || offset % kSectorSize != 0) {
        return Result::InvalidRange;
    }
    if (!m_ready) {
        return Result::NotReady;
    }
    auto result = modify({0x20u, 0, true, false, offset}, {}, kEraseTimeoutUs);
    if (result != Result::Ok) {
        return result;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): each read fills all of it
    std::array<uint8_t, kPageSize> scratch;
    for (uint32_t pos = 0; pos < kSectorSize; pos += kPageSize) {
        result = readSingle(offset + pos, scratch);
        if (result != Result::Ok) {
            return result;
        }
        if (!std::all_of(scratch.begin(), scratch.end(), [](uint8_t b) { return b == 0xffu; })) {
            m_ready = false;
            return Result::VerifyFailed;
        }
    }
    return Result::Ok;
}

}  // namespace stm32_nor
