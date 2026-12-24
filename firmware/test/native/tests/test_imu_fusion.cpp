#include "doctest.h"

#include "imu_fusion/orientation_filter.hpp"

#include <cmath>
#include <limits>
#include <numbers>

using imu_fusion::Orientation;
using imu_fusion::OrientationFilter;
using imu_fusion::Settings;
using imu_fusion::Vec3;

namespace {

constexpr float kG = 9.80665F;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDt = 0.01F;
constexpr Vec3 kLevel{0, 0, kG};
constexpr Vec3 kStill{};

constexpr float rad(float deg) { return deg * kPi / 180.0F; }
float deg(float rad) { return rad * 180.0F / kPi; }

/// What a sensor at rest reads at this roll and pitch.
Vec3 restAccel(float roll, float pitch)
{
    return {-kG * std::sin(pitch), kG * std::cos(pitch) * std::sin(roll), kG * std::cos(pitch) * std::cos(roll)};
}

float norm(const Orientation &o)
{
    float sum = 0;
    for (const float v : o.quaternion) {
        sum += v * v;
    }
    return std::sqrt(sum);
}

/// The angle between the estimated gravity and the given one, in degrees.
float tiltError(const Orientation &o, const Vec3 &gravity)
{
    float dot = 0;
    for (size_t i = 0; i < 3; ++i) {
        dot += o.gravity[i] * gravity[i];
    }
    return deg(std::acos(std::fmin(1.0F, dot / (kG * kG))));
}

/// The rotation between two orientations, in degrees.
float turnBetween(const Orientation &a, const Orientation &b)
{
    float dot = 0;
    for (size_t i = 0; i < a.quaternion.size(); ++i) {
        dot += a.quaternion[i] * b.quaternion[i];
    }
    return deg(2.0F * std::acos(std::fmin(1.0F, std::fabs(dot))));
}

struct Rig {
    OrientationFilter filter;
    Vec3 accel = kLevel;

    explicit Rig(const Vec3 &first = kLevel, const Settings &settings = {}) : accel(first)
    {
        filter.configure(settings);
        filter.relevel(first);
    }
    Orientation now() const { return filter.orientation(accel); }
    /// `seconds` of samples with the same gyro and accel.
    Orientation run(const Vec3 &gyro, const Vec3 &a, float seconds, float dt = kDt)
    {
        accel = a;
        const int n = static_cast<int>(std::lround(seconds / dt));
        for (int i = 0; i < n; ++i) {
            filter.update(gyro, accel, dt);
        }
        return now();
    }
    /// Past the 3 s ramp.
    Orientation settle() { return run(kStill, accel, 3.5F); }
};

void checkAngles(const Orientation &o, float yaw, float pitch, float roll, float tolerance_deg = 0.1F)
{
    CHECK(std::fabs(deg(o.yaw) - yaw) < tolerance_deg);
    CHECK(std::fabs(deg(o.pitch) - pitch) < tolerance_deg);
    CHECK(std::fabs(deg(o.roll) - roll) < tolerance_deg);
    CHECK(std::fabs(norm(o) - 1.0F) < 1e-5F);
    // The quaternion takes sensor axes to Earth axes: Earth z in the sensor frame is up.
    const auto [w, x, y, z] = o.quaternion;
    CHECK(std::fabs(o.gravity[0] - kG * 2 * (x * z - w * y)) < 1e-3F);
    CHECK(std::fabs(o.gravity[1] - kG * 2 * (y * z + w * x)) < 1e-3F);
    CHECK(std::fabs(o.gravity[2] - kG * (1 - 2 * (x * x + y * y))) < 1e-3F);
}

} // namespace

TEST_CASE("imu_fusion: the first sample gives the tilt, with yaw 0")
{
    for (const auto &[roll, pitch] : {std::pair{0.0F, 0.0F}, {30.0F, 0.0F}, {-30.0F, 0.0F}, {0.0F, 40.0F},
                                      {0.0F, -40.0F}, {25.0F, -35.0F}, {120.0F, 20.0F}, {-179.0F, 0.0F}}) {
        CAPTURE(roll);
        CAPTURE(pitch);
        const Vec3 accel = restAccel(rad(roll), rad(pitch));
        Rig rig(accel);
        checkAngles(rig.now(), 0, pitch, roll);
        for (size_t i = 0; i < 3; ++i) {
            CHECK(rig.now().gravity[i] == doctest::Approx(accel[i]).epsilon(1e-3));
            CHECK(std::fabs(rig.now().linear_accel[i]) < 0.01F);
        }
        checkAngles(rig.settle(), 0, pitch, roll); // and it stays there
    }
}

TEST_CASE("imu_fusion: straight up and straight down stay finite")
{
    for (const float pitch : {90.0F, -90.0F}) {
        Rig rig(restAccel(0, rad(pitch)));
        const auto o = rig.settle();
        CHECK(std::fabs(deg(o.pitch) - pitch) < 0.2F);
        CHECK(std::isfinite(o.yaw));
        CHECK(std::isfinite(o.roll));
        CHECK(std::fabs(norm(o) - 1.0F) < 1e-5F);
    }
}

