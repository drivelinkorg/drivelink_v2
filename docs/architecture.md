# DriveLink architecture

The device, an ESP32-S3 or an STM32H723, owns the control loops, hardware and
saved configuration. The host discovers the device's module and item descriptors
at connect time. A new module implements its behavior in firmware and declares
its interface in YAML; the generic host can then discover, read and control it
through the existing services.
[Firmware](../firmware/README.md) · [Adding a module](adding-a-module.md)

```mermaid
flowchart LR
    AuxC["Aux controller"]
    Device["Device: core and modules"]
    Local["Direct GUI or CLI"]
    Agent["Linux agent"]
    Remote["Remote GUI or CLI"]
    ROS["ROS 2 hardware plugin"]
    AuxC <-->|"SPI or I2C"| Device
    Local <-->|"Serial"| Device
    Agent <-->|"Serial"| Device
    Remote <-->|"TCP"| Agent
    ROS <-->|"TCP"| Agent
```

| Part | Owns | More |
|---|---|---|
| **Firmware core** | Layout, loop scheduling, safety and services such as groups, capture and test generation. It is the same code on both device targets | [Core](../firmware/components/core/README.md), [targets](../firmware/README.md) |
| **Aux controller** | More motors, servos and encoders on a second MCU (ESP32-S3 or STM32F411), which the device drives over a board-internal link through its own module types | [Aux firmware](../aux_controller/common/README.md), [aux link](protocol/aux-link.md) |
| **Virtual device** | The same core with native platform backends, mock modules, and the targets' real modules on models of either board's hardware, so host workflows run without a physical device | [vdev](../host/vdev/README.md) |
| **Update library** | The signed list of versions, downloads and their cache, package records, the check whether firmware fits a device, and the installation with a backup before it. Built on libdrivelink, which doesn't know it. The CLI uses it | [Library](../host/update/README.md) |
| **libdrivelink** | Connections, request execution, typed services and discovered snapshots. The CLI formats their results; the GUI uses them for device setup, monitoring and tuning. On a direct bench link the application opens serial itself | [Library](../host/libdrivelink/README.md), [CLI](../host/cli/README.md), [GUI](../host/gui/README.md) |
| **Agent** | On the robot, the device link, so ROS and remote operator tools can share it. It arbitrates commands with a per-device lease, routes each client's groups and shares its device clock model. A ROS restart leaves it available to other clients | [Agent](../host/agent/README.md), [protocol](protocol/agent.md) |
| **ROS 2 hardware plugin** | The mapping of device instances to joints and sensors, through the agent, with session I/O outside the real-time update loop. The bring-up package supplies the robot launch and controller configuration | [Plugin](../host/ros/drivelink_hardware/README.md), [bring-up](../host/ros/drivelink_bringup/README.md) |

- **Contracts:** the [wire specifications](protocol/) define messages and device
  behaviour.
- **Pending verification:** the
  [open hardware checks](../plans/hardware-checks/README.md).
- **Why it is this way:** the [decision index](decisions/README.md) and the
  [retired plan archive](https://github.com/drivelinkorg/drivelink_v2/tree/5027f7ab079f423ec29ab62528ca7dd3919473c8/plans/archive)
  (removed from the tree; linked at commit 5027f7a).
