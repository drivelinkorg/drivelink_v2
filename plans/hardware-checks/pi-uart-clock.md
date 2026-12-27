---
title: Clock stability on the Pi's GPIO UART
boards: esp32s3
needs: pi
---

Wiring and order: [Pi checks](README.md#pi-uart-and-packages).

## Run

`python host/test/time_smoke.py --cli ./drivelink-cli --endpoint serial:///dev/serial0 --duration 180 --jitter-us 100 --report time-pi-idle.json`, then repeat with `--traffic --report time-pi-traffic.json`

Measure idle and loaded clock stability from production I/O timestamps. The metric is the p95 held-out low-RTT midpoint residual.

## Pass

Both user-operated runs achieve at least 95% successful pings, a mature drift fit, a residual of at most 100 µs and a prediction change of at most 2 ms. Restore the original settings.
