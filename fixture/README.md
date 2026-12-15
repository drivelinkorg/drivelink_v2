# DriveLink HIL Fixture (`RP2350` / Raspberry Pi Pico 2)

Firmware and host protocol specification for DriveLink's dedicated RP2350A (Raspberry Pi Pico 2) HIL automation fixture. See [fixture/CLAUDE.md](CLAUDE.md), [protocol.md](docs/protocol.md), and [plans/hil_automation/design.md](../plans/hil_automation/design.md#12-fixture--rp2350).

## Layout

| Path | Purpose |
|---|---|
| `docs/protocol.md` | Fixture Protocol v3 wire specification (COBS + CRC-16/CCITT-FALSE over USB CDC) |
| `common/` | Pure C++20 framing, COBS, CRC-16, message codec, pin safety policy, capture reducer, quadrature scheduler, and self-qual evaluator (zero SDK deps) |
| `test/native/` | Native doctest unit tests run by `python tools/validate.py --only native` |
| `pio/` | RP2350 PIO state-machine programs (`capture.pio` on `pio0`, `quad_out.pio` on `pio1`) |
| `src/` | Pico 2 hardware implementation (TinyUSB CDC, open-drain reset lines, capture engine, GPIO guard, quadrature/glitch generator, self-qual hardware) |
| `notices/` | Third-party license notices manifest checked by `gen` |

## Capabilities & Safety Invariants

- **Cycle-locked edge capture (`pio0`, 30.0 MHz / 33.33 ns):** `capture.pio` captures `GP6` (`pwm`), `GP7` (`dir`), `GP8` (`servo`), and `GP2` (`loop_rx0`) in lockstep via DMA into 4,096-word ring buffers, reporting `RXSTALL` + ring overflows, computing `ChannelSummary` reductions on-device, and optionally streaming `0x81` `BULK_EDGE_STREAM` packets.
- **Quadrature & glitch generator (`pio1`, 150 MHz / 6.67 ns):** `quad_out.pio` generates `1 Hz–500 kHz` quadrature on `GP9`/`GP10` (continuous circular DMA or exact finite counts) and programmable `20–50,000 ns` bounce glitches, monitoring `FDEBUG.TXSTALL` for underruns.
- **Firmware-enforced pin policy & safe Hi-Z teardown:** `GP6–8` and `GP2–3` are `ReadOnly` (output writes refused with `ERR_BAD_ARG`), `GP18–22` are open-drain `ResetOnly` (`GP22` is the WeAct H723 NRST, target 2), `GP26` is `ReadOnly` (the H723 LED, PE3), and USB disconnect/suspend/`!dtr`/BOOTSEL stops PIO/DMA and returns `GP9`, `GP10`, and all driven GPIOs to `GPIO_IN` (Hi-Z, pulls disabled).
- **Clock & self-qual guarantees:** Intra-Pico PWM-to-PIO and `10 ms` `clk_sys` checks share the 12 MHz crystal (proving the capture path and `PLL_SYS` ratio, not the crystal itself); `GET_CLOCK` compares the fixture timer to `time.monotonic()` and checks the reported system clock. C2b compares the tested waveforms with the independent S3 clock.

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

Build and flash to the Pico 2 over PICOBOOT USB. The flash tool holds `fixture.lock` and verifies that the selected CDC board matches the required PICOBOOT serial.

```powershell
python tools/bench_fw.py fixture --serial <picoboot-serial>
python tools/bench_fw.py fixture --via-port COM<n> --serial <picoboot-serial> --no-build
```

For a fixture on an older protocol, put that Pico in BOOTSEL and use the serial-scoped PICOBOOT command above. The CDC `--via-port` path requires a running v3 fixture, so a v2 fixture is reflashed from BOOTSEL once (M9c).

Target reset holds both locks. Use `bench.open_fixture_for_reset(inventory)` to bind the S3 reset line from inventory, acquire `bench.lock` before `fixture.lock`, and confirm the Pico identity. `open_fixture_for_reset(inventory, 'h723')` binds the WeAct NRST the same way under `bench-h723.lock`. Check the target identity and approved wiring before relying on that binding for reset recovery.

## Harness v1 Pin Map (Pico 2)

All signal and reset lines carry a `330 Ω` series resistor and a common GND,
except the H723 NRST on `GP22`, which M9c wires straight to the WeAct NRST
beside its 4.7–10 kΩ pull-up (a low still pulls NRST below 0.3 V with either).

| Role | Pico 2 GPIO | Target Side | Wired in |
|---|---|---|---|
| `loop_tx0`, `loop_tx1` | `GP0`, `GP1` | → `GP2`, `GP3` via `330 Ω` (self-qual) | C1 (`330 Ω` in C2a) |
| `loop_rx0`, `loop_rx1` | `GP2`, `GP3` | ← `GP0`, `GP1` via `330 Ω` (self-qual) | C1 (`330 Ω` in C2a) |
| `main_en`, `main_boot` | `GP18`, `GP19` | S3 `EN`, `GPIO0` (open-drain, `330 Ω`) | C1 |
| `aux_en`, `aux_boot` | `GP20`, `GP21` | Aux S3 `EN`, `GPIO0` (open-drain, `330 Ω`) | E (opt. C2) |
| `h723_nrst` | `GP22` | WeAct H723 NRST (open-drain, 4.7–10 kΩ pull-up to the WeAct 3V3) | M9c |
| `h723_led` | `GP26` | WeAct H723 PE3 LED through `330 Ω` (read only) | M9c |
| `pwm`, `dir`, `servo` | `GP6`, `GP7`, `GP8` | S3 `GPIO39`, `40`, `16` (capture) | C2b |
| `enc_a`, `enc_b` | `GP9`, `GP10` | S3 `GPIO17`, `18` (quadrature out) | C2b |
| `imu_sda`, `imu_scl` | `GP12`, `GP13` | S3 `GPIO8`, `9` (I2C target) | D2 |
| `uart_tx`, `uart_rx` | `GP16`, `GP17` | S3 `GPIO21` (RX), `47` (TX) | D3 |
| `led` | `GP25` | Onboard green LED | C1 |
| Free / Phase E / M10 | `GP4, 5, 11, 14, 15, 22, 26–28` | Unconnected | — |

## Onboard LED (`GP25`) Status Codes

| Pattern | Meaning |
|---|---|
| Slow heartbeat (1 Hz, 100 ms pulse) | Ready, USB CDC unmounted or idle |
| Double-blink (1 Hz period) | USB CDC mounted and host port open (DTR or active traffic) |
| Solid on during operation | Self-qualification or active capture/quadrature in progress |
| Brief solid flash | Active reset/boot line pulled low |
