# imu.i2c panels

The GUI's custom **Calibration** tab for `imu.i2c`, shown next to Params on
Layout. It has one panel per sensor model (imu_i2c/D-65):

| Running `model` | Shows |
|---|---|
| `bno055`, or no `model` param | The calibration panel: levels, profile files, Read and Apply. The [IMU contract](../../../../docs/protocol/imu.md#calibration-actions-and-persistence) defines the blob, the three calibration actions and persistence |
| `mpu6050` | [The MPU6050 panel](#the-mpu6050-panel): orientation and the gyro bias |
| Any other | A short note; it sends nothing |

- **Loading.** Layout finds a panel by the device's type name
  (`DriveLink/Modules/<type name>/Panel.qml`, compiled in by
  [`../CMakeLists.txt`](../CMakeLists.txt)).
- **Backend.** The panel uses only the generic backend surface; see the
  [GUI rules](../../CLAUDE.md#custom-panels).
- **Running values.** `model` comes from the layout node's `enumParams` map and
  the gyro bias from its `numberParams` map (imu_i2c/D-64): the configured
  entry of every such param, else the pending one, so the Params tab filter
  never hides them.

## Source map

| File | Role |
|---|---|
| `Panel.qml` | What Layout loads: picks the panel by the running model, or shows the note |
| `PanelDevice.qml` | Shared by both panels: the instance and its sensor state, its actions by name, sending one once, the per-instance memory and Last operation |
| `CardColumns.qml` | Both panels' two columns of cards |
| `calibration.hpp/.cpp` | Typed logic (Qt Core): which content the panel shows for the model (`panelContent`), the blob, the PC file, the import review, sensor state from live signals, guidance, the orientation projection and the write → apply sequence |
| `calibration_qml.hpp/.cpp` | QML singleton `ImuCalibration` (`import DriveLink.Modules.ImuI2c`): converts maps at the boundary and keeps the per-instance memory, one per engine. Registered by [`../register.cpp`](../register.cpp) (`calibrationQml`) |
| `gyro_bias.hpp/.cpp` | Typed logic of the MPU6050 panel: the rates and the bias, what blocks a capture and the states of one |
| `Mpu6050Panel.qml`, `GyroBiasCard.qml` | The MPU6050 panel: its state and its one device call, and the bias card |
| `CalibrationPanel.qml` | The BNO055 panel. Owns state and every device call through the backend; its header is the cards' contract |
| `ApplyDialog.qml` | The Apply review; accepting it calls `CalibrationPanel.confirmApply()` |
| `StatusBanner`, `LevelsRow`, `OrientationCard`, `GuidanceCard`, `FileCard`, `OperationCard` | Drawing only. The MPU6050 panel uses `OrientationCard` and `OperationCard` too |

## The MPU6050 panel

- **Orientation.** The same card and states as [below](#live-view), with the
  MPU6050's Euler convention: right-handed Z-Y-X, and a yaw that is relative and
  drifts.
- **Gyro bias.** In °/s: the live rate (the bias in use already taken off), the
  bias in use, and the bias before the last capture that ran
  or may have run.
- **Capture** runs
  [`calibrate_gyro_bias`](../../../../docs/protocol/imu.md#model-mpu6050), which
  pauses the sensor loop for about 1 s.
  1. It opens an inline step that asks whether the robot is standing still,
     because the device takes a slow, steady turn for bias (imu_i2c/D-66).
     Cancel sends nothing.
  2. Start sends the action once. It needs live data and passes the generic
     paused-action rule.
  3. "Captured" needs the reply and then two new valid sample counts, as for
     [Apply](#read-import-and-apply). Save keeps the bias across a reboot.
- **Refused** (the sensor moves, or a failed transfer): the panel shows the
  device's reason, and the bias is unchanged.
- **No reply, or the panel closed mid-capture:** recorded as "may have run".
  Nothing is sent again.

## Live view

Layout's live group (about 10 Hz) supplies the four levels, roll/pitch/yaw in
degrees as the device reports them (for the BNO055 the Windows convention:
heading increases clockwise), the quaternion, and the sensor's X/Y/Z axes rotated by the
quaternion in a fixed isometric view.

| State | When | Shows |
|---|---|---|
| Live | Fresh valid samples | Everything |
| Waiting | No sample yet | No pose, dashes |
| Stale | Samples stopped or `valid` is 0 | The last pose frozen and marked, levels Unavailable |
| Unavailable | Not running, no telemetry | |

Levels show only in a mode with calibration status (`available` bit 8).

## Read, import and apply

- **Read from IMU** (`calibration_read`) needs live data and all four levels at
  3. It also stages the profile on the device, which then shows Unsaved.
- **Export** writes the last read, with the provenance captured when it was
  read, to a file on this PC.
- **Import** validates a file locally and sends nothing.
- **Apply** opens a review: target device and instance, the file and its origin,
  warnings, the mounting caution and the loop pause.
  1. It sends `calibration_write` with the blob and, only after an ok reply,
     `calibration_apply`. Each is sent once and never retried, and each step's
     outcome is kept. A refused or unanswered write never sends apply.
  2. "Applied" needs the apply reply and then two new valid sample counts,
     because a sample published before the action paused the loop can still
     arrive after the reply. After 3 s (`kConfirmMs`) without them the panel
     says so and keeps watching.
  3. Save keeps the calibration across a reboot.
- **Arming** does not gate the panel; the generic paused-action rule does, and
  the IMU runs in a non-real-time loop.
- **Shared aux loop.** Disarm before reading or applying a calibration on a loop
  that hosts `link.aux`. The device refuses paused actions there while armed.
- **Cancel and reconnect.** Cancel exists only before sending. Selecting another
  instance, a link loss or anything else that unloads the panel mid-operation
  records the operation as interrupted ("may have run; nothing further was
  sent").
- **Memory.** The imported file, the last read and the last operation are kept
  per device ID and instance while the GUI runs, so they survive reselection and
  reconnects; nothing is ever re-sent from them.
- **Files** are chosen in the shell's
  [embedded picker](../../README.md#embedded-file-picker), also while armed. The
  backend reads and writes them in the background and refuses more than 64 KiB
  (`kPanelFileBytes` in [`connection.hpp`](../../backend/connection.hpp)).
  - Import, Read, Export, Discard and Apply wait while a file is read or
    written. Stop waiting for the file frees them.
  - Selecting another instance drops an import (nothing was sent) and records an
    export as uncertain: the file may have been written.

## Calibration file (version 1)

UTF-8 JSON, suggested name `<device>-<instance>-<yyyymmdd-hhmmss>.imucal.json`:

```json
{
  "format": "drivelink.imu-calibration",
  "version": 1,
  "type": "imu.i2c",
  "model": "bno055",
  "created_utc": "2026-11-18T09:05:03Z",
  "source": {"device_id": "1cdbd446ff38", "device_name": "bench-rig", "instance": "imu",
             "firmware": "2.0.0", "gui": "drivelink-gui"},
  "levels": {"sys": 3, "gyro": 3, "accel": 3, "mag": 3},
  "actual_mode": 12,
  "has_sic": true,
  "accel": {"x": 12, "y": -7, "z": 25, "radius": 1000},
  "gyro": {"x": -2, "y": 1, "z": 0},
  "mag": {"x": 140, "y": -60, "z": 310, "radius": 680},
  "sic": [16384, 0, 0, 0, 16384, 0, 0, 0, 16384],
  "note": "left bracket, cable down"
}
```

- The file holds the blob's decoded fields with the blob's units and ranges; the
  blob is rebuilt from them, so the two never disagree.
- `source`, `levels` (at read time), `actual_mode` and `created_utc` are
  provenance. `note` is the operator's text, such as mounting or robot.
- The file holds no orientation, so no Euler convention applies to it.
- `type` is the instance's type name, and `model` the model the calibration
  belongs to: always `bno055` (imu_i2c/D-29). A file with no `model` is model
  `bno055`, and an older file with `"type": "imu.bno055"` reads as `imu.i2c`
  model `bno055`, so saved profiles still apply.
- A format change takes a new `version` number; this GUI reads version 1 only.

**Refused on import**, so nothing can be applied: not JSON, another `format` or
`version`, a missing or out-of-range value, `sic` not nine values, `type` not the
target's type name, or a `model` other than `bno055`. Unknown keys are ignored.

**Warnings** in the review, with Apply still possible: another device ID
(offsets belong to one physical sensor and its mounting), another instance
label, levels below 3 when read, or no device ID.

## Tests

CTest `gui-panels` (`gui_panel_tests` in
[`../../tests/test_panels.cpp`](../../tests/test_panels.cpp)):

| Covers | Tests |
|---|---|
| Logic | `calibrationBlob`, `calibrationFileFormat`, `calibrationModel`, `calibrationSensor`, `calibrationAxes`, `calibrationSequence` |
| The MPU6050's capture logic | `gyroBiasLogic` |
| The singleton | `calibrationQml` |
| The panel against vdev, on a `bus.i2c` and `imu.i2c` layout over the simulated BNO055 | `calibrationPanel` |
| Import and Export through the embedded picker while armed: Escape, DISARM during a slow read, Stop waiting, another instance | `calibrationFiles` |
| The MPU6050 panel against vdev's simulated MPU6050: a capture at rest, in a slow turn and refused in a fast one, Cancel, and unloading mid-capture | `gyroBiasPanel` |
| A real sensor, by hand | `benchCalibration` ([bench cases](../../README.md#tests)) |
