// vdev's plant (motor_plant.hpp).

#include "motor_plant.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "bus_sim.hpp"
#include "drivelink/protocol/aux_link/channels.hpp"
#include "i2c_sim/noise.hpp"
#include "motor_axes.hpp"
#include "rtos_native/device_clock.hpp"
#include "spi_master_sim.hpp"

namespace vdev::models {
namespace {

constexpr size_t kChannels = 16;
using drivelink::protocol::aux_link::ChannelClass;
/// bus.sim's node ids: 0..15 with SPI framing, 0x08..0x17 with I2C.
constexpr std::array<uint8_t, 2> kFirstNode{0x00, 0x08};
constexpr uint8_t kNodesPerFraming = 16;

static_assert(kMaxAxes == 32U);
std::atomic<uint32_t> g_detached{0}; ///< bit k: the main's k-th motor turns nothing

struct Noise {
    uint16_t counts;
    uint16_t seed;
};
std::atomic<Noise> g_noise{Noise{0, 0}};
static_assert(std::atomic<Noise>::is_always_lock_free);

/// `source`: the main's encoders by place, then those of the auxes.
int32_t noiseOf(uint32_t source, uint64_t sample)
{
    const Noise noise = g_noise.load();
    if (noise.counts == 0U) { return 0; }
    const uint64_t bits = i2c_sim::noiseBits(noise.seed, source, sample);
    return static_cast<int32_t>(bits % (2U * noise.counts + 1U)) - noise.counts;
}

/// One encoder's motor, and the count that the plant gave the encoder last.
struct Wheel {
    PlantMotor motor;
    int64_t written = 0;
    uint64_t samples = 0;

