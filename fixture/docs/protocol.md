# Fixture Protocol v4

Binary control and bulk-stream protocol between the host PC (`host/test/bench/fixture.py`) and the RP2350 (Raspberry Pi Pico 2) HIL fixture over USB CDC. This protocol is versioned independently of the DriveLink wire protocol and carries **no backward compatibility**: the host refuses any fixture whose reported `proto_ver != 4`.

v4 (M10b, multi_controller/D-160) adds H723 measured signal capture (`GP4` `h723_pwm`, `GP5` `h723_dir`, `GP11` `h723_servo`, `GP27` `h723_pwm_b` on `pio2` SM0..3, `ReadOnly`, `chan_mask` bits `4..7`), H723 quadrature output (`GP14` `h723_enc_a`, `GP15` `h723_enc_b` on `pio1`), capability bit `8` `CAP_H723_SIGNALS`, channel roles `20..25`, `target_id u8` (`0` = S3, `2` = H723) on `QUAD_START` and `QUAD_GLITCH`, and `kMaxQuadEdgeHz = 1,000,000`. Mixed capture banks (`(chan_mask & 0x0F) && (chan_mask & 0xF0)`) return `ERR_BAD_ARG`. A v3 host refuses a v4 fixture and the reverse, so reflash the fixture and update the host together.

## 1. USB Identity

| Field | Value |
|---|---|
| Transport | USB CDC ACM |
| VID / PID | `0x1209` / `0x0011` (interim development PID per multi_controller/D-75, distinct from H723 `1209:0010`) |
| Manufacturer | `DriveLink` |
| Product | `DriveLink HIL Fixture (RP2350)` |
| Serial String | 16 uppercase hex characters from `pico_get_unique_board_id()` (64-bit board ID) |

## 2. Framing & Checksum

Every packet on the USB CDC byte stream is **COBS-encoded** and terminated by a single `0x00` delimiter byte.

- **Delimiter & resync:** Receivers split incoming bytes on `0x00`. Empty frames (zero bytes before `0x00`) are silently ignored; senders may emit a leading `0x00` on connect to flush stale partial data.
- **Decoded frame layout:**

```
+--------------+-----------+----------+--------------------+-------------+
| msg_type (1) | seq (2)   | flags(1) | payload (0..512 B) | crc16 (2)   |
+--------------+-----------+----------+--------------------+-------------+
   u8            u16 LE      u8         raw bytes            u16 LE
```

- **Maximum decoded frame size:** `4 (header) + 512 (payload) + 2 (CRC) = 518` bytes (`521` bytes max COBS-encoded + `1` byte delimiter = `522` bytes).
- **CRC-16/CCITT-FALSE:** polynomial `0x1021`, initial value `0xFFFF`, no input/output reflection, no final XOR (check value for `"123456789"` is `0x29B1`, matching `protocol/crc.hpp`). Computed over `msg_type | seq | flags | payload`.
- **Sequence number (`seq`):** host-chosen `u16` echoed verbatim in the matching control response (`req | 0x40`). Bulk frames use a monotonic fixture sequence counter.
- **Flags (`flags`):** `0x00` in v4. A control request with reserved bits set returns `ERR_BAD_ARG`.

## 3. Message Type Ranges

| Range | Class | Direction | Semantics |
|---|---|---|---|
| `0x01–0x3F` | Control Request | Host → Fixture | One request produces one response (`msg_type \| 0x40`) with matching `seq` |
| `0x40–0x7F` | Control Response | Fixture → Host | First payload byte is always `status u8` |
| `0x80–0xBF` | Bulk Stream | Fixture → Host | Unsolicited data streams (`0x81` edge timestamps, `0x82` Phase E bus tap); host demuxes by `msg_type` without blocking control replies |
| `0xC0–0xFE` | Async Event | Fixture → Host | Reserved |

## 4. Status Codes

| Code | Name | Meaning |
|---|---|---|
| `0` | `OK` | Request succeeded |
| `1` | `ERR_UNKNOWN_OP` | Unrecognized control request `msg_type` |
| `2` | `ERR_BAD_LEN` | Decoded payload length does not match opcode schema |
| `3` | `ERR_BAD_ARG` | Invalid target, action, magic value, pin policy violation, or out-of-range parameter |
| `4` | `ERR_BUSY` | Fixture cannot perform operation while another action owns the resource |
| `5` | `ERR_UNSUPPORTED` | Operation requires a capability bit not supported by this build |
| `6` | `ERR_QUAL_FAILED` | Self-qualification completed and one or more checks failed tolerance |

## 5. Firmware-Enforced Pin Safety Policy & Teardown

