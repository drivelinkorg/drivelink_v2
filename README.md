# DriveLink v2

DriveLink is a robot motion stack for the ESP32-S3 and the STM32H723. The firmware runs motor control and reads encoder and inertial sensor feedback in configurable loops. Over a serial link (UART or USB), the device describes its modules, the values they expose, and the commands they accept. Host tools use those descriptions to discover and work with new module types.

To install a release and operate a device, start with the [user guide](https://drivelinkorg.github.io/drivelink_v2/). Releases have firmware packages for the ESP32-S3; the STM32H723 is built from source. To build or test from source, [set up a PC](docs/setup.md), then use the [development guide](docs/development.md).

**Hardware status.** The [open hardware checks](plans/hardware-checks/README.md) are the motor, IMU, Pi and robot verification that remains. The [hardware log](plans/hardware-log.md) records completed runs.

## Repository map

| Area | What lives there |
|---|---|
| [Firmware](firmware/README.md) | The ESP32-S3 (ESP-IDF 5.5.2) and STM32H723 (bare-metal CMake) targets, control loops, hardware drivers, and firmware tests. |
| [Aux controller](aux_controller/common/README.md) | Firmware for a second MCU that adds motors, servos and encoders to the device. |
| [Shared protocol](protocol/README.md) | C++20 frame scanner and wire codecs, plus headers generated from the [protocol definitions](protocol/defs/). |
| [Hardware capabilities](hwcaps/README.md) | MCU and board pin tables. |
| [Host](host/README.md) | C++23 library, CLI, virtual device, desktop GUI, Linux agent, and ROS 2 integration. |
| [HIL fixture](fixture/README.md) | RP2350 firmware that tests boards on the bench. |
| [User guide](guide/CLAUDE.md) | Astro 7 and Starlight documentation site. |
| [Docs](docs/README.md) | The index of the developer docs: [architecture](docs/architecture.md), [wire specifications](docs/protocol/), [adding a module type](docs/adding-a-module.md) and more. |
| [Tools](tools/) | Generators, validation, guide build, packaging, and bench builds. |
| [Plans](plans/) | Pending hardware checks, the bench log and the plans for work in progress. |

## Validation

From the repository root, run the test closest to the change while coding, and the quick check before a push (about a minute, no compiling):

```bash
python tools/dev.py native test "part of a test name"
python tools/validate.py quick
```

CI is the only gate: on a pull request it runs the jobs the change touches (a draft leaves out the slow ones, the `ci:full` label runs every job), and all of them must pass before a merge. `python tools/validate.py full` runs every check but is never required. See [which checks to run](docs/development.md#checks-before-a-pr), the [checks and their toolchains](docs/development.md#validation-toolsvalidatepy) and the [repository rules](CLAUDE.md).

## Licence

DriveLink is licensed under the Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE). Contributions are accepted under the same licence.
