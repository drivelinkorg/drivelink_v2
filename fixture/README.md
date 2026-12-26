# DriveLink HIL Fixture (`RP2350` / Raspberry Pi Pico 2)

Firmware of DriveLink's dedicated RP2350A (Raspberry Pi Pico 2) HIL automation fixture:
it resets the boards under test, captures their outputs and generates encoder signals.
Rules: [CLAUDE.md](CLAUDE.md). Wire protocol: [protocol.md](docs/protocol.md). Design:
[HIL automation](../plans/hil_automation/design.md#12-fixture--rp2350).

## Source map

| Path | Purpose |
|---|---|
| [`docs/protocol.md`](docs/protocol.md) | Fixture Protocol v4 wire specification (COBS + CRC-16/CCITT-FALSE over USB CDC) |
| `common/` | Pure C++20 framing, COBS, CRC-16, message codec, pin safety policy, capture reducer, quadrature scheduler, and self-qual evaluator (zero SDK deps) |
| `test/native/` | Native doctest unit tests run by `python tools/validate.py --only native` |
| `pio/` | RP2350 PIO state-machine programs (`capture.pio` on `pio0`/`pio2`, `quad_out.pio` on `pio1`) |
| `src/` | Pico 2 hardware implementation (TinyUSB CDC, open-drain reset lines, capture engine, GPIO guard, quadrature/glitch generator, self-qual hardware) |
| `notices/` | Third-party license notices manifest checked by `gen` |

## Adding a message

1. Specify it in [`docs/protocol.md`](docs/protocol.md) and add its ID and payload structs to
   `common/include/drivelink/fixture/protocol.hpp`. The members of a struct are its wire
   order: `encodePayload()` and `decodePayload()` (`payload.hpp`) follow them, so a plain
   struct of integers and enums needs nothing more. (`bool` doesn't compile, and a struct
   with 8 to 11 or over 12 members first needs a branch in `payload_io.hpp`.)
2. A payload with a counted array or a value to refuse also gets its own `fields()` in
   `payload.hpp`.
3. Add its bytes, written from the document, to `test/native/test_codec.cpp`
   (`checkWire()`). Name every member (`.pin = 9`): then moving one in the struct
   doesn't compile, where positional values would move along with it unnoticed.
4. Answer it in `dispatchEncodedFrame()` (`src/main.cpp`) with `answer<Request>()`, which
   decodes, runs the function, and sends its response or the error.
5. Update the host's `host/test/bench/fixture.py` and its tests in the same change.

## Capabilities

- **Cycle-locked edge capture** (`pio0`/`pio2`, 30.0 MHz / 33.33 ns): `capture.pio`
  captures one board's channels in lockstep via shared DMA into 4,096-word ring buffers.
  It reports `RXSTALL` + ring overflows, computes `ChannelSummary` reductions on-device,
  and optionally streams `0x81` `BULK_EDGE_STREAM` packets.

  | Board | PIO | Channels |
  |---|---|---|
  | S3 | `pio0` | `GP6` `pwm`, `GP7` `dir`, `GP8` `servo`, `GP2` `loop_rx0` |
  | WeAct H723 | `pio2` | `GP4` `h723_pwm`, `GP5` `h723_dir`, `GP11` `h723_servo`, `GP27` `h723_pwm_b` |

- **Quadrature & glitch generator** (`pio1`, 150 MHz / 6.67 ns): `quad_out.pio` generates
  quadrature of 1 to 1,000,000 edges/s on `GP9`/`GP10` (S3, `target_id = 0`) or `GP14`/`GP15` (H723,
  `target_id = 2`), as continuous circular DMA or exact finite counts, and programmable
  `20–50,000 ns` bounce glitches. It monitors `FDEBUG.TXSTALL` for underruns.
- **Clock & self-qual:** intra-Pico PWM-to-PIO and `10 ms` `clk_sys` checks share the
  12 MHz crystal (proving the capture path and `PLL_SYS` ratio, not the crystal itself).
  `GET_CLOCK` compares the fixture timer to `time.monotonic()` and checks the reported
  system clock. The measured S3 suites compare the tested waveforms with the independent S3
  clock.

## Safety invariants

The firmware enforces the pin policy, whatever the host asks:

| Pins | Policy |
|---|---|
| `GP6–8`, `GP4/5/11/27`, `GP2–3` | `ReadOnly`: output writes refused with `ERR_BAD_ARG` |
| `GP18–22` | Open-drain `ResetOnly` (`GP22` is the WeAct H723 NRST, target 2) |
| `GP26` | `ReadOnly` (the H723 LED, PE3) |

USB disconnect/suspend/`!dtr`/BOOTSEL stops PIO/DMA and returns `GP9`, `GP10`, `GP14`,
`GP15`, and all driven GPIOs to `GPIO_IN` (Hi-Z, pulls disabled).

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

Build and flash to the Pico 2 over PICOBOOT USB. The flash tool holds `fixture.lock` and
verifies that the selected CDC board matches the required PICOBOOT serial.

```powershell
python tools/bench_fw.py fixture --serial <picoboot-serial>
python tools/bench_fw.py fixture --via-port COM<n> --serial <picoboot-serial> --no-build
```

The CDC `--via-port` path requires a running v4 fixture. For a fixture on another protocol
version, put that Pico in BOOTSEL and use the serial-scoped PICOBOOT command above.

## Target reset

Target reset holds both locks: the target's, then `fixture.lock`.

- `bench.open_fixture_for_reset(inventory)` binds the S3 reset line from inventory, acquires
  `bench.lock` before `fixture.lock`, and confirms the Pico identity.
- `open_fixture_for_reset(inventory, 'h723')` binds the WeAct NRST the same way under
  `bench-h723.lock`.
- Check the target identity and approved wiring before relying on that binding for reset
  recovery.

## Harness v1 Pin Map (Pico 2)

All signal and reset lines carry a `330 Ω` series resistor and a common GND, except the H723
NRST on `GP22`, which is wired straight to the WeAct NRST beside its 4.7–10 kΩ pull-up (a low
still pulls NRST below 0.3 V with either).

| Role | Pico 2 GPIO | Target Side | Wired |
|---|---|---|---|
| `loop_tx0`, `loop_tx1` | `GP0`, `GP1` | → `GP2`, `GP3` (self-qual) | Yes |
| `loop_rx0`, `loop_rx1` | `GP2`, `GP3` | ← `GP0`, `GP1` (self-qual) | Yes |
| `main_en`, `main_boot` | `GP18`, `GP19` | S3 `EN`, `GPIO0` (open-drain) | Yes |
| `aux_en`, `aux_boot` | `GP20`, `GP21` | Aux S3 `EN`, `GPIO0` (open-drain) | Optional; don't assume it is wired |
| `pwm`, `dir`, `servo` | `GP6`, `GP7`, `GP8` | S3 `GPIO39`, `40`, `16` (capture) | Yes |
| `enc_a`, `enc_b` | `GP9`, `GP10` | S3 `GPIO17`, `18` (quadrature out) | Yes |
| `h723_nrst` | `GP22` | WeAct H723 NRST (open-drain, 4.7–10 kΩ pull-up to the WeAct 3V3) | Yes |
| `h723_led` | `GP26` | WeAct H723 PE3 LED (read only) | Yes |
| `h723_pwm`, `h723_dir`, `h723_servo`, `h723_pwm_b` | `GP4`, `GP5`, `GP11`, `GP27` | WeAct H723 `PD14`, `PC2`, `PA3`, `PD15` (`pio2` capture) | Yes |
| `h723_enc_a`, `h723_enc_b` | `GP14`, `GP15` | WeAct H723 `PE9`, `PA9` (`pio1` quad out) | Yes |
| `imu_sda`, `imu_scl` | `GP12`, `GP13` | S3 `GPIO8`, `9` (I2C target) | No; the firmware refuses these pins |
| `uart_tx`, `uart_rx` | `GP16`, `GP17` | S3 `GPIO21` (RX), `47` (TX) | No; the firmware refuses these pins |
| `led` | `GP25` | Onboard green LED | On board |
| Spare | `GP28` | Unconnected | — |

## Onboard LED (`GP25`) Status Codes

| Pattern | Meaning |
|---|---|
| Slow heartbeat (1 Hz, 100 ms pulse) | Ready, USB CDC unmounted or host port closed |
| Double-blink (1 Hz period) | USB CDC mounted and host port open (DTR) |
| Solid on during operation | Self-qualification or active capture/quadrature in progress |
| Brief solid flash | Active reset/boot line pulled low |