The fixture enforces pin safety inside RP2350 firmware (`fixture/common/pin_policy.hpp`) so no host bug can contend with DriveLink outputs or drive reset pins high:

| Pico 2 GPIOs | Policy | Allowed Operations |
|---|---|---|
| `GP6, GP7, GP8` (`pwm`, `dir`, `servo`), `GP4, GP5, GP11, GP27` (`h723_pwm/dir/servo/pwm_b`), `GP2, GP3` (`loop_rx0/1`), `GP26` (`h723_led`) | `ReadOnly` | `CAPTURE_*`, `GPIO_READ`, `GPIO_CONFIG(INPUT_*)`. `GPIO_CONFIG(OUTPUT)` / `GPIO_WRITE` always returns `ERR_BAD_ARG`. |
| `GP18, GP19, GP20, GP21` (`main_en/boot`, `aux_en/boot`), `GP22` (`h723_nrst`) | `ResetOnly` | Open-drain `RESET_TARGET` only. All `GPIO_*`, `CAPTURE_*`, `QUAD_*` ops return `ERR_BAD_ARG`. |
| `GP9, GP10` (`enc_a/b`), `GP14, GP15` (`h723_enc_a/b`), `GP0, GP1` (`loop_tx0/1`), `GP28` | `ReadWrite` | `GPIO_*` when idle; `GP9/10` and `GP14/15` also serve `QUAD_*`. Conflicting active ownership returns `ERR_BUSY`. |
| `GP12, 13, 16, 17, 25` & unmapped GPIOs | `Reserved` | Output operations return `ERR_BAD_ARG`. |

On USB reset, unmount, suspend, CDC DTR drop (`!dtr`), or before `REBOOT_TO_BOOTSEL`, firmware runs `safeReleaseAllOutputs()`: stops quadrature and capture PIO/DMA, returns `GP9`, `GP10`, `GP14`, `GP15`, and all driven GPIOs to Hi-Z `GPIO_IN` (pulls disabled), and releases all open-drain reset lines. Command dispatch requires a live CDC session, and a session change cancels in-flight stimulus and discards queued requests.

## 6. Control Messages (v4)

All multi-byte integers are **little-endian**.

### 6.1 `HELLO` (`0x01` / `0x41`)

- **Request (`0x01`):** empty payload (`0` bytes).
- **Response (`0x41`):**
  - `status u8` (`0` = `OK`)
  - `proto_ver u16` (`4`)
  - `sys_clk_hz u32` (nominal `150000000`)
  - `capture_tick_hz u32` (`sys_clk_hz / 5`, nominal `30000000` = `33.33 ns/tick`, exact `30 ticks/µs`)
  - `capabilities u32`:
    - bit `0` (`0x0001`): `CAP_RESET_LINES`
    - bit `1` (`0x0002`): `CAP_SELF_QUAL`
    - bit `2` (`0x0004`): `CAP_REBOOT_BOOTSEL`
    - bit `3` (`0x0008`): `CAP_CAPTURE`
    - bit `4` (`0x0010`): `CAP_GPIO`
    - bit `5` (`0x0020`): `CAP_QUADRATURE`
    - bit `6` (`0x0040`): `CAP_CLOCK`
    - bit `7` (`0x0080`): `CAP_H723_RESET` (`RESET_TARGET` target `2` and the `GP26` LED sense)
    - bit `8` (`0x0100`): `CAP_H723_SIGNALS` (H723 `pio2` capture on `GP4, 5, 11, 27` and H723 quadrature on `GP14, 15`)
    - bits `9..31`: reserved
  - `board_id u8[8]` (8-byte Pico unique board ID, matching USB serial in big-endian byte order)
  - `fw_ver_len u8` (`1..64`)
  - `fw_ver u8[fw_ver_len]` (UTF-8 string from root `VERSION`, e.g. `0.3.2+g1234567`)
  - `channel_count u8`
  - `channels[channel_count]`, each 4 bytes:
    - `role_id u8` (`1=LOOP_TX0` .. `17=UART_RX`, `18=H723_NRST`, `19=H723_LED`, `20=H723_PWM_CAP`, `21=H723_DIR_CAP`, `22=H723_SERVO_CAP`, `23=H723_PWMB_CAP`, `24=H723_QUAD_A`, `25=H723_QUAD_B`)
    - `kind u8` (`1=SELF_QUAL_TX` .. `7=UART`, `8=SENSE_IN`: a plain digital input read with `GPIO_READ`)
    - `pin_a u8` (RP2350 GPIO number, `0xFF` if unused)
    - `pin_b u8` (companion RP2350 GPIO number, `0xFF` if unused)

