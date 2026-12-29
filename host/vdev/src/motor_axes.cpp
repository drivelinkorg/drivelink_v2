#include "motor_axes.hpp"

#include <array>
#include <mutex>

#include "motor_plant.hpp"

namespace vdev::models {
namespace {

/// Which place belongs to which hardware. The atomics below are what other threads read.
struct Places {
    std::array<AxisKey, kMaxAxes> keys{};
    size_t used = 0;

    size_t find(AxisKey key)
    {
        for (size_t k = 0; k < used; ++k) {
            if (keys[k] == key) { return k; }
        }
        // Neither board has more channels than places, so the last one is never shared.
        const size_t k = used < kMaxAxes ? used++ : kMaxAxes - 1U;
        keys[k] = key;
        return k;
    }
};

std::mutex g_mutex; // guards the two tables
Places g_motor_places;
Places g_encoder_places;
struct MotorPlace {
    std::atomic<const PwmOutput *> pwm{nullptr};
    std::atomic<uint8_t> dir_pin{0};
};
std::array<MotorPlace, kMaxAxes> g_motors{};
std::array<std::atomic<bool>, 256> g_levels{};
std::array<std::atomic<int64_t>, kMaxAxes> g_shafts{};
std::atomic<uint32_t> g_boot{0};

} // namespace

std::atomic<bool> &pinLevel(uint8_t pin) noexcept { return g_levels[pin]; }

double MotorSignal::drive() const
{
    if (pwm == nullptr) { return 0.0; }
    return pinLevel(dir_pin).load() ? -pwm->high() : pwm->high();
}

void placeMotor(AxisKey key, MotorSignal signal)
{
    const std::lock_guard lock(g_mutex);
    MotorPlace &place = g_motors[g_motor_places.find(key)];
    place.dir_pin.store(signal.dir_pin);
    place.pwm.store(signal.pwm); // last: the plant takes a motor by its PWM
}

void ShaftCounter::open(AxisKey key)
{
    {
        const std::lock_guard lock(g_mutex);
        m_place = g_encoder_places.find(key);
    }
    m_start = shaftAt(m_place).load();
    m_reads = 0;
}

int64_t ShaftCounter::read() { return shaftAt(m_place).load() - m_start + encoderNoise(m_place, m_reads++); }

MotorSignal motorAt(size_t k)
{
    const MotorPlace &place = g_motors.at(k);
    return {.pwm = place.pwm.load(), .dir_pin = place.dir_pin.load()};
}

std::atomic<int64_t> &shaftAt(size_t k) { return g_shafts.at(k); }

void newBoot()
{
    const std::lock_guard lock(g_mutex);
    g_motor_places = {};
    g_encoder_places = {};
    for (MotorPlace &motor : g_motors) { motor.pwm.store(nullptr); }
    g_boot.fetch_add(1);
}

uint32_t bootNumber() { return g_boot.load(); }

} // namespace vdev::models
