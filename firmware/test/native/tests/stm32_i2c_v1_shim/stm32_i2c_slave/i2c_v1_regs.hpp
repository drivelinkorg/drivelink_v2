#pragma once
// The I2C v1 register block for the target driver's register-model tests
// (test_stm32_f4_i2c_slave.cpp), in place of the driver's plain layout
// (firmware/platforms/stm32/i2c_v1_slave/regs/): every read and write calls
// into the test's model, so it can act as the peripheral (ADDR cleared by
// SR1 then SR2, STOPF by SR1 then a CR1 write, rc_w0 error flags, DR moving
// through the shift register, SWRST) and log the order of the accesses.
#include <cstdint>

namespace i2c_v1_shim {
enum class Reg : uint8_t { Cr1, Cr2, Oar1, Oar2, Dr, Sr1, Sr2, Ccr, Trise, Fltr };
/// The test defines these.
uint32_t read(Reg which);
void write(Reg which, uint32_t value);
} // namespace i2c_v1_shim

namespace stm32_i2c_slave::regs {

template <i2c_v1_shim::Reg kWhich>
struct Hooked {
    uint32_t unused = 0; ///< keeps the 4-byte register layout
    operator uint32_t() const { return i2c_v1_shim::read(kWhich); }
    Hooked &operator=(uint32_t v)
    {
        i2c_v1_shim::write(kWhich, v);
        return *this;
    }
    Hooked &operator=(const Hooked &other) // `r.CR1 = r.CR1`: a read, then a write
    {
        i2c_v1_shim::write(kWhich, static_cast<uint32_t>(other));
        return *this;
    }
};

struct Regs {
    Hooked<i2c_v1_shim::Reg::Cr1> CR1;
    Hooked<i2c_v1_shim::Reg::Cr2> CR2;
    Hooked<i2c_v1_shim::Reg::Oar1> OAR1;
    Hooked<i2c_v1_shim::Reg::Oar2> OAR2;
    Hooked<i2c_v1_shim::Reg::Dr> DR;
    Hooked<i2c_v1_shim::Reg::Sr1> SR1;
    Hooked<i2c_v1_shim::Reg::Sr2> SR2;
    Hooked<i2c_v1_shim::Reg::Ccr> CCR;
    Hooked<i2c_v1_shim::Reg::Trise> TRISE;
    Hooked<i2c_v1_shim::Reg::Fltr> FLTR;
};
static_assert(sizeof(Regs) == 40);

} // namespace stm32_i2c_slave::regs
