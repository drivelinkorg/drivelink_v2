#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace stm32_nor {

enum class [[nodiscard]] Result : uint8_t {
    Ok,
    InvalidRange,
    NotReady,
    UnsupportedDevice,
    Io,
    Timeout,
    WriteRejected,
    VerifyFailed,
};

class NorFlash {
public:
    virtual ~NorFlash() = default;
    virtual Result read(uint32_t offset, std::span<uint8_t> data) = 0;
    virtual Result readSingle(uint32_t offset, std::span<uint8_t> data) = 0;
    virtual Result program(uint32_t offset, std::span<const uint8_t> data) = 0;
    virtual Result eraseSector(uint32_t offset) = 0;
};

struct Command {
    uint8_t opcode = 0;
    uint8_t dummy_cycles = 0;
    bool has_address = false;
    bool quad_data = false;
    uint32_t address = 0;
};

/// Each transfer is one bounded transaction, including NCS deassertion.
/// Instruction and optional 24-bit address phases use a single data line.
class Transport {
public:
    virtual ~Transport() = default;
    virtual Result transfer(const Command& command, std::span<const uint8_t> tx,
                            std::span<uint8_t> rx) = 0;
    virtual uint64_t nowUs() const = 0;
    virtual void waitUs(uint32_t minimum_us) = 0;
};

class W25q64 final : public NorFlash {
public:
    static constexpr uint32_t kCapacity = 8u * 1024u * 1024u;
    static constexpr uint32_t kPageSize = 256u;
    static constexpr uint32_t kSectorSize = 4096u;

    explicit W25q64(Transport& transport) : m_transport(transport) {}
    W25q64(const W25q64&) = delete;
    W25q64& operator=(const W25q64&) = delete;

    Result probe();
    Result verifyIdentity();
    bool ready() const { return m_ready; }
    std::array<uint8_t, 3> jedecId() const { return m_id; }
    Result read(uint32_t offset, std::span<uint8_t> data) override;
    Result readSingle(uint32_t offset, std::span<uint8_t> data) override;
    Result program(uint32_t offset, std::span<const uint8_t> data) override;
    Result eraseSector(uint32_t offset) override;

private:
    Result readStatus(uint8_t opcode, uint8_t& status);
    Result waitReady(uint32_t timeout_us, uint8_t& status);
    Result beginWrite();
    Result finishWrite(uint32_t timeout_us);
    Result readData(uint32_t offset, std::span<uint8_t> data, bool quad);
    Result modify(const Command& command, std::span<const uint8_t> data, uint32_t timeout_us);

    Transport& m_transport;
    std::array<uint8_t, 3> m_id{};
    bool m_ready = false;
};

}  // namespace stm32_nor
