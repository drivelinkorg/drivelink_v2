# Fixture Protocol v1

Binary control and bulk-stream protocol between the host PC (`host/test/bench/fixture.py`) and the RP2350 (Raspberry Pi Pico 2) HIL fixture over USB CDC. This protocol is versioned independently of the DriveLink wire protocol and carries **no backward compatibility**: the host refuses any fixture whose reported `proto_ver != 1`.

## 1. USB Identity

| Field | Value |
|---|---|
| Transport | USB CDC ACM |
| VID / PID | `0x1209` / `0x0011` (interim development PID per D-75, distinct from H723 `1209:0010`) |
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
- **Flags (`flags`):** `0x00` in v1; reserved bits must be `0`.

## 3. Message Type Ranges

| Range | Class | Direction | Semantics |
|---|---|---|---|
| `0x01–0x3F` | Control Request | Host → Fixture | One request produces one response (`msg_type \| 0x40`) with matching `seq` |
| `0x40–0x7F` | Control Response | Fixture → Host | First payload byte is always `status u8` |
| `0x80–0xBF` | Bulk Stream | Fixture → Host | Unsolicited data streams (C2 edge timestamps `0x81`, E bus tap `0x82`); host demuxes by `msg_type` without blocking control replies |
| `0xC0–0xFE` | Async Event | Fixture → Host | Reserved |

## 4. Status Codes

| Code | Name | Meaning |
|---|---|---|
| `0` | `OK` | Request succeeded |
| `1` | `ERR_UNKNOWN_OP` | Unrecognized control request `msg_type` |
| `2` | `ERR_BAD_LEN` | Decoded payload length does not match opcode schema |
| `3` | `ERR_BAD_ARG` | Invalid target, action, magic value, or out-of-range parameter |
| `4` | `ERR_BUSY` | Fixture cannot perform operation while another action is active |
| `5` | `ERR_UNSUPPORTED` | Operation requires a capability bit not supported by this build |
| `6` | `ERR_QUAL_FAILED` | Self-qualification completed and one or more checks failed tolerance |

## 5. Control Messages (v1)

All multi-byte integers are **little-endian**.

### 5.1 `HELLO` (`0x01` / `0x41`)

- **Request (`0x01`):** empty payload (`0` bytes).
- **Response (`0x41`):**
  - `status u8` (`0` = `OK`)
  - `proto_ver u16` (`1`)
  - `sys_clk_hz u32` (nominal `150000000`)
  - `capabilities u32`:
    - bit `0` (`0x0001`): `CAP_RESET_LINES`
    - bit `1` (`0x0002`): `CAP_SELF_QUAL`
    - bit `2` (`0x0004`): `CAP_REBOOT_BOOTSEL`
    - bits `3..9`: reserved for C2/D/E (`CAPTURE`, `GPIO`, `QUADRATURE`, `PLANT`, `I2C_TARGET`, `UART`, `BUS_TAP`)
  - `board_id u8[8]` (8-byte Pico unique board ID, matching USB serial in big-endian byte order)
  - `fw_ver_len u8` (`1..64`)
  - `fw_ver u8[fw_ver_len]` (UTF-8 string from root `VERSION`, e.g. `0.3.2+g1234567`)
  - `channel_count u8`
  - `channels[channel_count]`, each 4 bytes:
    - `role_id u8` (`1=LOOP_TX0`, `2=LOOP_TX1`, `3=LOOP_RX0`, `4=LOOP_RX1`, `5=MAIN_EN`, `6=MAIN_BOOT`, `7=AUX_EN`, `8=AUX_BOOT`, `9=PWM_CAP`, `10=DIR_CAP`, `11=SERVO_CAP`, `12=QUAD_A`, `13=QUAD_B`, `14=IMU_SDA`, `15=IMU_SCL`, `16=UART_TX`, `17=UART_RX`)
    - `kind u8` (`1=SELF_QUAL_TX`, `2=SELF_QUAL_RX`, `3=RESET_OD`, `4=CAPTURE_IN`, `5=QUAD_OUT`, `6=I2C_TARGET`, `7=UART`)
    - `pin_a u8` (RP2350 GPIO number, `0xFF` if unused)
    - `pin_b u8` (companion RP2350 GPIO number, `0xFF` if unused)

