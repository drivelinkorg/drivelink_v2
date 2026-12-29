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
| `GP12`, `GP13`, `GP16`, `GP17`, `GP28` | `Reserved` for the [planned lines](#planned-lines): every command refused with `ERR_BAD_ARG` |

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

- `bench.open_fixture_for_reset(inventory)` binds the S3 reset line that the wired harness declares, acquires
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
| `f411_nrst` | `GP28` | F411 `NRST` | No; the firmware refuses this pin |

### Planned lines

Agreed for the phases of `hw_tests` (hw_tests/D-86). `GP12`, `GP13`, `GP20` and `GP28` are wired in one go for T9b. Until
the phase in the table the firmware takes no command on a refused pin, so a wired line can't be driven by mistake.

| Pico | Line | Through | Used from | Firmware until then |
|---|---|---|---|---|
| `GP20` | S3 aux `EN` | 330 Ω | T11 | Reset target 1, released |
| `GP28` | F411 `NRST` | 330 Ω | T11, as a new reset target | Refused (hw_tests/D-89), the pad's pull-down off |
| `GP12` | SDA of the aux bus | 330 Ω | T15, hold | Refused |
| `GP13` | SCL of the aux bus | 330 Ω | T15, hold and release on its edges; T17, edge capture | Refused |
| `GP6`, `GP7`, `GP8` | The aux's motor PWM, DIR and servo, **in place of the S3 main's** `39`, `40`, `16` | 330 Ω | T17 | Capture channels 0 to 2 |
| `GP16` | SPI CS of the aux | 330 Ω | T17, edge capture | Refused |
| `GP17` | Control of a switch in the request line | – | T15, if there is a switch (hw_tests/D-45) | Refused |

- **T17 moves three wires** from the S3 main to one aux, then to the other. That is a harness of its own in the bench
  file, and the S3's `measured` cases don't run meanwhile. A capture starts its channels together only within one PIO
  block, and `pio0` has `GP6` to `GP8`.
- **The UART of `hil_automation` D** (`GP16`, `GP17`) and T17 are never wired together.
- `GP21` (the S3 aux's `GPIO0`) stays free.

**Levels.** A held line is a divider of its pull-up and the 330 Ω. The Pico's own output-low voltage comes on top.

| Line | Pull-up | Level when held | Lowest limit on the line |
|---|---|---|---|
| SDA, SCL | 2 kΩ | 0.47 V | 0.83 V: S3 `VIL`, 0.25 VDD. F411 and H723: 0.99 V, 0.3 VDD |
| F411 `NRST` | At least 30 kΩ inside; 10 kΩ if the board has one | 0.04 V; 0.11 V | 0.99 V, 0.3 VDD |
| S3 aux `EN` | 10 kΩ on the devkit | 0.11 V | 0.83 V, `VIL_nRST`, 0.25 VDD |

- **Sources:** ESP32-S3 datasheet v2.2, tables 5-4 and 2-13 (`EN` low for at least 50 µs); STM32F411 DS10314 Rev 8, tables 53
  and 56 (pull-up 30 to 50 kΩ, a pulse of 300 ns is never filtered); STM32H723 datasheet, table 51; RP2350 datasheet (Release 9,
  19 November 2026), §14.9.4 table 1683 (`VOL` 0.5 V max at `IOVDD = 3.3 V` for `IOL` = 2, 4, 8 or 12 mA depending on drive
  strength) and §14.9.4.1 figure 154.
- **Limits and what is not known yet:** at `VOL = 0.5 V` max, SDA and SCL would reach 0.97 V (above the S3's 0.83 V `VIL`; F411
  and H723 `NRST`/`EN` stay well below their limits at 0.54–0.61 V). At the ~1.4 mA sink current of a 2 kΩ pull-up and 330 Ω,
  figure 154 puts typical room-temperature `VOL` well below 0.1 V (even at the 2 mA setting), so the real held level depends on
  the part and on the actual pull-ups and capacitors on the two boards, which are not checked yet. The capacitor at an `EN` or
  `NRST` discharges through 330 Ω, so a pulse lasts milliseconds, not microseconds.
- **To measure** with a meter once the lines are wired: the released levels in T9b, the held ones in T11 and T15. A pull-up
  under 1 kΩ on the bus would lift the held level over 0.8 V: not with this resistor.
- **RP2350-E9:** a released line keeps its input buffer off, as the reset lines do. `GP13` and `GP16` need theirs on to
  capture. The bus's 2 kΩ and the driven CS are far stronger than the leakage.

## Onboard LED (`GP25`) Status Codes

| Pattern | Meaning |
|---|---|
| Slow heartbeat (1 Hz, 100 ms pulse) | Ready, USB CDC unmounted or host port closed |
| Double-blink (1 Hz period) | USB CDC mounted and host port open (DTR) |
| Solid on during operation | Self-qualification or active capture/quadrature in progress |
| Brief solid flash | Active reset/boot line pulled low |
