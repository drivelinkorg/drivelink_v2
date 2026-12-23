// The runtime's SeamHal against fake seam backends and a fake BoardIo: the
// S3 aux's open, close, pin-release and write behaviour (aux_controller/D-11).

#include <cstdint>
#include <string>
#include <vector>

#include "doctest.h"

#include "aux_test/fake_seams.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"
#include "drivelink/protocol/aux_link/cyclic.hpp"

using namespace drivelink::aux_runtime;
using aux_test::fakeSeams;
using Lines = std::vector<std::string>;
namespace ac = drivelink::aux_common;
namespace wire = drivelink::protocol::aux_link;

namespace {

ac::ResolvedChannel motorChannel(uint8_t unit)
{
    ac::ResolvedChannel r;
    r.config.cls = wire::ChannelClass::Motor;
    r.config.motor = {.pwm_pin = 4, .dir_pin = 5, .pwm_freq_hz = 20000, .unit = unit};
    r.pins[0].unit = unit;
    return r;
}

ac::ResolvedChannel closedLoopChannel()
{
    ac::ResolvedChannel r = motorChannel(1);
    r.config.cls = wire::ChannelClass::ClosedLoop;
    r.config.encoder = {.pin_a = 6, .pin_b = 7, .pullup = true, .glitch_ns = 1000, .unit = 3};
    r.pins[2].unit = 3;
    return r;
}

ac::ResolvedChannel encoderChannel()
{
    ac::ResolvedChannel r;
    r.config.cls = wire::ChannelClass::Encoder;
    r.config.encoder = {.pin_a = 8, .pin_b = 9, .pullup = false, .glitch_ns = 0, .unit = 2};
    r.pins[0].unit = 2;
    return r;
}

ac::ResolvedChannel servoChannel(uint16_t freq_hz)
{
    ac::ResolvedChannel r;
    r.config.cls = wire::ChannelClass::Servo;
    r.config.servo = {.pwm_pin = 10, .pwm_freq_hz = freq_hz, .unit = 5, .ledc_timer = 1};
    r.pins[0].unit = 5;
    r.pins[0].sub_unit = 1;
    return r;
}

struct Fixture {
    Fixture() { aux_test::resetFakeSeams(); }
    aux_test::FakeBoardIo io;
    SeamHal hal{io};
};

} // namespace

