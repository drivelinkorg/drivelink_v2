#include "doctest.h"

#include "core/instance.hpp"
#include "drivelink/protocol/gen/type_imu_bno055.hpp"
#include "mod_imu_bno055/divisors.hpp"
#include "mod_imu_bno055/sample_status.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <memory>

// The IMU sample status and per-axis divisors shared by the IMU models
// (imu_i2c D-26).

namespace {

namespace defs = drivelink::protocol::defs;
namespace d = defs::imu_bno055;
using mod_imu_bno055::AxisDivisorRow;
using mod_imu_bno055::AxisDivisors;
using mod_imu_bno055::SampleStatus;

/// A record for imu.bno055 with its defaults in the shadow, as the core makes one.
std::unique_ptr<core::detail::InstanceRecord> makeRecord()
{
    auto r = std::make_unique<core::detail::InstanceRecord>();
    r->desc = &d::kDesc;
    r->type_id = d::kTypeId;
    r->instance = 0;
    const size_t n = d::kDesc.items.size();
    r->bindings = std::make_unique<core::detail::Binding[]>(n);
    r->shadow = std::make_unique<uint32_t[]>(n);
    for (size_t i = 0; i < n; ++i) {
        r->shadow[i] = d::kDesc.items[i].kind == defs::ItemKind::Param ? d::kDesc.items[i].default_bits : 0U;
    }
    return r;
}

void setBoot(core::detail::InstanceRecord &r, uint16_t id, float value)
{
    const auto i = r.itemIndex(id);
    REQUIRE(i != core::detail::kNoItem);
    r.shadow[i] = defs::f32Bits(value);
}

const void *boundTo(const core::detail::InstanceRecord &r, uint16_t id)
{
    const auto i = r.itemIndex(id);
    REQUIRE(i != core::detail::kNoItem);
    return r.bindings[i].ptr;
}

struct TwoFields {
    std::array<float, 3> a{}, b{};
};

} // namespace

TEST_CASE("Sample status: age saturates at both ends")
{
    SampleStatus s;
    s.age(1'000'000);
    CHECK(s.age_us == UINT32_MAX); // no sample yet

    s.publish(true, 0x1FF, 1'000);
    CHECK(s.age_us == 0);
    s.age(1'250);
    CHECK(s.age_us == 250);
    s.age(500); // a clock behind the sample
    CHECK(s.age_us == 0);
    s.age(1'000 + int64_t{UINT32_MAX} + 10);
    CHECK(s.age_us == UINT32_MAX);
}

TEST_CASE("Sample status: publish counts and invalidate keeps the age running")
{
    SampleStatus s;
    s.publish(true, 0x130, 2'000);
    CHECK(s.valid);
    CHECK(s.available == 0x130);
    CHECK(s.count == 1);
    CHECK(s.last_sample_us == 2'000);
    CHECK(s.age_us == 0);

    s.invalidate(2'700);
    CHECK_FALSE(s.valid);
    CHECK(s.age_us == 700);
    CHECK(s.count == 1);
    CHECK(s.available == 0x130); // availability is the owner's call

    s.publish(false, 0, 3'000);
    CHECK_FALSE(s.valid);
    CHECK(s.available == 0);
    CHECK(s.count == 2);
    CHECK(s.age_us == 0);
}

TEST_CASE("Sample status: the read midpoint")
{
    CHECK(SampleStatus::readMidpointUs(1'000, 3'000) == 2'000);
    CHECK(SampleStatus::readMidpointUs(1'000, 1'003) == 1'001); // truncated
    CHECK(SampleStatus::readMidpointUs(5'000, 5'000) == 5'000);
}

TEST_CASE("Axis divisors: each axis binds its own param and divides its own value")
{
    auto rec = makeRecord();
    setBoot(*rec, d::kCalibrationGyroScaleX, 2.0F);
    setBoot(*rec, d::kCalibrationGyroScaleY, 4.0F);
    setBoot(*rec, d::kCalibrationGyroScaleZ, 8.0F);
    core::InstanceContext ctx(*rec);

    AxisDivisors gyro;
    REQUIRE(gyro.bind(ctx, {d::kCalibrationGyroScaleX, d::kCalibrationGyroScaleY, d::kCalibrationGyroScaleZ}));
    CHECK(gyro.value == std::array<float, 3>{2.0F, 4.0F, 8.0F});
    CHECK(boundTo(*rec, d::kCalibrationGyroScaleX) == &gyro.value[0]);
    CHECK(boundTo(*rec, d::kCalibrationGyroScaleY) == &gyro.value[1]);
    CHECK(boundTo(*rec, d::kCalibrationGyroScaleZ) == &gyro.value[2]);

    std::array<float, 3> axes{8.0F, 8.0F, 8.0F};
    gyro.apply(axes);
    CHECK(axes == std::array<float, 3>{4.0F, 2.0F, 1.0F});
}

TEST_CASE("Axis divisors: a table binds and applies each row to its own field")
{
    auto rec = makeRecord();
    setBoot(*rec, d::kCalibrationAccelScaleX, 10.0F);
    setBoot(*rec, d::kCalibrationMagScaleZ, 0.5F);
    core::InstanceContext ctx(*rec);

    constexpr std::array<AxisDivisorRow<TwoFields>, 2> table{{
        {&TwoFields::a, {d::kCalibrationAccelScaleX, d::kCalibrationAccelScaleY, d::kCalibrationAccelScaleZ}},
        {&TwoFields::b, {d::kCalibrationMagScaleX, d::kCalibrationMagScaleY, d::kCalibrationMagScaleZ}},
    }};
    std::array<AxisDivisors, 2> divisors;
    REQUIRE(mod_imu_bno055::bindAxisDivisors(ctx, table, divisors));
    CHECK(boundTo(*rec, d::kCalibrationAccelScaleY) == &divisors[0].value[1]);
    CHECK(boundTo(*rec, d::kCalibrationMagScaleZ) == &divisors[1].value[2]);

    TwoFields sample{{20.0F, 3.0F, 3.0F}, {7.0F, 7.0F, 1.0F}};
    mod_imu_bno055::applyAxisDivisors(table, divisors, sample);
    CHECK(sample.a[0] == doctest::Approx(2.0F));
    CHECK(sample.a[1] == doctest::Approx(3.0F / divisors[0].value[1]));
    CHECK(sample.b[0] == doctest::Approx(7.0F / divisors[1].value[0]));
    CHECK(sample.b[2] == doctest::Approx(2.0F));

    // A repeated bind of the same param is refused.
    AxisDivisors again;
    CHECK_FALSE(again.bind(ctx, {d::kCalibrationAccelScaleX, d::kCalibrationAccelScaleY, d::kCalibrationAccelScaleZ}));
}