### 6.2 `RESET_TARGET` (`0x02` / `0x42`)

Drives target `EN` (or `NRST`) and `BOOT` (`GPIO0`) strictly **open-drain** (low or Hi-Z input). A released line has the pad input buffer off.

- **Request (`0x02`, 6 bytes):**
  - `target_id u8`: `0` = S3 main (`GP18` EN, `GP19` BOOT), `1` = S3 aux (`GP20` EN, `GP21` BOOT), `2` = WeAct H723 (`GP22` NRST, no BOOT line); `3+` reserved (`ERR_BAD_ARG`). Target `2` accepts `RELEASE`, `PULSE_RESET` and `HOLD_RESET`; `ENTER_BOOTLOADER` returns `ERR_BAD_ARG` with nothing driven (BOOT0 is active-high and stays manual).
  - `action u8`: `0=RELEASE`, `1=PULSE_RESET`, `2=ENTER_BOOTLOADER`, `3=HOLD_RESET`.
  - `pulse_ms u16` (`1..5000`; `0` rejected as `ERR_BAD_ARG`)
  - `boot_hold_ms u16` (`0..5000`; used by `ENTER_BOOTLOADER`)
- **Response (`0x42`, 3 bytes):** `status u8 | target_id u8 | lines_state u8` (bit `0` = EN or NRST low, bit `1` = BOOT low; always `0` for target `2`).

### 6.3 `SELF_QUAL` (`0x03` / `0x43`)

Runs the fixture's internal self-qualification loop across `GP0 → GP2` and `GP1 → GP3` (`330 Ω` resistors) using the **production `pio0` capture engine and `pio1` quadrature generator**:
- **PWM checks (4 points on `GP0 → GP2`):** `1 kHz @ 50%`, `20 kHz @ 25%`, `100 kHz @ 75%`, and `50 Hz / 1500 µs` (`7.5%` duty, servo point).
- **`10 ms` `clk_sys` check:** drives a `10,000 µs` (`time_us_64()`) pulse on `GP0` and measures `pio0` capture ticks on `GP2`. Because `kCaptureCyclesPerTick = 5`, `capture_tick_hz = 150 MHz / 5 = 30.0 MHz`, yielding `expected = (capture_tick_hz * 10,000) / 1,000,000 = 300,000` ticks (`±0.5%`).
- **`GP0` handoff guard:** explicitly disables PWM slice 0, releases `GP0` to `GPIO_FUNC_SIO` input, verifies slice disabled + `GP0` SIO input + `GP2` quiescent for `200 µs`, and records `handoff_ok` before quadrature begins.
- **Quadrature checks (2 rates on `GP0/1 → GP2/3`):** `1 kHz` forward (`+1`) and `50 kHz` reverse (`-1`).
- **Stated resolution & tolerances:**
  - Capture tick resolution: `1 / 30 MHz = 33.33 ns` (`5` `sys_clk` cycles/tick). The PIO can go 10 cycles between input samples while handling an edge, so a synchronized pulse must exceed `66.7 ns` for phase-independent detection. Harness electrical filtering and input synchronization also affect the minimum observable pulse.
  - PWM period: `±0.5%` (or `±2` ticks, whichever is larger); duty: `±1.0%` (`10,000 ppm`); servo `50 Hz / 1500 µs` high pulse additionally bounded to `±0.5 µs` (`±15` ticks).
  - Quadrature out resolution: `1 / 150 MHz = 6.67 ns`; rate `±1.0%` (`±4` cycle ticks), exact direction, A/B phase `90° ± 15°`, `quad_tx_underruns == 0`.
  - **Note:** Because intra-Pico checks share the Pico 2's 12 MHz crystal, the internal checks cover the exercised PIO/DMA paths, settings and the capture-clock to timer ratio. The host compares the timer against `time.monotonic()`. C2b adds an independent S3 comparison at the tested PWM and servo settings.
- **Response (`0x43`):**
  - `status u8` (`0 = OK` if `overall_pass == 1`, `6 = ERR_QUAL_FAILED` otherwise; body is always populated)
  - `overall_pass u8` (`1` or `0`)
  - `handoff_ok u8` (`1` or `0`)
  - `clk_window_us u32`, `clk_measured_ticks u32`, `clk_expected_ticks u32`, `clk_pass u8`
  - `quad_tx_underruns u32`
  - `pwm_count u8` (`4`), followed by `pwm_count` × 21-byte records:
    `target_hz u32 | target_duty_ppm u32 | measured_period_ticks u32 | measured_high_ticks u32 | edges u32 | pass u8`
  - `quad_count u8` (`2`), followed by `quad_count` × 18-byte records:
    `target_edge_hz u32 | measured_edges u32 | period_ticks u32 | phase_ticks u32 | direction i8 | pass u8`

