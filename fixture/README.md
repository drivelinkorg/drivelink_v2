# DriveLink HIL Fixture (`RP2350` / Raspberry Pi Pico 2)

Firmware and host protocol specification for DriveLink's dedicated RP2350A (Raspberry Pi Pico 2) HIL automation fixture. See [fixture/CLAUDE.md](CLAUDE.md), [protocol.md](docs/protocol.md), and [plans/hil_automation/design.md](../plans/hil_automation/design.md#12-fixture--rp2350).

## Layout

| Path | Purpose |
|---|---|
| `docs/protocol.md` | Fixture Protocol v1 wire specification (COBS + CRC-16/CCITT-FALSE over USB CDC) |
| `common/` | Pure C++20 framing, COBS, CRC-16, message codec, and self-qual evaluator (zero SDK deps) |
| `test/native/` | Native doctest unit tests run by `python tools/validate.py --only native` |
| `pio/` | RP2350 PIO state-machine programs (`self_qual.pio`) |
| `src/` | Pico 2 hardware implementation (TinyUSB CDC, open-drain reset lines, self-qual hardware) |
| `notices/` | Third-party license notices manifest checked by `gen` |

## Toolchain & Building

Install the pinned Arm toolchain, Pico SDK (`2.2.0`), and `picotool` once on Windows:

```powershell
python tools/setup_windows.py arm
python tools/setup_windows.py pico
python tools/setup_windows.py picotool
```

Build and validate with zero warnings:

```powershell
python tools/validate.py --only fixture
python tools/validate.py --only native
```

Build and flash to the Pico 2 over PICOBOOT USB (`fixture.lock` is held separately from `bench.lock`):

```powershell
python tools/bench_fw.py fixture --serial <picoboot-serial>
python tools/bench_fw.py fixture --via-port COM<n> --serial <picoboot-serial> --no-build
```

## Harness v1 Pin Map (Pico 2)

All signal and reset lines carry a `330 Ω` series resistor and a common GND.

| Role | Pico 2 GPIO | Target Side | Wired in |
|---|---|---|---|
| `loop_tx0`, `loop_tx1` | `GP0`, `GP1` | → `GP2`, `GP3` via `330 Ω` (self-qual) | C1 |
| `loop_rx0`, `loop_rx1` | `GP2`, `GP3` | ← `GP0`, `GP1` via `330 Ω` (self-qual) | C1 |
| `main_en`, `main_boot` | `GP18`, `GP19` | S3 `EN`, `GPIO0` (open-drain, `330 Ω`) | C1 |
| `aux_en`, `aux_boot` | `GP20`, `GP21` | Aux S3 `EN`, `GPIO0` (open-drain, `330 Ω`) | E (opt. C2) |
| `pwm`, `dir`, `servo` | `GP6`, `GP7`, `GP8` | S3 `GPIO39`, `40`, `16` (capture) | C2 |
| `enc_a`, `enc_b` | `GP9`, `GP10` | S3 `GPIO17`, `18` (quadrature out) | C2 |
| `imu_sda`, `imu_scl` | `GP12`, `GP13` | S3 `GPIO8`, `9` (I2C target) | D2 |
| `uart_tx`, `uart_rx` | `GP16`, `GP17` | S3 `GPIO21` (RX), `47` (TX) | D3 |
| `led` | `GP25` | Onboard green LED | C1 |
| Free / Phase E / M10 | `GP4, 5, 11, 14, 15, 22, 26–28` | Unconnected | — |

## Onboard LED (`GP25`) Status Codes

| Pattern | Meaning |
|---|---|
| Slow heartbeat (1 Hz, 100 ms pulse) | Ready, USB CDC unmounted or idle |
| Double-blink (1 Hz period) | USB CDC mounted and host port open (DTR or active traffic) |
| Rapid blink (10 Hz) | Self-qualification in progress |
| Brief solid flash | Active reset/boot line pulled low |
