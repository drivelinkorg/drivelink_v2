#pragma once

/// aux_common's Hal over the firmware's module hardware seams
/// (`mod_motor::hw::openPwmDir` and `openQuadrature`,
/// `mod_servo::hw::openServoPwm`), so every aux target with seam backends
/// shares one Hal: the S3 over module_adapters_idf, STM32 (Phase 9c) over
/// its own. The target supplies a BoardIo for what the seams don't cover.
/// Pure: the native tests run it against fake seams.
///
/// Its behaviour is the S3 aux's (aux_controller/D-11, a safety rule; ask before changing
/// it):
/// - Open: the seam object (created forced low), a zero write, the output
///   pins' drive levels (the seam's open may write its own), then the force
///   released: the output is off until a nonzero command. A refused
///   open releases every pin of the channel and the channel gets its fault
///   bit.
/// - Close: forced low, the seam object destroyed, then every pin of the
///   channel (PWM, DIR, A, B, servo) released to its reset state, since the
///   seams alone leave DIR driven and the PWM pin floating.
/// - motorWrite writes DIR only with a nonzero magnitude (the seam does);
///   a zero is a zero duty, not a force. Servo pulses convert to the
///   backend's resolutionBits() at the channel's frequency; 0 stops them.
/// - Allocation only at opens and closes (START and dropped
///   configurations). Called only from the link task.

#include <array>
#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <memory>

#include "core_os/types.hpp"
#include "drivelink/aux_common/hal.hpp"
#include "mod_motor/hardware.hpp"
#include "mod_servo/hardware.hpp"

namespace drivelink::aux_runtime {

/// The target's pins outside the channel seams.
class BoardIo {
public:
    BoardIo() = default;
    BoardIo(const BoardIo &) = delete;
    BoardIo &operator=(const BoardIo &) = delete;

    enum class Channel : uint8_t { Motor, Encoder, Servo };

    /// The motor drivers' enable output (a board without one returns 0).
    [[nodiscard]] virtual core_os::Err setDriverEnable(bool on) = 0;
    /// The address straps' levels, bit i for strap i.
    virtual uint8_t readStraps() = 0;
    /// A channel pin back to its reset state with a pull-down, so high-Z
    /// reads as off (S3: gpio_reset_pin and the weak pull-down; STM32:
    /// analog). Idempotent.
    virtual void releasePin(uint8_t pin) = 0;
    /// The seam refused to open a channel (the target logs it; START and
    /// dropped configurations only).
    virtual void openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                             core_os::Err err)
    {
        (void)kind;
        (void)channel;
        (void)config;
        (void)err;
    }

protected:
    ~BoardIo() = default;
};

class SeamHal final : public drivelink::aux_common::Hal {
public:
    explicit SeamHal(BoardIo &io) : m_io(io) {}

    bool motorOpen(uint8_t channel, const drivelink::aux_common::ResolvedChannel &resolved) override;
    void motorWrite(uint8_t channel, uint16_t magnitude, bool reverse) override;
    void motorClose(uint8_t channel) override;

    bool encoderOpen(uint8_t channel, const drivelink::aux_common::ResolvedChannel &resolved) override;
    int32_t encoderRead(uint8_t channel) override;
    bool encoderSample(uint8_t channel, int32_t &count) override;
    void encoderClose(uint8_t channel) override;

    bool servoOpen(uint8_t channel, const drivelink::aux_common::ResolvedChannel &resolved) override;
    void servoWrite(uint8_t channel, uint16_t pulse_us) override;
    void servoClose(uint8_t channel) override;

    void setDriverEnable(bool on) override;
    void setPinDrive(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level) override;
    uint8_t readStraps() override;

    /// Driver errors on writes and reads, and refused opens. Failed
    /// closed-loop encoder samples also reach the bank's feedback fault path.
    const std::atomic<uint32_t> &writeErrors() const { return m_write_errors; }
    const std::atomic<uint32_t> &openFailures() const { return m_open_failures; }

private:
    static constexpr size_t kChannels = drivelink::protocol::aux_link::kMaxChannels;

    struct MotorSlot {
        std::unique_ptr<mod_motor::hw::PwmDirOutput> output;
        uint8_t pwm_pin = 0;
        uint8_t dir_pin = 0;
    };
    struct EncoderSlot {
        std::unique_ptr<mod_motor::hw::QuadratureCounter> counter;
        uint8_t pin_a = 0;
        uint8_t pin_b = 0;
        int32_t last = 0;
    };
    struct ServoSlot {
        std::unique_ptr<mod_servo::hw::ServoOutput> output;
        uint8_t pin = 0;
        uint16_t freq_hz = 0;
    };

    void countError(core_os::Err err)
    {
        if (err != core_os::kOk) {
            m_write_errors.fetch_add(1, std::memory_order_relaxed);
        }
    }
    /// Releases the channel's pins, then reports and counts the refusal.
    void refused(BoardIo::Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                 core_os::Err err, std::initializer_list<uint8_t> pins);
    void releasePins(std::initializer_list<uint8_t> pins)
    {
        for (const uint8_t pin : pins) {
            m_io.releasePin(pin);
        }
    }

    BoardIo &m_io;
    std::array<MotorSlot, kChannels> m_motors{};
    std::array<EncoderSlot, kChannels> m_encoders{};
    std::array<ServoSlot, kChannels> m_servos{};
    std::atomic<uint32_t> m_write_errors{0};
    std::atomic<uint32_t> m_open_failures{0};
};

} // namespace drivelink::aux_runtime