### 6.4 `REBOOT_TO_BOOTSEL` (`0x04` / `0x44`)

- **Request (`0x04`, 4 bytes):** `magic u32` (`0xB0075E11`).
- **Response (`0x44`, 1 byte):** `status u8`. Releases all outputs and reset lines (`safeReleaseAllOutputs()`) before rebooting into PICOBOOT.

### 6.5 `GET_CLOCK` (`0x05` / `0x45`)

- **Request (`0x05`):** empty (`0` bytes).
- **Response (`0x45`, 13 bytes):** `status u8 | uptime_us u64 | sys_clk_hz u32`.

### 6.6 `GPIO_CONFIG` (`0x06` / `0x46`)

- **Request (`0x06`, 3 bytes):** `pin u8 | mode u8` (`0=INPUT_HIZ`, `1=INPUT_PU`, `2=INPUT_PD`, `3=OUTPUT`) `| initial_level u8` (`0` or `1`).
- **Response (`0x46`, 4 bytes):** `status u8 | pin u8 | mode u8 | level u8`.

### 6.7 `GPIO_READ` (`0x07` / `0x47`)

- **Request (`0x07`, 4 bytes):** `pin_mask u32` (bit `i` = `GP i`, `i in 0..28`; mask must have no invalid/reset bits).
- **Response (`0x47`, 13 bytes):** `status u8 | levels_mask u32 | uptime_us u64`.

### 6.8 `GPIO_WRITE` (`0x08` / `0x48`)

- **Request (`0x08`, 2 bytes):** `pin u8 | level u8` (`0` or `1`). Pin must be `ReadWrite` and configured `OUTPUT`.
- **Response (`0x48`, 11 bytes):** `status u8 | pin u8 | level u8 | uptime_us u64`.

### 6.9 `QUAD_START` (`0x09` / `0x49`)

- **Request (`0x09`, 19 bytes):**
  - `edge_hz u32` (`1..1000000`)
  - `dir i8` (`+1` forward `00→01→11→10`, `-1` reverse `00→10→11→01`)
  - `edge_count u32` (`0` = continuous, `>= 1` = finite exact edges)
  - `glitch_width_ns u32` (`0` = disabled, or `20..50000`)
  - `glitch_every_n u32` (`0` = disabled, or `>= 1` when `glitch_width_ns > 0`)
  - `glitch_chan_mask u8` (`0` when disabled, `1=A`, `2=B`, `3=both` when enabled)
  - `target_id u8` (`0` = S3 `GP9`/`GP10`, `2` = H723 `GP14`/`GP15`; other values return `ERR_BAD_ARG`)
- **Response (`0x49`, 17 bytes):** `status u8 | actual_edge_hz u32 | actual_glitch_ns u32 | start_uptime_us u64`.

### 6.10 `QUAD_STOP` (`0x0A` / `0x4A`)

- **Request (`0x0A`):** empty (`0` bytes). Stops PIO/DMA and returns the active quadrature pair (`GP9`/`GP10` or `GP14`/`GP15`) to Hi-Z `GPIO_IN`.
- **Response (`0x4A`, 17 bytes):** `status u8 | edges_emitted u64 | glitches_emitted u32 | tx_underrun_count u32`.

### 6.11 `QUAD_STATUS` (`0x0B` / `0x4B`)

- **Request (`0x0B`):** empty (`0` bytes).
- **Response (`0x4B`, 18 bytes):** `status u8 | active u8 | edges_emitted u64 | glitches_emitted u32 | tx_underrun_count u32`. Live counts are lower bounds until the shifter is stopped. Finite output holds its last state after completion until `QUAD_STOP` or session teardown. A TX underrun stops the waveform and releases the pad output enables.

### 6.12 `QUAD_GLITCH` (`0x0C` / `0x4C`)

Injects stationary bounce pulses on the selected target pair (`GP9`/`GP10` for `target_id = 0`, `GP14`/`GP15` for `target_id = 2`) while quadrature streaming is idle (`ERR_BUSY` if streaming). Returns the pair to Hi-Z `GPIO_IN` when finished (`QUAD_STOP` not required).

- **Request (`0x0C`, 12 bytes):** `chan_mask u8` (`1..3`) `| width_ns u32` (`20..50000`) `| gap_ns u32` (`100..10000000`) `| count u16` (`1..10000`) `| target_id u8` (`0` or `2`).
- **Response (`0x4C`, 11 bytes):** `status u8 | actual_width_ns u32 | emitted u16 | tx_underrun_count u32`.