### 5.2 `RESET_TARGET` (`0x02` / `0x42`)

Drives target `EN` and `BOOT` (`GPIO0`) strictly **open-drain** (low or Hi-Z input).

- **Request (`0x02`, 6 bytes):**
  - `target_id u8`: `0` = S3 main (`GP18` EN, `GP19` BOOT), `1` = S3 aux (`GP20` EN, `GP21` BOOT); `2+` reserved (`ERR_BAD_ARG`).
  - `action u8`:
    - `0` = `RELEASE`: release both `EN` and `BOOT` to Hi-Z.
    - `1` = `PULSE_RESET`: release `BOOT` to Hi-Z, pull `EN` low for `pulse_ms`, release `EN`.
    - `2` = `ENTER_BOOTLOADER`: pull `BOOT` low, wait 5 ms, pull `EN` low for `pulse_ms`, release `EN`, hold `BOOT` low for `boot_hold_ms`, release `BOOT`.
    - `3` = `HOLD_RESET`: pull `EN` low and hold (released on `RELEASE`, USB detach, or `REBOOT_TO_BOOTSEL`).
  - `pulse_ms u16` (`1..5000`; `0` rejected as `ERR_BAD_ARG`)
  - `boot_hold_ms u16` (`0..5000`; used by `ENTER_BOOTLOADER`)
- **Response (`0x42`, 3 bytes):**
  - `status u8`
  - `target_id u8`
  - `lines_state u8`: bit `0` = `EN` pulled low (`1`) / Hi-Z (`0`), bit `1` = `BOOT` pulled low (`1`) / Hi-Z (`0`).

### 5.3 `SELF_QUAL` (`0x03` / `0x43`)

Runs the fixture's internal self-qualification loop across `GP0 → GP2` and `GP1 → GP3` (`330 Ω` resistors):
- **PWM checks (3 frequencies):** `1 kHz` @ 50% duty, `20 kHz` @ 25% duty, `100 kHz` @ 75% duty on `GP0 → GP2`.
- **Quadrature checks (2 rates):** `1 kHz` edge rate forward (`+1`) and `50 kHz` edge rate reverse (`-1`) on `GP0`/`GP1` → `GP2`/`GP3`.
- **Stated resolution & pass tolerances:**
  - PIO timestamp resolution: `1 / 150 MHz ≈ 6.67 ns` (1 tick).
  - PWM frequency/period: `±0.5%` (or `±2` ticks, whichever is larger).
  - PWM duty: `±1.5%` (`15,000 ppm`).
  - Quadrature edge rate: `±1.0%` (`±2` ticks/edge), minimum `>= 4` edges, direction must match (`+1` or `-1`), A/B phase `90° ± 15°` (measured phase ratio `0.25 ± 0.042` of full quadrature cycle).
- **Response (`0x43`):**
  - `status u8` (`0 = OK` when `overall_pass == 1`, `6 = ERR_QUAL_FAILED` when `overall_pass == 0`; the full measurement body is always included so failures are diagnosable)
  - `overall_pass u8` (`1` or `0`)
  - `pwm_count u8` (`3`), followed by `pwm_count` records of `21` bytes each:
    - `target_hz u32`
    - `target_duty_ppm u32`
    - `measured_period_ticks u32`
    - `measured_high_ticks u32`
    - `edges u32`
    - `pass u8`
  - `quad_count u8` (`2`), followed by `quad_count` records of `18` bytes each:
    - `target_edge_hz u32`
    - `measured_edges u32`
    - `period_ticks u32` (average full 4-state cycle ticks)
    - `phase_ticks u32` (ticks from A rising to B edge in direction of motion)
    - `direction i8` (`+1` forward, `-1` reverse, `0` unknown/stalled)
    - `pass u8`

### 5.4 `REBOOT_TO_BOOTSEL` (`0x04` / `0x44`)

- **Request (`0x04`, 4 bytes):** `magic u32` (`0xB0075E11`). Wrong magic returns `ERR_BAD_ARG`.
- **Response (`0x44`, 1 byte):** `status u8` (`0` = `OK`). After transmitting and flushing the reply, the fixture releases all open-drain reset lines and reboots into the RP2350 ROM PICOBOOT interface (`rom_reset_usb_boot(0, 0)`).
