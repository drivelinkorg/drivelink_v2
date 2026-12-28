---
title: Hardware script paths changed by the lint fixes
boards: esp32s3, h723, s3-aux, f411
needs: fixture
phase: static_analysis:Q8
---

From Q1 (PR #473).

## Run

Run each script at least once on its real path, through its test case or with its
equipment. The powered ones count when their own check here runs.

| Where | Files |
|---|---|
| S3 UART app and measured cases | `firmware/test/uart_comm/pytest_uart_comm.py`, `host/test/hil/test_uart_comm.py` |
| H723 unwired, measured and UART link | `host/test/hil/h723_conformance.py`, `host/test/h723_uart_bench.py` |
| Wired aux | `host/test/aux_hil_bench.py` |
| Pi | `host/test/deploy_check.py` |
| `real` with a motor, servo or IMU | `motor_smoke.py`, `servo_smoke.py`, `imu_smoke.py`, `testgen_smoke.py` in `host/test/` |

## Pass

None stops with a Python error.
