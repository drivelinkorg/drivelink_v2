#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace drivelink::link {

enum class [[nodiscard]] Result { Ok, InvalidArgument, InvalidState, NoMemory, Timeout, Io };
enum class [[nodiscard]] WriteStatus : uint8_t { Accepted, WouldBlock, Invalidated, Failed };
using Connection = uint32_t;

struct TxReceipt {
    uint32_t seq = 0;
    Connection connection = 0;
    bool isValid() const { return seq != 0; }
};

enum class ReceiveEvent { Wake, Overflow, LineError };

/// Byte I/O called by the link workers. RX events only wake the reader or
/// report an error. The driver retains buffered input after an error.
class ByteTransport {
public:
    using TxReadyCallback = void (*)(void* ctx);

    virtual ~ByteTransport() = default;
    virtual ReceiveEvent waitForReceive(uint32_t timeout_ms) = 0;
    virtual size_t read(std::span<uint8_t> bytes) = 0;
    virtual bool write(std::span<const uint8_t> bytes) = 0;
    virtual Result drain(uint32_t timeout_ms) = 0;

    // Permanent links use token zero. Session-aware transports must reject I/O
    // with a stale token, including when a reset races the actual handoff.
    virtual Connection connection() const { return 0; }
    // Whether `token` is the open connection. A session-aware transport closes
    // a connection when it is lost, before it reports the loss.
    virtual bool isOpen(Connection token) const { return token == connection(); }
    virtual size_t readFor(Connection, std::span<uint8_t> bytes) { return read(bytes); }
    virtual WriteStatus writeFor(Connection token, std::span<const uint8_t> bytes)
    {
        if (token != connection()) {
            return WriteStatus::Invalidated;
        }
        return write(bytes) ? WriteStatus::Accepted : WriteStatus::Failed;
    }
    virtual void setTxReadyCallback(TxReadyCallback /*cb*/, void* /*ctx*/) {}
};

struct FrameHeader {
    uint16_t len;
    uint8_t msg_type;
    uint8_t reserved;
    Connection connection;
};
static_assert(sizeof(FrameHeader) == 8);

/// Callback view. Its storage has a FrameHeader followed by max_payload bytes.
/// The bytes remain valid until the callback returns.
struct RxFrame {
    uint8_t msg_type;
    uint16_t len;
    const uint8_t* payload;
    const void* storage;
    Connection connection;
};

template<size_t Capacity>
struct FrameBuffer {
    static constexpr size_t storage_bytes = sizeof(FrameHeader) + Capacity;
    FrameHeader header{};
    std::array<uint8_t, Capacity> payload{};
};

using RxCallback = std::function<void(const RxFrame&)>;

struct ErrorCounters {
    uint32_t crc_errors = 0;
    uint32_t header_crc_errors = 0;
    uint32_t timeouts = 0;
    uint32_t uart_errors = 0;
    uint32_t overflows = 0;
    uint32_t length_errors = 0;
    uint32_t discarded_bytes = 0;
    uint32_t stream_skipped = 0;
    uint32_t tx_backpressure = 0;
    uint32_t tx_timeouts = 0;
    uint32_t tx_cancelled = 0;
    uint32_t tx_io_errors = 0;
};

struct StackHighWater {
    uint32_t rx_free;
    uint32_t tx_free;
};

struct WorkerProgress {
    uint32_t rx = 0;
    uint32_t tx = 0;
};

struct WorkerConfig {
    const char* name;
    uint32_t stack_bytes;
    uint32_t priority;
};

// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): without defaults the compiler refuses one that leaves a value out
struct Config {
    size_t max_payload;
    size_t command_depth;
    size_t receive_depth;
    WorkerConfig rx;
    WorkerConfig tx;
    uint32_t tx_retry_timeout_ms = 200;
};

class CallbackRegistration;

class Link {
public:
    Link(std::unique_ptr<ByteTransport> transport, const Config& config);
    ~Link();
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    bool isValid() const;
    size_t maxPayload() const;
    Result sendCommand(uint8_t msg_type, const uint8_t* payload, size_t len, bool stamp_time = false,
                       std::optional<Connection> connection = std::nullopt, TxReceipt* receipt = nullptr);
    Result sendResponse(Connection connection, uint8_t msg_type, const uint8_t* payload, size_t len,
                        bool stamp_time = false, TxReceipt* receipt = nullptr);
    Result sendResponse(const RxFrame& request, uint8_t msg_type, const uint8_t* payload, size_t len,
                        bool stamp_time = false, TxReceipt* receipt = nullptr);
    Result sendResponse(const FrameHeader& request, uint8_t msg_type, const uint8_t* payload, size_t len,
                        bool stamp_time = false, TxReceipt* receipt = nullptr);
    template<size_t Capacity>
    Result sendResponse(const FrameBuffer<Capacity>& request, uint8_t msg_type, const uint8_t* payload, size_t len,
                        bool stamp_time = false, TxReceipt* receipt = nullptr)
    {
        return sendResponse(request.header, msg_type, payload, len, stamp_time, receipt);
    }
    Result sendEvent(uint8_t msg_type, const uint8_t* payload, size_t len, TxReceipt* receipt = nullptr);
    Result waitForDelivery(TxReceipt receipt, uint32_t timeout_ms);
    Result waitTxIdle(uint32_t timeout_ms);
    Result openStream(uint8_t channel, size_t max_len);
    static size_t streamSlotBytes(size_t max_len);
    Result sendData(uint8_t channel, const uint8_t* payload, size_t len);
    Result registerCallback(uint8_t msg_type, RxCallback callback, CallbackRegistration& registration);

    /// Receive an unhandled frame into storage sized for the link's RX limit.
    /// The timeout is in milliseconds, with UINT32_MAX meaning infinite.
    template<size_t Capacity>
    Result receive(FrameBuffer<Capacity>& frame, uint32_t timeout_ms)
    {
        static_assert(offsetof(FrameBuffer<Capacity>, payload) == sizeof(FrameHeader));
        return receiveStorage(&frame, Capacity, timeout_ms);
    }

    /// Whether a frame's connection is still the transport's open one (multi_controller/D-114).
    /// Any task; permanent links are always open on token zero.
    bool connectionOpen(Connection connection) const;

    ErrorCounters getErrorCounters() const;
    StackHighWater stackHighWater() const;
    WorkerProgress workerProgress() const;

private:
    friend class CallbackRegistration;
    struct Impl;
    Result receiveStorage(void* frame, size_t capacity, uint32_t timeout_ms);
    std::unique_ptr<Impl> m_impl;
};

/// Release every registration before destroying its Link. Reset fences an
/// in-flight callback on another task, and may be called inside the callback.
class CallbackRegistration {
public:
    CallbackRegistration() = default;
    ~CallbackRegistration();
    CallbackRegistration(const CallbackRegistration&) = delete;
    CallbackRegistration& operator=(const CallbackRegistration&) = delete;
    CallbackRegistration(CallbackRegistration&& other) noexcept;
    CallbackRegistration& operator=(CallbackRegistration&& other) noexcept;

    void reset();
    bool isActive() const { return m_impl != nullptr; }

private:
    friend class Link;
    Link::Impl* m_impl = nullptr;
    uint8_t m_msg_type = 0;
};

// Registers the production time handler. The registration must outlive its callback.
enum class TimeReplyError { BadRequest, ResponseDropped };
Result registerTimeResponder(Link& link, CallbackRegistration& registration,
                             void (*report)(TimeReplyError));

} // namespace drivelink::link
