---
title: The H723 on the Pi's GPIO UART
boards: h723
needs: pi
---

## Run

Switch the H723 to UART over USB. Wire Pi pin 8 to PD9, pin 10 to PD8 and GND.
Then run

```sh
sudo python3 host/test/deploy_check.py --debs <dir> --phase install --endpoint serial:///dev/ttyAMA0 --expect-transport uart
```

and both runs of [pi-uart-clock](pi-uart-clock.md) on `/dev/serial0`.

## Pass

Every deploy phase prints PASS with `link uart`, and both clock runs meet the
criteria of [pi-uart-clock](pi-uart-clock.md).
