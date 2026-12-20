#pragma once

#include <array>
#include <cstdint>

#include "core/instance.hpp"

namespace mod_imu_bno055 {

// Live per-axis measurement divisors (imu_i2c D-26): three params bound to
// one 3-vector field of a sample. I2 moves it into mod_imu_i2c.
struct AxisDivisors {
    std::array<float, 3> value{};

    /// Binds the x, y and z divisor params, in that order.
    bool bind(core::InstanceContext &ctx, const std::array<uint16_t, 3> &ids)
    {
        return ctx.bindParam(ids[0], &value[0]) && ctx.bindParam(ids[1], &value[1]) &&
               ctx.bindParam(ids[2], &value[2]);
    }

    /// Divides each axis by its own divisor.
    void apply(std::array<float, 3> &axes) const
    {
        for (size_t i = 0; i < axes.size(); ++i) {
            axes[i] /= value[i];
        }
    }
};

/// One row of a model's divisor table: the sample field it divides and its
/// x, y and z param ids.
template <typename Sample>
struct AxisDivisorRow {
    std::array<float, 3> Sample::*field;
    std::array<uint16_t, 3> ids;
};

/// Binds one `AxisDivisors` per table row, in table order.
template <typename Sample, size_t N>
bool bindAxisDivisors(core::InstanceContext &ctx, const std::array<AxisDivisorRow<Sample>, N> &table,
                      std::array<AxisDivisors, N> &divisors)
{
    for (size_t i = 0; i < N; ++i) {
        if (!divisors[i].bind(ctx, table[i].ids)) {
            return false;
        }
    }
    return true;
}

/// Applies each row's divisors to its field of `sample`.
template <typename Sample, size_t N>
void applyAxisDivisors(const std::array<AxisDivisorRow<Sample>, N> &table,
                       const std::array<AxisDivisors, N> &divisors, Sample &sample)
{
    for (size_t i = 0; i < N; ++i) {
        divisors[i].apply(sample.*table[i].field);
    }
}

} // namespace mod_imu_bno055
