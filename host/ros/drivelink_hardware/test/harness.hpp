#pragma once
// Test harness for the drivelink_hardware integration test (Linux only): one
// drivelink-vdev with the example layout, behind one drivelink-agent, plus a
// second agent client that plays the GUI. The programs come from the
// environment (DRIVELINK_VDEV, DRIVELINK_AGENT, DRIVELINK_CLI; CMakeLists.txt
// sets them from the host superbuild). Every wait is bounded; a failure throws
// HarnessError with the step, the child's recent stderr and its exit status.
//
// The example layout (set up on the vdev directly, before the agent starts,
// with the CLI: add, set, save, reboot, then wait for no pending reboot):
//   control loop (loop 0):
//     actuator.mock  "left_act",  feedback.mock "left_fb"  (actuator -> left_act)
//     actuator.mock  "right_act", feedback.mock "right_fb" (actuator -> right_act)
//     controller.cascade_pid "left"  (actuator -> left_act,  feedback -> left_fb),  mode velocity
//     controller.cascade_pid "right" (actuator -> right_act, feedback -> right_fb), mode velocity
//     (H4b: both controllers also get velocity and position gains, saved, so
//     that velocity_sp and position_sp make the mock plant track within the
//     tolerances test_integration uses; duty_sp drives it open loop)
//   sensor loop (the lowest non-realtime loop that imu.i2c's loop mask allows):
//     bus.i2c "imu_bus" (unit 0, SDA 8, SCL 9)
//     imu.i2c "imu" (bus -> imu_bus; model bno055 at 0x28 or mpu6050 at
//     0x68, vdev's simulated sensors turning at 0.1 rad/s; imu_i2c I4)
// Type ids, item ids and ref params come from the device (the CLI's `types`
// and `items` commands), never literals copied from the YAML, except where the
// CLI needs a numeric id it has just looked up.
#include <drivelink/session.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace drivelink_hardware::test
{
struct HarnessError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

/// Polls `predicate` every `step`; false when it did not hold within `limit`.
template <class F>
bool waitFor(F predicate, std::chrono::milliseconds limit, std::chrono::milliseconds step = std::chrono::milliseconds(10))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    for (;;)
    {
        if (predicate()) { return true; }
        if (std::chrono::steady_clock::now() >= deadline) { return false; }
        std::this_thread::sleep_for(step);
    }
}

enum class WheelLayout { Mock, RawAux, ClosedLoopAux };

/// The IMU's model and, with the BNO055, its startup_mode (OPR_MODE); -1 keeps
/// the default (12, NDOF).
struct ImuSetup
{
    bool mpu6050 = false;
    int startup_mode = -1;
};

class Harness
{
  public:
    // Starts the vdev (fresh temporary state dir, a free loopback port; waits
    // for its READY line), lays out the example, then starts the agent with a
    // random 24-hex-digit token, owning the vdev as alias "robot" on a free
    // loopback port (waits for READY and for the device to be online in a
    // lobby device list).
    //
    // pty = false (default): the vdev listens on loopback TCP, and drops the
    // link when it reboots (the agent sees the device go offline). pty = true:
    // `drivelink-vdev --pty`, READY `serial:///dev/pts/N`; the port survives a
    // reboot, so a reboot reaches the device's clients as a Boot event, not as
    // device loss. The CLI, the library and the agent (--device
    // robot=serial:///dev/pts/N) take the serial:// endpoint the same way.
    //
    // RawAux uses separate PWM/DIR and quadrature channels on link.aux.
    // ClosedLoopAux places each cascade and its motor and encoder on one
    // channel. Both use bus.sim ("aux_bus") under one link.aux node ("aux0")
    // with a 200 ms link timeout and keep the same controller labels and
    // mapped item names. setParam("aux_bus", "loss_permille", 1000) cuts the
    // link: every exchange is lost while the simulated aux runs on. 0 mends it.
    //
    // `imu` is applied before the save.
    static std::unique_ptr<Harness> start(bool pty = false, WheelLayout wheels = WheelLayout::Mock,
                                          ImuSetup imu = {});
    ~Harness(); // SIGTERM to the agent, then the vdev; SIGKILL after 5 s; removes the temp dir

    Harness(const Harness &) = delete;
    Harness &operator=(const Harness &) = delete;

    const std::string &agentEndpoint() const; // "tcp://127.0.0.1:<port>"
    const std::string &token() const;
    static constexpr const char *kDevice = "robot";

    // A URDF holding only the <ros2_control> block for the plugin, for
    // hardware_interface::ResourceManager:
    //   <robot name="test"><ros2_control name="<component>" type="system">
    //     <hardware><plugin>drivelink_hardware/DriveLinkSystem</plugin>
    //       agent, token (inline), device=robot, plus `extra_hardware_params`
    //       (raw <param> XML appended verbatim)</hardware>
    //   (with a <link> per wheel, a base_link and continuous <joint>s outside
    //   the block, which the URDF parser needs)
    //     <joint name="left_wheel"><param name="instance">left</param>
    //       <state_interface name="position"/><state_interface name="velocity"/></joint>
    //     <joint name="right_wheel"> ... instance right, the same interfaces </joint>
    //     <sensor name="imu"><param name="instance">imu</param>
    //       orientation.x/y/z/w, angular_velocity.x/y/z, linear_acceleration.x/y/z</sensor>
    //   </ros2_control></robot>
    std::string urdf(const std::string &component = "drivelink", const std::string &extra_hardware_params = {}) const;