### 6.13 `CAPTURE_START` (`0x0D` / `0x4D`)

Starts selected capture SMs simultaneously (`pio_enable_sm_mask_in_sync()`) on either `pio0` (S3 bank, bits `0..3`) or `pio2` (H723 bank, bits `4..7`). Their first input sample establishes `initial_levels`. The uptime reading brackets SM enable at microsecond resolution. Use edge ticks for relative timing and account for that alignment uncertainty when correlating against host or target time. The fixture expires captures at 70 s, below a single 31-bit epoch at 30 MHz. Stop within that time to retrieve results.

- **Request (`0x0D`, 2 bytes):** `chan_mask u8` (bits `0..3` on `pio0`: `0`=`GP6 pwm`, `1`=`GP7 dir`, `2`=`GP8 servo`, `3`=`GP2 loop_rx0`; bits `4..7` on `pio2`: `4`=`GP4 h723_pwm`, `5`=`GP5 h723_dir`, `6`=`GP11 h723_servo`, `7`=`GP27 h723_pwm_b`; nonzero single bank only — mixing `0x0F` and `0xF0` returns `ERR_BAD_ARG`) `| flags u8` (bit `0`=`stream_bulk_edges`).
- **Response (`0x4D`, 11 bytes):** `status u8 | active_mask u8 | start_uptime_us u64 | initial_levels u8` (bit `c` = initial GPIO level of channel `c`, matching `chan_mask` bit positions).

### 6.14 `CAPTURE_STOP` (`0x0E` / `0x4E`)

Stops active capture SMs on the selected PIO (`pio0` or `pio2`), drains their RX FIFOs, retires DMA, and returns capture pins to `GPIO_IN` before sending final bulk markers and summaries. The host requires a final packet (`flags |= 1`) for every streamed channel. A stop that cannot queue a final marker returns `ERR_BUSY` when the session still allows a reply.

- **Request (`0x0E`):** empty (`0` bytes).
- **Response (`0x4E`):** `status u8 | stop_uptime_us u64 | count u8 | ChannelSummary[count]` (`47` bytes each).

### 6.15 `CAPTURE_READ` (`0x0F` / `0x4F`)

Snapshots active capture summaries without stopping capture. Resetting a summary preserves the current level and timestamp epoch and begins new pulse/period pairing at the next rise.

- **Request (`0x0F`, 2 bytes):** `chan_mask u8 | reset_summary u8` (`0` or `1`).
- **Response (`0x4F`):** `status u8 | uptime_us u64 | count u8 | ChannelSummary[count]` (`47` bytes each).

#### `ChannelSummary` Layout (47 bytes)

| Field | Type | Notes |
|---|---|---|
| `chan` | `u8` | Capture channel index (`0..3` S3 `pio0`, `4..7` H723 `pio2`) |
| `initial_level` | `u8` | Level at capture start (or last `reset_summary`) |
| `final_level` | `u8` | Level after last observed edge |
| `overflow_count` | `u32` | `FDEBUG.RXSTALL` events + ring-buffer drops |
| `edges` | `u32` | Total rising + falling edges observed |
| `cycles` | `u32` | Complete rising-to-rising periods observed |
| `min_period_ticks` | `u32` | Minimum period in `capture_tick_hz` ticks (`0` if `cycles == 0`) |
| `max_period_ticks` | `u32` | Maximum period in `capture_tick_hz` ticks (`0` if `cycles == 0`) |
| `period_sum_ticks` | `u64` | Sum of `cycles` period durations |
| `min_high_ticks` | `u32` | Minimum complete high-pulse width (`0` if none) |
| `max_high_ticks` | `u32` | Maximum complete high-pulse width (`0` if none) |
| `high_sum_ticks` | `u64` | Sum of complete high-pulse widths |

## 7. Bulk Stream Messages (v4)

### 7.1 `BULK_EDGE_STREAM` (`0x81`, Fixture → Host)

- **Payload (`16 + 4 * count` bytes, max `count = 120` → `496 B ≤ 512 B`):**
  - `chan u8` (`0..7`)
  - `flags u8` (`bit 0 = final_flush`)
  - `dropped u32` (cumulative DMA and USB ring/staging losses plus observed sticky RX stall events on `chan` up to this chunk)
  - `count u16` (`0..120`)
  - `base_tick u64` (upper 64-bit tick epoch `tick64 & ~0x7FFFFFFFULL` of the first word in `raw_words`)
  - `raw_words u32[count]`: `bit 31 = new_level` (`0`/`1`), `bits 30..0 = monotonic 31-bit capture tick` (`capture_tick_hz`, `30.0 MHz`).