    /// Something else set the count (a fresh aux restarts it): go on from there, at rest.
    void follow(int64_t count)
    {
        if (count == written) { return; }
        motor = {.position = static_cast<double>(count)};
        written = count;
    }
    int64_t turn(double duty, double dt_s)
    {
        motor.step(duty, dt_s);
        return std::llround(motor.position);
    }
};

/// The k-th encoder on the main's own pins follows the k-th motor, in the order in which they opened.
void stepMain(double dt_s)
{
    static std::array<Wheel, kMaxAxes> wheels{};
    static uint32_t boot = 0;
    if (const uint32_t now = bootNumber(); now != boot) {
        boot = now;
        for (Wheel &wheel : wheels) { wheel.motor.velocity = 0; } // the motors stopped with the old core
    }
    for (size_t k = 0; k < kMaxAxes; ++k) {
        const MotorSignal signal = motorAt(k);
        Wheel &wheel = wheels[k];
        if (signal.pwm == nullptr || (g_detached.load() >> k & 1U) != 0U) {
            wheel.motor.velocity = 0;
            continue;
        }
        wheel.follow(shaftAt(k).load());
        wheel.written = wheel.turn(signal.drive(), dt_s);
        shaftAt(k).store(wheel.written);
    }
}

/// One simulated aux: how the plant reads and sets its channels. Its `index` picks its wheels.
struct Aux {
    size_t index;
    bool (*channel)(uint8_t bus, uint8_t node, uint8_t channel, mod_bus::sim::SimChannelState &state);
    bool (*set_encoder)(uint8_t bus, uint8_t node, uint8_t channel, int32_t count);
    uint8_t bus;
    uint8_t node;
};

constexpr size_t kSimAuxes = kFirstNode.size() * kNodesPerFraming;
constexpr size_t kAuxes = kSimAuxes + size_t{spi::kMaxUnits} * spi::kSlots;

/// The k-th encoder of an aux follows its k-th motor, by channel class: a closed encoder still takes its motor, so the
/// pairing does not shift when one fails to open.
void stepAux(const Aux &aux, double dt_s)
{
    static std::array<std::array<Wheel, kChannels>, kAuxes> wheels{}; // fixed storage
    std::array<mod_bus::sim::SimChannelState, kChannels> ch{};
    if (!aux.channel(aux.bus, aux.node, 0, ch[0])) {
        return; // no such aux
    }
    for (uint8_t c = 1; c < kChannels; ++c) {
        (void)aux.channel(aux.bus, aux.node, c, ch[c]);
    }
    size_t motor = 0;
    for (uint8_t c = 0; c < kChannels; ++c) {
        const auto cls = static_cast<ChannelClass>(ch[c].cls);
        if (cls != ChannelClass::Encoder && cls != ChannelClass::ClosedLoop) {
            continue;
        }
        size_t paired = c;
        if (cls == ChannelClass::Encoder) {
            while (motor < kChannels && ch[motor].cls != static_cast<uint8_t>(ChannelClass::Motor)) {
                ++motor;
            }
            paired = motor;
            if (motor < kChannels) {
                ++motor;
            }
        }
        if (!ch[c].open) {
            continue;
        }
        double duty = 0;
        if (paired < kChannels && ch[paired].open) {
            duty = static_cast<double>(ch[paired].motor_magnitude) / 32767.0;
            duty = ch[paired].motor_reverse ? -duty : duty;
        }
        Wheel &wheel = wheels[aux.index][c];
        wheel.follow(ch[c].encoder_count);
        const auto source = static_cast<uint32_t>(kMaxAxes + aux.index * kChannels + c);
        const auto count = static_cast<int32_t>(wheel.turn(duty, dt_s) + noiseOf(source, wheel.samples++));
        wheel.written = count;
        (void)aux.set_encoder(aux.bus, aux.node, c, count);
    }
}

void stepAuxes(double dt_s)
{
    size_t index = 0;
    for (const uint8_t first : kFirstNode) {
        for (uint8_t n = 0; n < kNodesPerFraming; ++n) {
            stepAux({.index = index++,
                     .channel = [](uint8_t, uint8_t node, uint8_t channel, mod_bus::sim::SimChannelState &state) {
                         return mod_bus::sim::simChannel(node, channel, state);
                     },
                     .set_encoder = [](uint8_t, uint8_t node, uint8_t channel, int32_t count) {
                         return mod_bus::sim::setSimEncoder(node, channel, count);
                     },
                     .bus = 0,
                     .node = static_cast<uint8_t>(first + n)},
                    dt_s);
        }
    }
    for (uint8_t unit = 0; unit < spi::kMaxUnits; ++unit) {
        for (uint8_t slot = 0; slot < spi::kSlots; ++slot) {
            stepAux({.index = index++, .channel = spi::simChannel, .set_encoder = spi::setSimEncoder, .bus = unit, .node = slot},
                    dt_s);
        }
    }
}

} // namespace

void PlantMotor::step(double duty, double dt_s)
{
    velocity += (duty * kFullSpeedCountsPerS - velocity) * std::min(dt_s / kTauS, 1.0);
    position += velocity * dt_s;
}

void stepPlant(double dt_s)
{
    stepMain(dt_s);
    stepAuxes(dt_s);
}

bool attachMotor(std::optional<size_t> k, bool attached)
{
    if (k && *k >= kMaxAxes) { return false; }
    const uint32_t motors = k ? 1U << *k : ~0U;
    if (attached) {
        g_detached.fetch_and(~motors);
    } else {
        g_detached.fetch_or(motors);
    }
    return true;
}

bool setEncoderNoise(uint32_t counts, uint16_t seed)
{
    if (counts > kMaxNoiseCounts) { return false; }
    g_noise.store({.counts = static_cast<uint16_t>(counts), .seed = seed});
    return true;
}

int32_t encoderNoise(size_t k, uint64_t sample)
{
    const bool turns = motorAt(k).pwm != nullptr && (g_detached.load() >> k & 1U) == 0U;
    return turns ? noiseOf(static_cast<uint32_t>(k), sample) : 0;
}

MotorPlant::MotorPlant()
{
    rtos_util::native::startHolder(m_schedule, kPeriodUs, true);
    m_thread = std::thread([this] { run(); });
}

MotorPlant::~MotorPlant()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify();
    m_thread.join();
}

void MotorPlant::run()
{
    core_os::detail::preemptOthers(); // the clock waits for it, so it is as urgent as a loop
    const auto stopped = [this] {
        std::unique_lock lock(m_mutex);
        return m_wake.waitUntil(lock, m_schedule.nextUs(), [this] { return m_stop; });
    };
    while (!stopped()) {
        const uint32_t periods = rtos_util::native::beginBody(m_schedule);
        if (periods == 0U) { continue; }
        stepPlant(1e-6 * kPeriodUs * periods);
        rtos_util::native::endBody(m_schedule);
    }
    rtos_util::native::stopHolder(m_schedule);
}

} // namespace vdev::models