    // H4b: a URDF with chosen joints. Each joint is written as
    //   <joint name="NAME"><param name="instance">INSTANCE</param> EXTRA
    //     <state_interface name="S"/>... <command_interface name="C"/>... </joint>
    // (EXTRA: raw <param> XML appended verbatim), with its <link> and
    // continuous <joint> outside the block as in urdf(); the IMU sensor is
    // added as in urdf() when `imu` is true.
    struct JointSpec
    {
        std::string name;
        std::string instance;
        std::vector<std::string> state{"position", "velocity"};
        std::vector<std::string> command;
        std::string extra_params;
    };
    std::string urdf(const std::string &component, const std::string &extra_hardware_params,
                     const std::vector<JointSpec> &joints, bool imu = true) const;
    // Raw <param> XML that every later urdf() appends to the IMU sensor, after
    // its instance (imu_i2c/D-31: <param name="orientation">unknown</param>).
    void setImuParams(std::string xml);

    // --- H4b helpers on the GUI client (gui()); each opens it if needed. ---
    // The newest status-stream frame the GUI client has seen (it observes the
    // status stream from the moment gui() opens it): arm_state (0 disarmed,
    // 1 armed) and last_disarm_reason (core.md: Boot 0, Explicit 1, Watchdog 2,
    // Fault 3, LoopStalled 4, Shutdown 5). waitArm waits (bounded) until a
    // status frame received after the call shows `armed`, else HarnessError.
    struct ArmStatus
    {
        uint8_t arm_state = 0;
        uint8_t last_disarm_reason = 0;
        uint8_t flags = 0; // status flags (fault_latched 1, ...)
    };
    ArmStatus armStatus(std::chrono::milliseconds wait = std::chrono::milliseconds(2000));
    ArmStatus waitArm(bool armed, std::chrono::milliseconds timeout = std::chrono::milliseconds(3000));
    // last_disarm_reason at every armed -> not armed transition the GUI client
    // has seen, oldest first. (A later DISARM of a disarmed device, such as the
    // agent's at a lease end, overwrites the status's reason.)
    std::vector<uint8_t> disarmReasons();
    // A param of an instance found by label, read through the GUI client
    // (Client::get), as a double (enums and integers by value, f32 by bit cast).
    double param(const std::string &label, const std::string &item);
    // The enum entry name of an Enum param (e.g. mode -> "velocity").
    std::string enumParam(const std::string &label, const std::string &item);
    // A live write of an Enum param by entry name, through the GUI client
    // (any client may write params). Throws on an unknown entry or a refusal.
    void setEnumParam(const std::string &label, const std::string &item, const std::string &entry);
    // A live write of a number param (or a bool as 0 or 1), as param() reads it.
    // Throws on a refusal.
    void setParam(const std::string &label, const std::string &item, double value);
    // A diagnostic code by name (e.g. "LinkDown") for an instance found by label:
    // whether it is active now, and whether it has occurred since the device's
    // boot. Throws when the instance's type has no such code.
    struct Diagnostic
    {
        bool occurred = false;
        bool active = false;
    };
    Diagnostic diagnostic(const std::string &label, const std::string &code);
    // Runs a loop action of an instance found by label through the GUI client
    // (Client::action), args as f32/bool bits by the action's descriptor order
    // (the test passes them already encoded). Throws on a refusal.
    void action(const std::string &label, const std::string &item, std::array<uint32_t, 4> args = {});
    // DISARM and ACK_FAULT from the GUI client (any client may do both).
    void disarm();
    void acknowledgeFault();

    // A second agent client of the device (a drivelink::Session with
    // AgentHello kind Gui (1), client_name "harness-gui"), opened on demand.
    // The test drives it with the library: agentLeaseTake / agentLeaseRelease,
    // Client::set for live params, Client::subConfigure + subscribeBuffer to
    // observe the same signals the plugin maps.
    drivelink::Session &gui();
    void closeGui();

    // Stops the agent (SIGTERM, waits for exit). Its clients get Closing.
    void stopAgent();

    // The vdev's scenario control file (vdev --scenario-file, host/vdev/README.md):
    // a write of `<sequence> <action>` (e.g. `1 loop-stall 0 4000`) runs the
    // action once; the file is replaced atomically.
    void vdevScenario(unsigned sequence, const std::string &action);
    // The aux layouts: true when the duty and the driver enable of both simulated
    // motor channels are off (the scenario action `aux-outputs`).
    bool auxOutputsOff(unsigned sequence);

    // The children's recent stderr and exit status, for failure messages.
    std::string diag() const;

  private:
    Harness();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace drivelink_hardware::test