TEST_CASE("imu_fusion: yaw follows the gyro from the first update, counter-clockwise positive")
{
    Rig rig;
    // Inside the ramp, where the library's own 6-axis update holds yaw at 0.
    checkAngles(rig.run({0, 0, rad(45)}, kLevel, 1), 45, 0, 0);
    checkAngles(rig.run({0, 0, rad(45)}, kLevel, 4), -135, 0, 0, 0.2F); // 225 degrees wraps
    checkAngles(rig.run({0, 0, rad(-45)}, kLevel, 6), -45, 0, 0, 0.3F); // back by 270 from 225
}

TEST_CASE("imu_fusion: roll and pitch follow a turn about x and y")
{
    for (const size_t axis : {size_t{0}, size_t{1}}) {
        CAPTURE(axis);
        Rig rig;
        rig.settle();
        Vec3 gyro{};
        gyro[axis] = rad(20);
        for (int i = 1; i <= 200; ++i) { // 2 s at 20 deg/s, the accel turning with it
            const float angle = rad(20) * kDt * static_cast<float>(i);
            rig.accel = axis == 0 ? restAccel(angle, 0) : restAccel(0, angle);
            rig.filter.update(gyro, rig.accel, kDt);
        }
        // Within one 0.2 degree step: the filter compares each accel with the tilt before that step.
        checkAngles(rig.now(), 0, axis == 1 ? 40.0F : 0.0F, axis == 0 ? 40.0F : 0.0F, 0.2F);
    }
}

TEST_CASE("imu_fusion: a gyro bias tilts the result by 2 degrees per degree/s and drifts the yaw")
{
    Rig rig;
    rig.settle();
    const auto tilted = rig.run({rad(1), 0, 0}, kLevel, 20);
    CHECK(deg(tilted.roll) == doctest::Approx(2.0F).epsilon(0.03));
    // Removing the bias removes the tilt.
    CHECK(std::fabs(deg(rig.run(kStill, kLevel, 20).roll)) < 0.05F);

    Rig drifting;
    CHECK(deg(drifting.run({0, 0, rad(1)}, kLevel, 30).yaw) == doctest::Approx(30.0F).epsilon(0.01));
}

TEST_CASE("imu_fusion: a push is linear acceleration, and the rejection keeps it out of the tilt")
{
    const Vec3 pushed{0.3F * kG, 0, kG}; // 16.7 degrees away from gravity
    Rig rejecting;
    rejecting.settle();
    const auto held = rejecting.run(kStill, pushed, 2);
    CHECK(tiltError(held, kLevel) < 0.1F);
    CHECK(held.linear_accel[0] == doctest::Approx(0.3F * kG).epsilon(0.01));
    CHECK(std::fabs(held.linear_accel[2]) < 0.05F);

    Rig trusting(kLevel, Settings{.sample_period_s = kDt, .gain = 0.5F, .accel_rejection_deg = 0});
    trusting.settle();
    CHECK(tiltError(trusting.run(kStill, pushed, 2), kLevel) > 8.0F);

    // A direction that lasts is the new gravity: the rejection ends after 5 s.
    CHECK(tiltError(rejecting.run(kStill, pushed, 20), kLevel) > 15.0F);
}

TEST_CASE("imu_fusion: a clipped gyro keeps the yaw and corrects the tilt fast")
{
    Rig rig;
    rig.settle();
    rig.run({0, 0, rad(60)}, kLevel, 1);
    const Vec3 tilted = restAccel(rad(35), 0); // the clipped turn went unmeasured
    rig.accel = tilted;
    rig.filter.update(kStill, tilted, kDt, true);
    CHECK(std::fabs(deg(rig.now().yaw) - 60) < 3.0F);
    const auto o = rig.run(kStill, tilted, 1);
    CHECK(tiltError(o, tilted) < 0.5F);
    CHECK(std::fabs(deg(o.yaw) - 60) < 5.0F); // the tilt correction itself turns it a little
}

TEST_CASE("imu_fusion: a relevel takes the new tilt and turns the sensor no more than that")
{
    struct Case {
        float roll, pitch, yaw;
    };
    // From level, roll or pitch alone keeps the yaw. Both together shift it by
    // 2 atan(tan(roll / 2) tan(pitch / 2)).
    for (const auto &[roll, pitch, yaw] : {Case{0, 0, 70}, {-20, 0, 70}, {0, 50, 70}, {-20, 50, 60.6F}}) {
        CAPTURE(roll);
        CAPTURE(pitch);
        Rig rig;
        rig.settle();
        rig.run({0, 0, rad(70)}, kLevel, 1);
        const auto before = rig.now();
        const Vec3 tilted = restAccel(rad(roll), rad(pitch));
        rig.accel = tilted;
        rig.filter.relevel(tilted);
        checkAngles(rig.now(), yaw, pitch, roll, 0.2F);
        CHECK(std::fabs(turnBetween(before, rig.now()) - tiltError(before, tilted)) < 0.2F);
        checkAngles(rig.settle(), yaw, pitch, roll, 0.2F);
    }
}