TEST_CASE_FIXTURE(Fixture, "seam hal: a motor opens forced, written 0, then released")
{
    REQUIRE(hal.motorOpen(0, motorChannel(2)));
    CHECK(fakeSeams().take() == Lines{"pwm 2 open 4 5 20000 forced", "pwm 2 write 0", "pwm 2 releaseForce"});
    CHECK(hal.openFailures().load() == 0);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a motor writes magnitude and sign as duty, DIR only on nonzero")
{
    REQUIRE(hal.motorOpen(0, motorChannel(0)));
    fakeSeams().take();
    hal.motorWrite(0, static_cast<uint16_t>(wire::kDutyFullScale), false);
    hal.motorWrite(0, static_cast<uint16_t>(wire::kDutyFullScale / 2U), true);
    // A zero is a zero duty (-0 reversed: the seam leaves DIR as it is),
    // never a force.
    hal.motorWrite(0, 0, true);
    hal.motorWrite(0, 0, false);
    CHECK(fakeSeams().take() == Lines{"pwm 0 write 1", "pwm 0 write -0.499985", "pwm 0 write -0", "pwm 0 write 0"});
    // A channel that isn't open is never written.
    hal.motorWrite(1, 100, false);
    CHECK(fakeSeams().take().empty());
    fakeSeams().write_error = 259;
    hal.motorWrite(0, 100, false);
    CHECK(hal.writeErrors().load() == 1);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a motor close forces, destroys and releases PWM and DIR")
{
    REQUIRE(hal.motorOpen(3, motorChannel(1)));
    fakeSeams().take();
    hal.motorClose(3);
    CHECK(fakeSeams().take() == Lines{"pwm 1 forceLow", "pwm 1 destroy", "io release 4", "io release 5"});
    hal.motorClose(3); // only an opened channel is closed
    hal.motorWrite(3, 100, false);
    CHECK(fakeSeams().take().empty());
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a refused motor open releases its pins and counts")
{
    SUBCASE("the backend refuses")
    {
        fakeSeams().fail_pwm_open = 259;
        CHECK_FALSE(hal.motorOpen(0, motorChannel(0)));
        CHECK(fakeSeams().take() == Lines{"pwm 0 open 4 5 20000 forced", "pwm 0 destroy", "io release 4",
                                          "io release 5", "io refused motor 0 259"});
    }
    SUBCASE("the zero write fails")
    {
        fakeSeams().fail_first_write = 258;
        CHECK_FALSE(hal.motorOpen(0, motorChannel(0)));
        CHECK(fakeSeams().take() == Lines{"pwm 0 open 4 5 20000 forced", "pwm 0 write 0", "pwm 0 destroy",
                                          "io release 4", "io release 5", "io refused motor 0 258"});
    }
    SUBCASE("the release fails")
    {
        fakeSeams().fail_release = 257;
        CHECK_FALSE(hal.motorOpen(0, motorChannel(0)));
        CHECK(fakeSeams().take() == Lines{"pwm 0 open 4 5 20000 forced", "pwm 0 write 0", "pwm 0 releaseForce",
                                          "pwm 0 destroy", "io release 4", "io release 5", "io refused motor 0 257"});
    }
    CHECK(hal.openFailures().load() == 1);
    hal.motorWrite(0, 100, false); // a refused channel is never written
    hal.motorClose(0);
    CHECK(fakeSeams().take().empty());
}

TEST_CASE_FIXTURE(Fixture, "seam hal: output pins get their drive after the open and before the force is released")
{
    constexpr drivelink::hwcaps::DriveLevelDesc low{.level = drivelink::hwcaps::DriveLevel::Low};
    constexpr drivelink::hwcaps::DriveLevelDesc high{.level = drivelink::hwcaps::DriveLevel::High};
    auto motor = motorChannel(0);
    motor.drives = {&low, &high};
    auto servo = servoChannel(50);
    servo.drives = {&high};
    SUBCASE("a motor and a servo")
    {
        REQUIRE(hal.motorOpen(0, motor));
        CHECK(fakeSeams().take() == Lines{"pwm 0 open 4 5 20000 forced", "pwm 0 write 0", "drive 4 1", "drive 5 3",
                                          "pwm 0 releaseForce"});
        REQUIRE(hal.servoOpen(1, servo));
        const Lines lines = fakeSeams().take();
        REQUIRE(lines.size() == 2);
        CHECK(lines[1] == "drive 10 3");
        hal.setPinDrive(13, high);
        CHECK(fakeSeams().take() == Lines{"drive 13 3"});
        CHECK(hal.writeErrors().load() == 0);
    }
    SUBCASE("a failed drive refuses the open, still forced")
    {
        fakeSeams().drive_error = 259;
        CHECK_FALSE(hal.motorOpen(0, motor));
        CHECK(fakeSeams().take() == Lines{"pwm 0 open 4 5 20000 forced", "pwm 0 write 0", "drive 4 1", "pwm 0 destroy",
                                          "io release 4", "io release 5", "io refused motor 0 259"});
        CHECK_FALSE(hal.servoOpen(1, servo));
        CHECK(hal.openFailures().load() == 2);
        hal.setPinDrive(13, high);
        CHECK(hal.writeErrors().load() == 1);
    }
}

TEST_CASE_FIXTURE(Fixture, "seam hal: encoders open on the resolved counter, sample, and close")
{
    fakeSeams().counts[3] = 42;
    REQUIRE(hal.encoderOpen(1, closedLoopChannel()));
    CHECK(fakeSeams().take() == Lines{"quad 3 open 6 7 pullup 1000"});
    REQUIRE(hal.encoderOpen(2, encoderChannel()));
    CHECK(fakeSeams().take() == Lines{"quad 2 open 8 9 nopull 0"});

    int32_t count = 0;
    CHECK(hal.encoderSample(1, count));
    CHECK(count == 42);
    fakeSeams().counts[3] = -7;
    CHECK(hal.encoderRead(1) == -7);

    // A failed read reports false (the bank's feedback fault path) and
    // repeats the last good count.
    fakeSeams().read_error = 263;
    CHECK_FALSE(hal.encoderSample(1, count));
    CHECK(count == -7);
    CHECK(hal.encoderRead(1) == -7);
    CHECK(hal.writeErrors().load() == 2);
    CHECK_FALSE(hal.encoderSample(5, count)); // not open

    fakeSeams().read_error = 0;
    hal.encoderClose(1);
    CHECK(fakeSeams().take() == Lines{"quad 3 destroy", "io release 6", "io release 7"});
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a refused encoder open releases A and B")
{
    SUBCASE("the backend refuses")
    {
        fakeSeams().fail_quadrature_open = 259;
        CHECK_FALSE(hal.encoderOpen(2, encoderChannel()));
        CHECK(fakeSeams().take() ==
              Lines{"quad 2 open 8 9 nopull 0", "io release 8", "io release 9", "io refused encoder 2 259"});
    }
    SUBCASE("the first read fails")
    {
        fakeSeams().read_error = 263;
        CHECK_FALSE(hal.encoderOpen(2, encoderChannel()));
        CHECK(fakeSeams().take() == Lines{"quad 2 open 8 9 nopull 0", "quad 2 destroy", "io release 8",
                                          "io release 9", "io refused encoder 2 263"});
    }
    CHECK(hal.openFailures().load() == 1);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: servo pulses convert at the backend's resolution")
{
    SUBCASE("14 bits (the S3's LEDC)")
    {
        REQUIRE(hal.servoOpen(0, servoChannel(50)));
        CHECK(fakeSeams().take() == Lines{"servo 5 open timer 1 pin 10 50 stopped"});
        hal.servoWrite(0, 1500);
        hal.servoWrite(0, 1000);
        hal.servoWrite(0, 0);
        CHECK(fakeSeams().take() == Lines{"servo 5 duty 1229", "servo 5 duty 819", "servo 5 stop"});
    }
    SUBCASE("16 bits (STM32 timers)")
    {
        fakeSeams().servo_resolution_bits = 16;
        REQUIRE(hal.servoOpen(0, servoChannel(50)));
        fakeSeams().take();
        hal.servoWrite(0, 1500);
        hal.servoWrite(0, 1000);
        CHECK(fakeSeams().take() == Lines{"servo 5 duty 4915", "servo 5 duty 3277"});
    }
    hal.servoWrite(1, 1500); // not open
    CHECK(fakeSeams().take().empty());
    fakeSeams().write_error = 259;
    hal.servoWrite(0, 1500);
    CHECK(hal.writeErrors().load() == 1);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a servo close stops, destroys and releases its pin; a refused open releases it")
{
    REQUIRE(hal.servoOpen(2, servoChannel(333)));
    fakeSeams().take();
    hal.servoClose(2);
    CHECK(fakeSeams().take() == Lines{"servo 5 stop", "servo 5 destroy", "io release 10"});
    hal.servoClose(2);
    CHECK(fakeSeams().take().empty());

    fakeSeams().fail_servo_open = 259;
    CHECK_FALSE(hal.servoOpen(2, servoChannel(333)));
    CHECK(fakeSeams().take() ==
          Lines{"servo 5 open timer 1 pin 10 333 stopped", "io release 10", "io refused servo 2 259"});
    CHECK(hal.openFailures().load() == 1);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: a reopen frees the old backend before the new one opens, like S3Hal")
{
    REQUIRE(hal.motorOpen(0, motorChannel(2)));
    REQUIRE(hal.encoderOpen(1, encoderChannel()));
    REQUIRE(hal.servoOpen(2, servoChannel(50)));
    fakeSeams().take();

    REQUIRE(hal.motorOpen(0, motorChannel(2)));
    CHECK(fakeSeams().take() ==
          Lines{"pwm 2 destroy", "pwm 2 open 4 5 20000 forced", "pwm 2 write 0", "pwm 2 releaseForce"});
    REQUIRE(hal.encoderOpen(1, encoderChannel()));
    CHECK(fakeSeams().take() == Lines{"quad 2 destroy", "quad 2 open 8 9 nopull 0"});
    REQUIRE(hal.servoOpen(2, servoChannel(50)));
    CHECK(fakeSeams().take() == Lines{"servo 5 destroy", "servo 5 open timer 1 pin 10 50 stopped"});
    CHECK(hal.openFailures().load() == 0);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: the driver enable and straps go to the board")
{
    hal.setDriverEnable(true);
    CHECK(io.enable);
    hal.setDriverEnable(false);
    CHECK_FALSE(io.enable);
    CHECK(fakeSeams().take() == Lines{"io enable 1", "io enable 0"});
    io.enable_error = 259;
    hal.setDriverEnable(true);
    CHECK(hal.writeErrors().load() == 1);
    io.straps = 0b10;
    CHECK(hal.readStraps() == 0b10);
}

TEST_CASE_FIXTURE(Fixture, "seam hal: channels out of range never open")
{
    const auto channels = static_cast<uint8_t>(wire::kMaxChannels);
    CHECK_FALSE(hal.motorOpen(channels, motorChannel(0)));
    CHECK_FALSE(hal.encoderOpen(channels, encoderChannel()));
    CHECK_FALSE(hal.servoOpen(channels, servoChannel(50)));
    CHECK(fakeSeams().take().empty());
    CHECK(hal.openFailures().load() == 0);
}
