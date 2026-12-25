# IMU I2C (MPU6050) — Status

[Design](design.md) · [Roadmap](roadmap.md) · [Decisions](decisions.md) ·
[Workflow](workflow.md).

This file is the phase table only. The rules are in the
[agent workflow](../../docs/agent-workflow.md#statusmd) and
[workflow.md](workflow.md). A phase's plan is in `phase-<id>.md`; its
progress, validation results and handoff live in its PR description, and
`python tools/phases.py status imu_i2c` derives its state from that PR.
Each phase branches `imu_i2c-phase-<id>` from `main`.

States: planned, in progress, paused, merged. D and I are the difficulty
and importance ratings (1–10) of the agent workflow.

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| I0 | Design, decisions, roadmap and status |  | 2 | 7 | merged | [#328](https://github.com/drivelinkorg/drivelink_v2/pull/328) |
| I1 | Shared I2C register client and sample state | I0 | 4 | 8 | merged | [#329](https://github.com/drivelinkorg/drivelink_v2/pull/329) |
| I2 | `imu.i2c` in place, with a model setting | I1 | 5 | 7 | merged | [#330](https://github.com/drivelinkorg/drivelink_v2/pull/330) |
| I3 | MPU6050 model (MVP) | I2 | 7 | 10 | merged | [#335](https://github.com/drivelinkorg/drivelink_v2/pull/335) |
| I4 | Register-level IMU simulation on vdev | I3 | 6 | 7 | merged | [#342](https://github.com/drivelinkorg/drivelink_v2/pull/342) |
| I5 | Retire `imu.mock` | I4 | 4 | 5 | merged | [#389](https://github.com/drivelinkorg/drivelink_v2/pull/389) |
| I6 | Fusion | I3, I4 | 6 | 8 | merged | [#390](https://github.com/drivelinkorg/drivelink_v2/pull/390) |
| I7 | FIFO and the gyro-bias action | I3, I6 | 7 | 7 | merged | [#404](https://github.com/drivelinkorg/drivelink_v2/pull/404) |
| I8 | MPU6050 GUI panel (optional) | I7 | 4 | 4 | in progress | |
| I9 | Real MPU6050 and self-test (optional) | I7 | 5 | 7 | planned | |