TEST_CASE("imu_fusion: a relevel of a still sensor doesn't turn it, also near vertical")
{
    // Near pitch +-90 the noise alone decides roll, and the Euler yaw with it.
    for (const float pitch : {0.0F, 80.0F, 88.0F, 90.0F, -90.0F}) {
        CAPTURE(pitch);
        const Vec3 still = restAccel(0, rad(pitch));
        Rig rig(still);
        const auto before = rig.settle();
        for (const auto &[y, z] : {std::pair{0.05F, 0.05F}, {-0.05F, 0.05F}, {-0.05F, -0.05F}, {0.05F, -0.05F}}) {
            rig.filter.relevel({still[0], still[1] + y, still[2] + z}); // 0.4 degrees of noise
            CHECK(turnBetween(before, rig.now()) < 1.0F);
        }
    }
}

TEST_CASE("imu_fusion: an accel without a direction changes no tilt")
{
    const Vec3 tilted = restAccel(rad(20), 0);
    Rig rig(tilted);
    rig.settle();
    for (const Vec3 &fall : {Vec3{}, Vec3{0, 0, 1e-25F}}) {
        checkAngles(rig.run(kStill, fall, 1), 0, 0, 20);
        CHECK(rig.now().linear_accel[2] == doctest::Approx(-kG * std::cos(rad(20))).epsilon(1e-3));
        rig.filter.relevel(fall);
        checkAngles(rig.now(), 0, 0, 20);
    }
    // A start in free fall is level until the accel says otherwise.
    Rig falling(Vec3{});
    checkAngles(falling.now(), 0, 0, 0);
    CHECK(tiltError(falling.run(kStill, tilted, 2), tilted) < 0.1F);
}

TEST_CASE("imu_fusion: a start in motion converges within the ramp")
{
    Rig rig({0.6F * kG, 0, kG}); // a 31 degree wrong start
    CHECK(tiltError(rig.now(), kLevel) > 25);
    CHECK(tiltError(rig.run(kStill, kLevel, 0.5F), kLevel) < 1.0F);
    CHECK(tiltError(rig.run(kStill, kLevel, 2), kLevel) < 0.05F);
}

TEST_CASE("imu_fusion: each update integrates its own time step")
{
    Rig rig;
    float total = 0;
    for (int i = 0; i < 400; ++i) {
        const float dt = i % 3 == 0 ? 0.004F : (i % 3 == 1 ? 0.017F : 0.01F);
        rig.filter.update({0, 0, rad(30)}, kLevel, dt);
        total += dt;
    }
    CHECK(deg(rig.now().yaw) == doctest::Approx(30.0F * total).epsilon(0.005));

    const auto before = rig.now().quaternion;
    for (const float bad : {0.0F, -0.01F, std::numeric_limits<float>::infinity(),
                            std::numeric_limits<float>::quiet_NaN()}) {
        rig.filter.update({0, 0, rad(30)}, kLevel, bad);
    }
    CHECK(rig.now().quaternion == before);
}

TEST_CASE("imu_fusion: slow samples stay bounded through the ramp")
{
    // The MPU6050's slowest rate, 1 kHz / 256.
    constexpr float kSlow = 0.256F;
    const Vec3 tilted = restAccel(rad(10), rad(5));
    Rig rig(tilted, Settings{.sample_period_s = kSlow, .gain = 0.5F, .accel_rejection_deg = 10});
    for (int i = 0; i < 40; ++i) {
        const Vec3 noisy{tilted[0] + (i % 2 ? 0.05F : -0.05F), tilted[1], tilted[2]};
        rig.filter.update(kStill, noisy, kSlow);
        CHECK(tiltError(rig.now(), tilted) < 5.0F);
    }
    CHECK(tiltError(rig.run(kStill, tilted, 10, kSlow), tilted) < 0.5F);
}

TEST_CASE("imu_fusion: settings change live without moving the orientation")
{
    Rig rig(restAccel(rad(15), 0));
    rig.settle();
    rig.run({0, 0, rad(40)}, rig.accel, 0.5F);
    const auto before = rig.now().quaternion;
    rig.filter.configure({.sample_period_s = kDt, .gain = 2.0F, .accel_rejection_deg = 0});
    CHECK(rig.now().quaternion == before);

    // A higher gain halves the bias tilt of half the gain: 0.5 degrees at 2.
    Rig stiff(kLevel, {.sample_period_s = kDt, .gain = 2.0F, .accel_rejection_deg = 0});
    stiff.settle();
    CHECK(deg(stiff.run({rad(1), 0, 0}, kLevel, 10).roll) == doctest::Approx(0.5F).epsilon(0.05));

    // Gain 0 leaves the tilt to the gyro once the ramp has ended.
    Rig free(kLevel, {.sample_period_s = kDt, .gain = 0, .accel_rejection_deg = 10});
    free.settle();
    CHECK(deg(free.run({rad(1), 0, 0}, kLevel, 10).roll) == doctest::Approx(10.0F).epsilon(0.02));
}
