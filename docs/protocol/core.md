# Core protocol v15

The core protocol carries every command, reply and stream between the host
and a main controller, except diagnostics ([diag](diag.md), v4) and time
([time](time.md), v1, on 0x02/0x42), which have versions of their own.
Firmware and host tools use the same core version together.

## Messages

Commands use registry MSG_TYPE `core_command` (0x01); responses use
`core_response` (0x41). All integers are little-endian. Version is 15.

- Request: `version u8 | seq u8 | family u8 | op u8 | body`.
- Response: `version u8 | seq u8 | family u8 | op u8 | result u8 | detail u8 | body`.
- The reply to a malformed header uses family/op 0xFF. It echoes seq only when
  the request had the device's version and was long enough to hold one.
- **Another version.** A device refuses a request of another core version without
  reading past the version byte: version is its own, seq 0, family/op 0xFF. A
  host therefore recognizes the refusal by its version and family/op, whatever
  its seq, and reports both versions.
- **Updates of older versions.** A host speaks the older versions of its table for a firmware update only: GET_INFO,
  the OTA family, DISARM, REBOOT and REBOOT_TO_LOADER
  ([OTA](ota.md#devices-of-older-core-versions)). So a PR that raises this version adds the one before it to that table.
- Fixed bodies have exact lengths.
- Rejected operations have no body, except OTA WRITE's documented OtaOffset
  and OtaBackend error bodies ([OTA](ota.md)) and an aux update WRITE's
  AuxUpdateOffset and AuxUpdateFull ([aux updates](aux-update.md#write)).
- `Ok` and `PendingReboot` are accepted outcomes.
- Result, detail, family and operation numbers come from `registry.yaml`'s
  `wire_enums`, exported by generated `registry.hpp`; never renumber them.
- Details 54 to 58 are the agent's; a device never sends them.

| Family | Section |
|---|---|
| 1 System | [System](#system-family-1), [Arming and safety](#arming-and-safety) |
| 2 Layout | [Layout](#layout-family-2) |
| 3 Describe | [Describe](#describe-family-3) |
| 4 Param | [Param](#param-family-4) |
| 5 Group | [Group](#group-family-5) |
| 6 Capture | [Capture](#capture-family-6) |
| 7 Testgen | [Test generator](#test-generator-family-7) |
| 8 Action | [Action](#action-family-8) |
| 9 OTA | [OTA family, state machine and boot contract](ota.md) |
| 10 AuxUpdate | [Aux updates](aux-update.md) |

### Encodings

- **String:** `length u16 | UTF-8 bytes` without a terminator, except
  device names ([SET_NAME](#set_name)) and layout command labels (u8 length,
  1..16 non-NUL bytes).
- **Ref:** `type u8 | instance u8 | item u16`.
- **Scalar value:** a 4-byte slot, with the type declared by its descriptor
  (IEEE binary32 for f32).
- **Page prefix** of every paged response: `total u16 | next u16 | count u8`.
  The cursor is an index, 0xFFFF means complete. Cursors past total are
  rejected. A page contains whole entries only; an entry that cannot fit
  returns BufferTooSmall.

## Sources

A source is an ordinary persisted u32 param, `reboot_required`, with item flag
`Source` (0x80). Its value names the signal it follows:
`type << 24 | instance << 16 | item_id`; zero disconnects it. This packed
numeric representation differs from both a Ref's serialized field order and
existing instance wiring.

- The target must be a signal or input of the source's value type. Unknown
  targets, params/actions and type mismatches return `BadRef`.
- Removing a referenced instance returns `Referenced`.
- There is no source op.

The generator adds two signals per source. Hosts discover them by name; the
CLI and host descriptor JSON also expose `is_source`. Both signals work with
ordinary subscriptions and capture.

| Signal | Value |
|---|---|
| `<param>.value` | the target's value type. An invalid sample's value is not meaningful. |
| `<param>.age_us` | u32, microseconds. `0xFFFFFFFF` means no valid sample; real ages saturate at 0xFFFFFFFE. |

Sampling:

- Failed producers leave their consumers running, with invalid samples.
- **Across loops,** one snapshot contains all requested values from the same
  producer tick; the consumer gets the latest complete snapshot and its age
  at consumer tick start. A paused producer leaves its last snapshot in place
  and age increases.
- **In the same loop,** sources sample just before the consumer ticks, after
  their producer, with age zero.
- Same-loop cycles return `WiringCycle`; cross-loop cycles are permitted.
- ARM/DISARM preserve sources.
- A consumer decides how much staleness is acceptable.

`limits.link_values` (system 0x0015) is the maximum number of distinct target
values per ordered pair of different loops (default 32). Repeated targets
within a pair share one slot. Exceeding it returns `Capacity` and leaves the
pending layout unchanged.

## System (family 1)

Requests have empty bodies except SET_NAME and BenchStall.

| Op | Operation | Contract |
|---|---|---|
| 1 | GET_INFO | [GET_INFO](#get_info) |
| 2, 3, 4 | ARM, DISARM, ACK_FAULT | [Arming and safety](#arming-and-safety) |
| 5–9 | SAVE, REVERT, FACTORY_RESET, REBOOT, EXIT_SAFE_MODE | [Configuration and reboot](#configuration-and-reboot) |
| 10 | SET_NAME | [SET_NAME](#set_name) |
| 11 | LINK_CONFIRM | [Link settings and trial](#link-settings-and-trial) |
| 12 | REBOOT_TO_LOADER | [Configuration and reboot](#configuration-and-reboot) |
| 13 | GET_TASK_STATS | [GET_TASK_STATS](#get_task_stats) |
| 14 | GET_CRASH_RECORD | [GET_CRASH_RECORD](#get_crash_record) |
| 253, 254 | BenchStall, BenchCrash | [Bench operations](#bench-operations) |

### GET_INFO

The reply, in order:

```text
protocol_version u8 | firmware_version string | build_id string |
descriptor_hash u32 | capture_capacity u32 | max_payload u16 |
running_instances u8 | flags u8 | loop_count u8
per running loop: loop_id u8 | name string | rate_hz u32 | loop_flags u8
id_len u8 | device_id bytes | name_len u8 | name bytes | link_trial_ms u32 |
mcu_kind u8 | core_count u8 | board_id u16 | hwcaps_hash u32 | link_transport u8 |
image_len u8 | image bytes | closed_groups u8
```

| Field | Meaning |
|---|---|
| `build_id` | The first 8 ELF SHA-256 bytes as 16 hex characters. |
| `descriptor_hash` | See [the descriptor hash](definitions.md#the-descriptor-hash). |
| `capture_capacity` | The largest capture ring in bytes ([Capture](#capture-family-6)). |
| `running_instances` | Includes running loop instances, excludes the system. |
| `flags` | pending_reboot 1, layout_invalid 2, config_loaded_from_nvs 4, safe_mode 8. |
| `loop_count` | Running loops. Safe mode has zero. |
| `loop_id` | Can have gaps and is not the loop's position in this list. |
| `loop_flags` | Bit 0 `realtime`; the other bits are reserved and zero. |
| `device_id` | 1–16 opaque bytes. The S3 reports its six factory MAC bytes in native order. CLI JSON prints two lowercase hex digits per byte. |
| `name` | 0–16 UTF-8 bytes without a terminator, empty by default. Display the ID when unnamed. Names need not be unique. |
| `link_trial_ms` | What is left of a [link trial](#link-settings-and-trial), rounded up: 0 only when none runs. |
| `mcu_kind`, `board_id` | Values of the `hwcaps` registry. |
| `hwcaps_hash` | Identifies the board table. An unknown board ID or hash still permits normal operations. Pin planning requires a matching table on the host. |
| `link_transport` | The running host link's (`uart` 1, `usb_cdc` 2), which on a board with a UART option can differ from the board's default ([link settings](#link-settings-and-trial)). |
| `image` | The running build's image name, copied from its [app descriptor](ota.md#app-descriptor): 1–16 printable ASCII bytes without spaces, such as `esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip` or `stm32h723`. Empty only when the build carries no descriptor. |
| `closed_groups` | The board's `hwcaps` pin groups the firmware keeps closed this boot: bit 0 `octal` (the octal PSRAM data pins), bit 1 `psram` (the PSRAM chip select). The other bits are reserved and zero. |

Layout validation refuses a pin in a closed group with GpioNotAllowed, and the
host planner treats it as reserved.

### GET_TASK_STATS

An empty, read-only request. The reply is `count u8`, at most 16 records, then
the task heap:

```text
kind u8 | loop_id u8 | free_stack_bytes u32
requested i8 | initial i8 | initial_cpu i8 | effective i8 | current_cpu i8
...
heap_free u32 | heap_min_free u32 | heap_largest_free u32
```

**Kinds** (multi_controller/D-115). Every kind but loop is a fixed task,
reported at most once; a reply holds at most 8 fixed and 8 loop records.
Unknown kinds are malformed. Each platform maps its own task names onto the
kinds; only the H723 reports USB service and watchdog.

| Kind | Task | Host name | Platform task names |
|---|---|---|---|
| 0 | main | `main` | |
| 1 | link RX | `link_rx` | S3 `uart_rx`, H723 `link_rx` |
| 2 | link TX | `link_tx` | |
| 3 | diagnostics | `diag` | |
| 4 | timer | `timer` | S3 `esp_timer`, H723 `timer_service` |
| 5 | configuration | `core_cfg` | |
| 6 | loop | `core_loop_<id>` | |
| 7 | USB service | `usb_service` | |
| 8 | watchdog | `watchdog` | |

**Fields:**

- Only loop records carry an instance ID in `loop_id`. Other rows use 255.
- A `free_stack_bytes` of zero means unavailable, on the native backend.
- Placement uses -2 for unavailable and -1 for unrestricted affinity. The S3
  guarded build also reports the initial and first effective pinned placement
  for the affinity smoke. The tasks other than loops report only `effective`,
  the core each is pinned to now.
- The heap block (multi_controller/D-123) holds the RTOS task heap's free
  bytes, the least free since boot and the largest free block. The H723 reports
  its FreeRTOS heap; the S3 and the native build report zeros (unavailable).
  The SDK returns it with the rows, and the CLI prints it with `heap-stats`.

### GET_CRASH_RECORD

An empty, read-only request that returns `reset_reason u8 | kind u8`. Kind 0
is a reset reason alone. Panic (1) and watchdog (2) records append:

```text
cpu u8 | pc u32 | cause u32 | fault_address u32 | crashed_elf_sha256[32] | task_name[16]
```

- The task name is zero-padded when shorter than 16 bytes and all zero when
  unavailable.
- S3 reset reasons and fault fields come from ESP-IDF and Xtensa. The S3
  reports zero for the cause and fault address of watchdogs and explicit
  aborts.
- The bounded record is retained across a panic reboot and served from the boot
  snapshot. A later reset without a captured fault returns a reset reason alone.
- Use the crashed ELF SHA-256 to select the ELF for address decoding.

### Configuration and reboot

SAVE (5), REVERT (6), FACTORY_RESET (7), REBOOT (8) and EXIT_SAFE_MODE (9)
wrap the core operations. FACTORY_RESET, REBOOT and EXIT_SAFE_MODE reply, wait
for command TX to drain, then reboot. A drain timeout cancels the reboot
without a report; a host may retry REBOOT.

REBOOT_TO_LOADER (12) has an empty request and success body. It is refused
while armed. On the S3 it enters ROM download mode after the reply transmits
and TX drains. A send or drain failure cancels loader entry. The command does
not commit an OTA candidate. Targets without a loader action return
`InvalidArgument/Unsupported`.

### SET_NAME

SET_NAME (10): `name_len u8 | name bytes`, empty success body. The body must
match the length exactly.

- Names are valid UTF-8 scalar sequences without C0/C1 controls
  (U+0000..001F, U+007F..009F), 0–16 bytes; empty clears the name. The limit is
  bytes, not characters. No trimming, normalization or truncation.
- Invalid names return InvalidArgument/BadValue without mutation.
- It applies live in RAM, including while armed, and sets `nvs_dirty`.
- SAVE persists it with the configuration in the same A/B layout commit; REVERT
  restores it after its parameter batches succeed. NoSavedConfig leaves it
  unchanged. FACTORY_RESET clears it.
- Identity remains readable in safe mode.

### Bench operations

Both exist only in an explicit `CONFIG_CORE_BENCH_CRASH=y` test build
(default off; vdev: `--allow-crash`). Normal builds answer Unsupported.

- **BenchCrash** (254) responds, then aborts.
- **BenchStall** (253) takes `loop u8 | duration_ms u16`, 1..10000 ms. It
  schedules deliberate busy work in that loop, withholding its Task WDT feed.
  It is for bare-board monitor/WDT verification.

## Layout (family 2)

| Op | Request body | Reply body |
|---|---|---|
| LIST_INSTANCES (1) | `view u8, start u16` | page prefix, then entries |
| ADD_INSTANCE (2) | `type u8, loop u8, label_length u8, label bytes` | allocated instance u8 |
| REMOVE_INSTANCE (3) | `type u8, instance u8` | empty |
| SET_LABEL (4) | `type u8, instance u8, label_length u8, label bytes` | empty |
| DISCARD_PENDING (5) | empty | empty |

**LIST_INSTANCES.** View 0 is configured records, including failed/offline
records; view 1 is the pending layout, falling back to configured records when
no pending copy exists. Entry: `type u8 | instance u8 | loop u8 | state u8 |
label string`. States: running 0, failed 1, invalid 2, dependency_missing 3,
offline 4; pending entries use 0xFF. Comparing the views reveals additions,
removals and label changes.

**ADD_INSTANCE.** For modules, loop 0xFF selects the lowest-numbered compatible
loop in the effective pending layout; no match returns LoopMismatch. For the
built-in `loop` type (0x05), loop must be 0xFF: the loop's instance id is its
loop id. No instance is created until SAVE/reboot.

**The pending view.** SAVE retains the pending view until reboot or discard. A
pending view contains the effective values that SAVE will write, including
live values from original records.

### Pins and units

Layout validation checks each entry's pins and units against the board
([boards](../boards/README.md)) with the `hwcaps` checker, from the type's pin
needs ([definitions](definitions.md#wiring-and-pins)).

- An unset pin claims nothing.
- Units are explicit: the device never picks one (multi_controller/D-87).
- A refused layout op or pending SET is InvalidArgument with the first
  refusal's detail.
- An entry of a saved layout that fails is Invalid at boot, with
  `core.LayoutInvalid` naming the detail (multi_controller/D-91).

| Detail | Name | When |
|---|---|---|
| 23 | `GpioConflict` | a pin is used twice, by entries or by one entry's two pins |
| 24 | `GpioNotAllowed` | a pin the MCU lacks, a reserved or link-only pin of the board, a pin of a pin group the device closed (ESP32-S3: GPIO26 and 33–37 by its PSRAM), or a pin the link holds |
| 30 | `Capacity` | the layout has more pin claims, shared frequencies, or SPI chip selects than the checker or SPI unit holds |
| 64 | `PinUnsafeAtReset` | an output on a strapping or debug pin (S3 GPIO 0, 3, 45, 46 or the WeAct's PA15). Inputs are allowed (multi_controller/D-93) |
| 65 | `PinInputOnly` | an output on an input-only pin |
| 66 | `PinFunction` | the pin cannot serve the function on this MCU |
| 67 | `UnitRequired` | a set peripheral pin whose unit (or LEDC timer) is unset |
| 68 | `InvalidUnit` | a unit or timer the MCU does not have, or a timer named on an MCU without frequency timers |
| 69 | `UnitPinMismatch` | a fixed-function pin that the named unit does not reach |
| 70 | `GroupMismatch` | the pins of one group (an encoder's A and B, a bus) not on one unit |
| 71 | `ChannelConflict` | two pins on one channel of a fixed-function unit |
| 72 | `UnitBusy` | a unit another entry already uses |
| 73 | `FrequencyConflict` | a shared frequency timer named at a second frequency |
| 81 | `DriveUnavailable` | a pin's `drive` level that the MCU or the pin lacks. `auto` always passes. A SET of a live `drive` setting is refused with it too, also when only the pending pin lacks the level (pin_drive/D-16) |

Open PSRAM pin groups allow manual assignments that pass the usual checks. Host
auto-allocation ranks pins in open groups last.

## Describe (family 3)

GET_TYPES lists system, loop and the running target's registered module types
in type-ID order. GET_ITEMS and GET_ENUM resolve types from the same list.
GET_INFO's descriptor hash covers that set and its pin requirements.

Every response starts with the page prefix ([Encodings](#encodings)).
No descriptor is truncated or split. Names/descriptions use UTF-8 byte lengths.
The generator rejects complete descriptor responses over 1024 bytes and
exports `kDescriptorMinPayload`; firmware statically checks its receive limit.

| Op | Request body | Entry |
|---|---|---|
| GET_TYPES (1) | `start u16` | `type u8, loop_mask u8, name string` |
| GET_ITEMS (2) | `type u8, start u16` | below |
| GET_ENUM (3) | `type u8, item u16, start u16` | `value u8, name string`. Non-enum items have an empty list. |
| GET_CODES (4) | `start u16` | `source u8, code u16, severity u8, kind u8, flags u8, name string`. Flags: clears 1, blocks_arm 2, disarms 4. |

GET_ITEMS entry:

```text
id u16 | kind u8 | value_type u8 | flags u16 | limits_present u8 |
min u32 | max u32 | default u32 |
name string | unit string | description string | ref string |
action_placement u8 | blob_direction u8 | nargs u8 | nresults u8
per argument, then per result: value_type u8 | name string | unit string
```

- `limits_present`: bit 0 `min`, bit 1 `max`.
- `loop_mask`: bit 0 allows real-time loops, bit 1 allows other loops; system
  and loop have mask zero because they run in no loop.
- `ref` is empty for non-wiring items. A bare name such as `bus` matches a
  category, while a dotted name such as `bus.i2c` matches the full type name.
  Both forms use the same [wiring reference value](definitions.md#wiring-and-pins).
- Kinds/types, loop masks, action placements and item flags use the explicit
  values in `defs.hpp` ([the descriptor format](definitions.md#the-descriptor-format)).
  Flag bits 10..15 are zero. Among them:
  - `Gpio` 0x20 and `RefTicksAfter` 0x40;
  - `Tune` 0x0100: a live numeric or enum param that the host's Tune screen
    shows (gains, and the enum that selects them; see
    [adding-a-module.md](../adding-a-module.md));
  - `HwUnit` 0x0200: a `reboot_required` u8 that names a peripheral unit,
    `0xFF` for none (multi_controller/D-87). Hosts treat it like a GPIO: `null`
    in a config file.
- Retired definitions are absent.
- Module diag source IDs are resolved from module type YAMLs when referenced by
  the diagnostic definitions; the retired manager sources (`motor_manager`
  0x10, `time_sync` 0x11) stay reserved.

## Param (family 4)

| Op | Request body |
|---|---|
| GET (1), GET_PENDING (3) | `count u8, count * Ref` |
| SET (2) | `count u8, count * (Ref, value u32)` |

Accepted responses: `count u8 | count * applied_value u32` in request order.
At most 64 entries. A response must fit before any SET is attempted.

- GET reads configured parameter shadows; GET_PENDING reads the effective
  pending layout.
- SET applies the existing atomic batch and domain rules:
  - live system and loop params share the config-task domain;
  - module batches must name a single actual loop ID;
  - reboot-required params and pending-only instances use the pending domain.
    Pending writes answer PendingReboot.
- Values outside numeric limits are clamped and returned; invalid types,
  NaN/Inf, enums and wiring are rejected.

### Pending system settings

A `reboot_required` system param (type 0) follows the module rule:

- SET stages the value in the pending copy beside the pending layout and answers
  PendingReboot. It shares a batch with other pending params, never with live
  ones. Staging sets `pending_reboot` and `nvs_dirty`; ARM is then refused with
  RebootPending.
- GET is the value the device runs with. GET_PENDING is the value SAVE writes
  and the boot after it uses. For a live system param both are the live value.
- SAVE writes the pending value with the layout, in the same A/B commit.
  DISCARD_PENDING drops the whole pending copy. REVERT restores live params only
  and keeps the pending copy.
- The whole pending layout is validated against the pending system settings, on
  every layout op and pending SET. A setting that would make a valid entry
  invalid is refused with that entry's result and detail.
- After SAVE and then DISCARD_PENDING, GET_PENDING is again the value loaded at
  boot, as for the layout; NVS keeps the saved one and `pending_reboot` stays
  set. A further SAVE writes back what GET_PENDING shows.
- In safe mode every `reboot_required` system param runs at its default. GET
  shows that; GET_PENDING shows the saved value, which SAVE keeps. Nothing is
  staged by that difference.

The boot counts a crash before it reads the settings, and reads them before it
sizes anything from them.

### Limits

The `limits.*` system params are persisted, `reboot_required` u16 settings. A
boot sizes the device from them. Defaults and ranges are in
[types/system.md](types/system.md).

| Param | Limits |
|---|---|
| `limits.loops` (0x0010) | loop instances |
| `limits.instances` (0x0011) | module instances, counted apart from the loops |
| `limits.sub_groups` (0x0012), `limits.cmd_groups` (0x0013) | the group pools |
| `limits.group_entries` (0x0014) | entries per group |
| `limits.link_values` (0x0015) | distinct source values per ordered loop pair |
| `limits.capture_refs` (0x0016) | values per capture |
| `limits.capture_kb` (0x0017) | the capture ring, in KB |

- GET is the limit in effect, which hosts size themselves by. `max_payload` caps
  `limits.group_entries` and `limits.capture_refs` there (see Group and Capture);
  GET_PENDING keeps the setting. The PSRAM caps the capture ring, and GET_INFO's
  `capture_capacity` is the result.
- A limit below what the pending layout uses is refused with
  NoMemory/`Capacity`. ADD_INSTANCE checks the pending limit, so a limit can be
  raised and used before the same SAVE and reboot.
- A pending edit that makes the settings and the layout need more RAM than the
  device has is refused with NoMemory/`NotEnoughMemory` (61): any limit, a loop's
  `stack_bytes`, or ADD_INSTANCE. The device estimates on the safe side, from
  the internal heap that was free at boot. An edit that needs no more RAM than
  before is always accepted, and a saved layout always boots.
- In a SET these refusals carry the index of the batch's first system param (0
  without one).
- A layout entry past its limit (a layout saved by a build with larger limits)
  is listed as Invalid and kept by SAVE. In safe mode the default limits
  run, and the layout is checked against the saved ones; every entry is listed.

### Link settings and trial

The link to the host has four `reboot_required` settings:

| Param | Values |
|---|---|
| `link.baud` (0x0030) | an enum of 115200, 230400, 460800, 921600, 1000000, 1500000, 2000000 and 3000000 baud; default 921600 |
| `link.tx_pin` (0x0031), `link.rx_pin` (0x0032) | the UART pins |
| `link.transport` (0x0033) | `uart` 1 or `usb_cdc` 2 |

The baud and pins are the UART link's; on a USB link they wait for a switch to
UART. The device keeps them apart from the rest of the configuration: one
**confirmed** link, and one saved **trial**.

Their defaults are the board's factory link, which the device serves through its
running system descriptor (multi_controller/D-173): 43/44 and `uart` on the S3 devkit, PD8/PD9
(0x38/0x39) and `usb_cdc` on the WeAct H723. A board offers its default
transport and, where its `hwcaps` table names UART pins, a UART option.
On a board that offers no UART link, link setting changes and LINK_CONFIRM
return `InvalidArgument/UartSettingsUnavailable` (detail 63). A board with a
UART option (the WeAct H723) accepts them on either transport
(multi_controller/D-169).

**Setting the link**

- SET checks the four together:
  - TX equal to RX, or a pin that an instance uses, is
    InvalidArgument/`GpioConflict`;
  - a pin outside the board's policy, or a TX and RX pair that no UART of the
    MCU joins, is `GpioNotAllowed`;
  - a transport the board does not offer is `TransportUnavailable` (74).
- Pins are never clamped.
- No module can claim the running, staged, confirmed or saved UART link pins,
  nor, on the S3, GPIO 43 and 44 (`GpioNotAllowed`): the ROM prints on 43 at
  every reset. UART link pins are reserved only for the links that run on UART.
- SAVE writes a changed link as the trial, last of all. SAVE of the confirmed
  link drops a saved trial. FACTORY_RESET drops it too, and keeps the confirmed
  link: it never cuts a device off.
- From a USB link to a USB link only the UART rate and pins change, which wait
  for a switch to UART: SAVE stores them as the confirmed link at once, and no
  trial runs.

**The trial**

- The next normal boot runs the trial **once**. It is marked as used before the
  link opens, so a crash, a power loss, or the end of the time comes back on the
  confirmed link. In safe mode, and on an OTA image that is not confirmed, the
  boot runs the confirmed link and leaves a saved trial for a later boot.
- A trial lasts 30 s when only the rate changed, 120 s when a pin or the
  transport did. A host on the trial's transport confirms it: after a switch
  from USB to UART, the host on the UART.
- GET_INFO's `link_trial_ms` shows it. GET is the trial's link and GET_PENDING the
  confirmed one, which the next boot runs; the `pending_reboot` flag is not set by
  it. Before the reboot the flag is set, so a host can tell "not rebooted yet"
  from "reverted".
- **LINK_CONFIRM** (system op 11, empty body, empty success body) stores the
  running link as the confirmed one and answers after the write. Without a trial,
  after its time, or a second time it is InvalidArgument/`NoLinkTrial` (60). A
  failed write is Fault/`StorageFailed`: the trial goes on, and LINK_CONFIRM may
  be sent again. Confirm only after GET_INFO showed the expected device id;
  settle a lost reply by reading GET_INFO and GET, not by sending it again.
- At the end of its time the device DISARMs, reports `core.LinkReverted` and
  reboots half a second later. GET_INFO shows at least 1 ms until then.
- During a trial ARM, OTA BEGIN and a SET of any link setting are
  Busy/`LinkTrialActive` (59). OTA BEGIN is Busy/`RebootPending` while a link change
  is staged or saved. SET of a link setting is Busy/`OtaPendingConfirm` on an OTA
  image that is not confirmed.
- A transport that fails to open on a trial falls back to the confirmed link at
  once, and from there to the board's factory one for that boot.
  `core.LinkReverted` reports each step (arg0 0 for a USB link); nothing is
  stored.

**Recovery boot** (boards with a recovery key; the WeAct H723's K1, pressed at
reset and released within 1.5 s, multi_controller/D-170): the boot runs the
board's factory link as a trial that stores nothing. LINK_CONFIRM makes it the
confirmed link; without one the device reboots after 120 s to its confirmed
link, and a reset without the key goes straight back to it. A saved change not
tried yet is dropped at the recovery boot, so GET_PENDING shows the confirmed
link.

**Finding the rate.** A host that does not know the rate sends GET_INFO at one
rate after another; the device answers at its own only. One that opens the link to
disarm sends fast DISARM instead, which a device with a starved config task still
answers.

**Stored records.** The link records have format 2, which carries the
transport. A format-1 record reads as missing, so the device comes up once on
its factory link.

### Diagnostic timing

`diag.counter_period_ms` and `diag.poll_ms` (0x0020 and 0x0021; 0x0022 is
retired) are live, persisted u16 settings: how often changed counters are sent
and how long a record waits at most. Counters are looked at once per poll, so a
period shorter than the poll takes the poll.

## Group (family 5)

All groups are boot-allocated resources, with independent subscription and
command IDs. They survive reconnects but are never persisted.

- Limits are `limits.sub_groups`, `limits.cmd_groups` and
  `limits.group_entries`; read the capacities through these system params.
- The effective entry limit is min(`limits.group_entries`,
  floor((max_payload - 19)/4)), so both a complete LIST record and telemetry
  fit. A 128-byte build advertises 27.
- The channel is registry SubGroupChannelFirst + subscription ID, or
  CmdGroupChannelFirst + command ID.

| Op | Request body |
|---|---|
| SUB_CONFIG (1) | `group u8, loop u8, divider u16, count u8, count * Ref` |
| SUB_ENABLE (2) | `group u8, enabled u8` (exactly 0 or 1) |
| SUB_CLEAR (3) | `group u8` |
| CMD_CONFIG (4) | `group u8, loop u8, count u8, count * Ref` |
| CMD_CLEAR (5) | `group u8` |
| LIST (6) | `start u16` |

Successful mutations return `epoch u8, channel u8`.

**Configuration rules**

- CONFIG enables the group; SUB_ENABLE requires a configured group.
- Divider is 1..65535 loop executions (skipped timer periods do not advance it).
- Zero-entry groups are allowed, including a command group used only for
  keepalives.
- References are unique, bound signals or inputs from running instances on the
  named loop; command groups accept only inputs. A loop instance's statistic
  signals belong to its own ID, despite its record having no parent loop.
  Offline and pending-only instances cannot be bound.
- An input can belong to only one command group (`AlreadyBound`); subscriptions
  may overlap.
- Command CONFIG/CLEAR are refused while armed; subscription changes are
  allowed.

**Mutations.** Each mutation swaps at a tick boundary, increments a wrapping u8
epoch, resets the divider phase, and discards old command and telemetry
mailboxes. CLEAR leaves an unconfigured slot with its advanced epoch.

- For a cross-loop rebind, the old loop commits the handoff and relinquishes
  access before the new loop uses the group.
- The caller waits up to three owning-loop periods plus 5 ms; if the loop has
  not claimed the swap it is withdrawn (`Busy/Withdrawn`), with no change. A
  claimed swap completes definitely. A paused/stalled loop can therefore refuse
  a mutation.
- A command frame, a loop step or a telemetry read holds a group for a moment; a
  mutation waits a short, bounded time for it, and answers `Busy/StagingBusy`
  with no change only if the group stays held past that.

**LIST** starts with the page prefix ([Encodings](#encodings)). There is no
capacity prefix. It lists every slot, subscriptions first, then commands, each
in ascending ID:

`kind u8 (0 subscription, 1 command), group u8, flags u8, loop u8, epoch u8,
divider u16, n u8, n * Ref`

Flags are configured=1, enabled=2. Empty slots have flags=0, loop=0xFF,
divider=1, n=0. Command divider is always 1. Pages contain whole entries and
never truncate a reference list.

### Group streams

**Subscription payload:** `version u8, epoch u8, counter u16, timestamp_us u64,
n * value u32` (12 + 4*n bytes). Values follow configuration order and descriptor
types.

- Samples are latched together at the end of the owning loop's tick. The
  timestamp is that tick's start time. Loop statistics reflect the previous
  completed tick.
- Latest samples replace unsent ones. Counter increments for each published
  sample, wraps at 65536, and stays continuous across mutations.
- The host drops a frame with a stale epoch before interpreting its values. An
  8-bit epoch cannot distinguish frames retained across 256 mutations; clients
  must not retain frames across epoch reuse or device reboot.

**Command payload:** `version u8, epoch u8, counter u16, n * value u32`
(4 + 4*n bytes); a prefix-only frame is a keepalive for any configured group.

- Counters are informational and do not enforce order. CONFIG order defines
  value types.
- All values are validated before publishing the mailbox: invalid bool/narrow
  integer/enum, non-finite f32, wrong version, epoch or exact length,
  unconfigured ID or a busy mailbox rejects the whole frame and increments
  core.CommandFrameRejected.
- Valid numeric values outside descriptor limits are clamped, as with params.
- Keepalives update the receipt time without replacing pending values.
- RX never writes module storage.
- The loop consumes the latest accepted values at its start boundary only when
  armed and their receipt time is strictly after the current ARM instant. Old
  values are discarded while disarmed; a keepalive never revives them.
- NaN is rejected on the wire. The low-level host API uses typed slot bits;
  libdrivelink replaces a NaN given to `write()` with the group's hold value
  before it sends.

## Capture (family 6)

One capture records signals or inputs of one loop into a ring of
`samples × count × 4` bytes, up to `limits.capture_refs` of them (system 0x0016,
default 16, capped so STATUS fits the payload).

- The ring is allocated at CONFIG and kept until the next CONFIG. It is in PSRAM
  on the S3 (internal RAM, at most 32 KB, without PSRAM) and in a fixed 64 KB
  buffer in internal RAM on the H723.
- GET_INFO's `capture_capacity` is the largest ring: the smaller of
  `limits.capture_kb` and that memory (on the S3 the largest free PSRAM block at
  boot).
- Captures are not persisted, survive DISARM and record while disarmed; a
  reboot leaves the capture unconfigured.

| Op | Request body | Reply body |
|---|---|---|
| CONFIG (1) | `loop u8, divider u16, samples u32, pre_trigger u32, trigger, count u8, count * Ref` | empty |
| ARM (2) | empty | empty |
| ABORT (3) | empty | empty |
| STATUS (4) | empty | see below |
| READ (5) | `first u32, count u16` | `first u32, count u16, count * n * value u32` |
| TRIGGER (6) | empty | empty |

### Trigger

The trigger is always 10 bytes: `kind u8, Ref, edge u8, value u32`. Edges:
rising 0, falling 1. Fields a kind does not use must be zero.

| Kind | Fires |
|---|---|
| manual 0 | on TRIGGER |
| testgen_start 1 | on the next due sample after generation starts on the capture's loop |
| value_change 2 | when the trigger value's 4-byte slot differs from the previous sample's |
| threshold 3 | when the previous sample is below (rising) or above (falling) `value` and the current one reaches it, compared in the item's type (f32, i32, otherwise unsigned) |

- TRIGGER forces the next sample to be the trigger in any kind.
- `value` must be a valid encoding of that type (NaN/Inf and out-of-type values
  are rejected); it is not clamped to the item's limits.
- The trigger ref is a bound signal or input of a running instance in the capture
  loop, and need not be captured.
- Neither value_change nor threshold can fire on the first sample after ARM. Both
  are evaluated only on recorded samples, so at a divider above 1 a value that
  changes and returns between two recorded samples is not seen.

### Validation and refusals

CONFIG validates everything before it changes anything:

| Condition | Detail |
|---|---|
| the loop is not running | `LoopMismatch` |
| divider, samples or count below 1, or `pre_trigger` not below `samples` | `BadValue` |
| count above the limit (more than 64 on the wire too) | `BatchTooLarge` |
| refs not unique | `DuplicateRef` |
| a ref that is no bound signal or input of a running instance in that loop (group rules) | `UnknownRef`, `WrongKind`, `LoopMismatch`, `DependencyMissing` |
| the ring exceeds the capacity | `Capacity` |

- A failed allocation answers `NoMemory` and leaves the capture unconfigured.
- Captures in state Armed or Triggered refuse CONFIG and ARM; ARM needs a
  configured capture; TRIGGER needs Armed; READ needs Done. These state refusals
  answer InvalidArgument with detail `WrongState` (46), without disturbing the
  recording.
- CONFIG, ARM and ABORT answer `Busy/StagingBusy` in the unlikely case the
  capture's loop never lets go of the capture between ticks; nothing changed.

### Recording

States: Idle 0, Armed 1, Triggered 2, Done 3.

- While Armed the ring keeps the latest samples. The loop records at the end of
  its tick (after the groups' latch), one sample every `divider` loop
  executions, starting with the first tick after ARM.
- The trigger sample is the first post-trigger sample. After
  `samples - pre_trigger` post-trigger samples the capture is Done and the
  CaptureDone event is sent.
- A trigger is accepted before `pre_trigger` samples exist: the capture then
  holds fewer samples, and STATUS reports the real trigger index.
- ARM in Done re-records into the same ring. ABORT returns any state to Idle,
  keeping the configuration and discarding the recording.
- READ sample 0 is the oldest; at most 512 bytes of values per reply (and within
  the payload limit, else `BufferTooSmall`); a range past the recorded samples is
  `BadValue`.

### STATUS

The reply is 44 + 4 * count bytes: `state u8, flags u8, loop u8, divider u16,
samples u32, pre_trigger u32, trigger (10), recorded u32, trigger_index u32,
period_us u32, trigger_timestamp_us u64, count u8, count * Ref`. An unconfigured
capture has loop 0xFF, divider 1 and no refs.

| Field | Meaning |
|---|---|
| `flags` | configured 1, irregular 2 |
| `recorded` | the valid samples in the ring (0 when Idle) |
| `trigger_index` | 0xFFFFFFFF until triggered; while Triggered the trigger sample's current index among the `recorded` samples, final at Done |
| `period_us` | the loop period at ARM; samples are `period_us × divider` apart |
| `trigger_timestamp_us` | the start time of the trigger sample's tick (0 until triggered): sample i is at `trigger_timestamp_us + (i - trigger_index) × period_us × divider` |

`irregular` means that spacing may not hold: some tick since ARM started more
than 1.5 periods after the previous one (an overrun, a paused loop, a late
wake), the loop's rate changed, or a tick was lost to a concurrent ABORT. It
covers the whole time since ARM, including history no longer in the ring.

## Core events (0xC1)

Core events are reliable frames from the device: `version u8, event u8, body`.
Event ids come from the generated `CoreEvent` enum.

| Event | Sent | Body |
|---|---|---|
| CaptureDone (1) | once per completed capture | `recorded u32, trigger_index u32, flags u8` (the STATUS flags) |
| TestgenDone (2) | once per terminated run | `loop u8, run u32, reason u8` (8 bytes including the event header) |

- **CaptureDone.** CONFIG, ARM and ABORT drop an unsent CaptureDone. A host that
  was not connected learns the result from STATUS.
- **TestgenDone.** Reasons: Completed 1, Stopped 2, Disarmed 3. Each loop retains
  one pending terminal event; START is refused with WrongState until the config
  task has consumed it, so a new run cannot overwrite an unsent result.
  Transport failure is counted as ResponseDropped; STATUS remains authoritative.
  Completion of one loop does not stop others.

## Test generator (family 7)

One generator per running loop. Only running f32 inputs flagged Testgen may be
targeted (the setpoints of the cascade controllers and the servos, and the mock
duty input).

- The generator configuration is volatile.
- START requires Armed and captures the exact arm generation; DISARM, faults and
  the watchdog invalidate it. Re-arming never resumes an old test.
- No generation feeds the watchdog.

| Op | Request body | Accepted response body |
|---|---|---|
| START (1) | `loop u8, Ref, waveform u8, offset f32, amplitude f32, frequency_start f32, frequency_end f32, duration_ms u32, repeat u32` (30 bytes) | `run u32` |
| STOP (2) | `loop u8` | empty |
| STATUS (3) | `loop u8` | 48-byte body below |

### Status and runs

STATUS: `loop u8, state u8, reason u8, run u32, elapsed_ms u32,
repetitions u32, value f32, Ref, waveform u8, offset f32, amplitude f32,
frequency_start f32, frequency_end f32, duration_ms u32, repeat u32`.

- States: Idle 0, Running 1, Done 2. Reason is None 0 until Done.
- Run ids are per-loop u32 counters (wrap modulo 2^32), scoped to the current
  boot; correlate events with loop and run.
- Idle has run/value/progress zero and default configuration.
- Elapsed time and completed repetitions saturate at UINT32_MAX.
- After disarm, STATUS reports Done/Disarmed immediately; the owning loop
  publishes the terminal event when it next runs, which can be later if stalled.

### Waveforms

All values are offset plus amplitude times the following shape. t is device
elapsed time within the current repetition; D is duration_ms/1000.

| Waveform | Shape | Frequencies |
|---|---|---|
| Step 0 | 1 from the first emitted sample through the run | f0=f1=0 |
| Square 1 | +1 for the first half-period and -1 for the second; 50% duty | 0 < f0 < half the loop rate, f1=0 |
| Ramp 2 | t/D over one duration D, starting at zero | f0=f1=0 |
| Sine 3 | sin(2*pi*f0*t), zero phase at start | 0 < f0 < half the loop rate, f1=0 |
| ChirpLinear 4 | sin(2*pi*(f0*t + (f1-f0)*t*t/(2*D))) | both positive and below half the loop rate |
| ChirpLog 5 | sin(2*pi*f0*D*expm1(log(f1/f0)*t/D)/log(f1/f0)); equal frequencies use the ordinary sine limit | both positive and below half the loop rate |

- All parameters must be finite. Duration must be positive; repeat 1 means once,
  0 repeats until STOP/DISARM.
- At a repeat boundary, phase restarts at t=0. At the final duration boundary the
  run ends without emitting an extra endpoint sample: the last emitted value is
  held.
- Missed ticks advance elapsed time, so they do not slow a waveform.
- Clamp each output to descriptor limits (and finite f32 range for an unlimited
  input).

### Refusals

| Request | Answer |
|---|---|
| START while a run is active or its completion is pending | InvalidArgument/WrongState |
| START with an invalid target kind | InvalidArgument/WrongKind |
| START with an unflagged/non-f32 input | InvalidArgument/Unsupported |
| START with a cross-loop/unknown loop | InvalidArgument/LoopMismatch |
| START with invalid parameters | InvalidArgument/BadValue |
| START while disarmed | NotArmed/WrongState |
| START racing a disarm at activation | NotArmed/DisarmRaced |
| Unknown operation | InvalidArgument/Unsupported |

Refusals do not mutate the run. STOP is idempotent. START/STOP apply on the loop
through bounded staging; Busy/Withdrawn guarantees no effect. Once claimed, wait
for a definite result. Fixed lengths are exact.

### On the loop

The loop suppresses command-group writes and input receipts for the active
target, retaining other entries and the frame's watchdog feed. Generation runs
before module ticks, updating the target and its receipt from the actual write
time. This participates in the controller's fresh-input mode contract.

- On STOP/completion, the last emitted value remains until a command received
  strictly after termination. Earlier mailboxes are discarded for that target
  even if consumed later.
- A subsequent run on another target preserves the old target's handoff
  boundary.
- Keepalives never change or refresh setpoints.
- ARM/DISARM reset inputs as usual ([Arming and safety](#arming-and-safety));
  monitor emergency force is unchanged.

A testgen_start capture trigger requests the next due sample when the first
generated value is emitted on that capture's loop. A capture divider may delay
the recorded trigger. Other loops, repeat boundaries and captures armed after the
start do not trigger it. Capture keeps recording after STOP, completion or
DISARM.

## Action (family 8)

RUN (1): `Ref | args[4] u32 | blob_length u16 | blob bytes`.
Accepted response: `out[4] u32 | blob_length u16 | blob bytes`.

- Unused argument slots must be zero.
- Blobs are at most 512 bytes and must follow the descriptor direction.
- The response buffer must accommodate the maximum output before execution;
  small-payload builds can reject blob-output actions with BufferTooSmall.
- Inputs and outputs are preallocated.
- **Loop actions** run after the staged parameter batch at the tick boundary.
  Modules must keep loop actions bounded and avoid allocation, blocking and
  logging.
- **Paused actions** obtain a loop acknowledgement, execute on the config task,
  and release the pause. Paused actions in any real-time loop are refused while
  armed.
- A ready action can be withdrawn on timeout; once claimed the caller waits for
  definite completion.
- A type whose instances run one of several sensor models (`imu.i2c`'s `model`)
  refuses an action of the other model with `InvalidArgument/WrongModel` (detail
  75) before touching the bus (imu_i2c/D-33).

## Status (MSG_TYPE 0x80)

```text
version u8 | epoch u8 | counter u16 | monotonic_timestamp_us u64 |
arm_state u8 | flags u8 | active_error_count u8 | cpu_load[2] u8 |
loop_count u8 | loop_count * (loop_id u8, overruns u32) | last_disarm_reason u8
```

(19 + 5 * loop_count bytes, at most 59.)

| Field | Meaning |
|---|---|
| `epoch` | 0 |
| `counter` | Wraps at 65536. |
| `arm_state` | Disarmed 0, Armed 1, Fault 2 |
| `flags` bits 0–5 | fault_latched 1, blocks_arm_active 2, pending_reboot 4, nvs_dirty 8, testgen_running 16 (any loop effectively generating), safe_mode 32 |
| `flags` bits 6..7 | the capture state (Idle 0, Armed 1, Triggered 2, Done 3) |
| `active_error_count` | Active errors, from instance-aware diag state. |
| `cpu_load` | Per-core utilization from idle runtime deltas (0..100 percent); 0xFF when unavailable. |
| `loop_count` | Only running loops are included; safe mode has loop_count zero. Loop IDs may have gaps. |
| `last_disarm_reason` | Boot 0, Explicit 1, Watchdog 2, Fault 3, LoopStalled 4, Shutdown 5 |

- `cpu_load` is 0xFF until the first interval, or when measurement is disabled or
  the S3's runtime clock is not ESP timer. The single-core H723 measures core 0
  from the idle task's run-time counter on TIM5 microseconds and reports core 1
  as 0xFF. On the S3 CORE_STATUS_CPU_LOAD defaults on and selects runtime
  statistics; reads take constant work without stack scans.
- `system.status.rate_hz` defaults to 10 (1..100).
- UART streams use latest-wins slots; skips are reported by
  uart_comm.StreamSkipped.

## Built-in loop and factory layout

Type 0x05 is registered by the core. Its [items](types/loop.md) are discovered
normally. It uses ADD_INSTANCE, REMOVE_INSTANCE, params, SAVE and reboot;
removal is Refused with Referenced while another layout entry runs in it.

- `rate_hz` is live, locked while armed, and applies on the config task with
  rollback on timer failure. The other settings require reboot.
- A running real-time loop refuses paused actions while armed and subscribes to
  the Task WDT. A stall of any loop disarms.
- Loop task startup failure leaves that loop Failed and dependent modules
  DependencyMissing; unrelated loops and the config link stay available.
- `limits.loops` bounds loop instances separately from `limits.instances`, which
  bounds module instances.

**Placement.** `core` is a discovered enum: `core_0` (0), `core_1` (1), `any`
(2). New loop instances default to `any`. This is the configured placement
policy, not the current CPU: Any core starts the task without affinity and lets
FreeRTOS choose initial placement.

- On ESP32-S3, ESP-IDF pins a task when it uses the hardware FPU; the ordinary
  loop tick computes floating-point `dt_s`, so it normally pins early.
- Automatic placement does not promise load balancing or continued migration, and
  the selected core can change after reboot.
- SET stages a selection; SAVE and reboot apply it. DISCARD clears pending edits;
  REVERT restores live params only.
- A saved record missing this param uses the descriptor default, as other missing
  params do.
- A single-core board rejects `core_1` as `InvalidArgument/LoopCoreUnavailable`
  (detail 62). Its factory control loop uses `core_0`.

**Factory layout.** A blank store, factory reset or incompatible old layout
creates the board's `default_layout` (multi_controller/D-89; the board pages show
it). Every main board has two loops, both with 4096-byte stacks:

| Loop | Id | Rate | Class | Priority | Core |
|---|---|---|---|---|---|
| control | 0 | 1000 Hz | real-time | 20 | S3: 1, WeAct: 0 |
| sensor | 1 | 100 Hz | non-real-time | 10 | 0 |

A core limited to fewer loops creates the first ones and the modules in them. A
valid saved layout can contain zero loops.

**Stored formats.** The layout blob format is 3; LP format 2 loads with an empty
name. Instance blobs have format 1. A layout of any other format is discarded in
favor of the factory layout, without migrating its modules.

## Arming and safety

ARM (system op 2), DISARM (3), ACK_FAULT (4) have empty bodies and empty
successful responses. States in status are Disarmed 0, Armed 1, Fault 2.

### ARM

ARM requires all of:

- a running, valid layout with no failed instances;
- no pending reboot, no link trial, no safe mode;
- no OTA transaction and no unconfirmed OTA image ([OTA](ota.md#safety-recovery-and-host-behavior));
- no active [aux update](aux-update.md);
- no active `blocks_arm`/`disarms` code, no fault latch;
- at least one currently configured command group. An empty group counts.

Repeated ARM while already Armed succeeds without extending watchdog grace.

| Refusal | Answer |
|---|---|
| fault latched | Fault/FaultLatched (38) |
| an active blocking code | Fault/BlocksArm (39) |
| the core is not running | Busy/NotAtBoot (31) |
| invalid layout | Fault/LayoutInvalid (40) |
| a failed instance | Fault/StartFailed (32) |
| safe mode | Fault/SafeMode (29) |
| pending reboot | Fault/RebootPending (45) |
| no command group | InvalidArgument/NoCommandGroup (41) |
| a disarm since ARM was received, its connection closed, or a stop that does not finish in time | Busy/DisarmRaced (42) |
| a link trial | Busy/LinkTrialActive (59) |
| an OTA transaction, or an unconfirmed image | Busy/OtaActive (47), Busy/OtaPendingConfirm (48) |
| an active aux update | Busy/AuxUpdateActive (76) |

An ARM that meets the monitor's [stop gate](#monitor-and-watchdog) is not refused
for it: the core waits, about 200 ms at most, and then makes every check again.
Busy/DisarmRaced then means one of the three causes in the table, most often a
disarm that came after the ARM. A client never repeats that ARM by itself, since it
could arm the device after another client's DISARM.

A monitor that cannot start fails Core startup with Fault/MonitorUnavailable
(44).

### ACK_FAULT and DISARM

ACK_FAULT is refused Armed/LockedWhileArmed while armed, or Fault/FaultActive
(43) while a disarming condition remains active. Recovery alone never clears the
fault latch. DISARM never acknowledges a fault. ACK_FAULT waits for the monitor's
stop gate as ARM does. A disarm or a new fault while the core handles it refuses it
with Busy/DisarmRaced, so it never clears a fault that latched meanwhile.

**Fast DISARM** uses MSG_TYPE 0x03 with exactly the same four-byte core header:
`version=15 | seq | family=1 | op=3`, with no body. Its response is the normal
six-byte core response on 0x41. Both this form and system DISARM on 0x01 are
handled directly on link RX, bypassing the config queue. Malformed requests apply
nothing. A lost response never undoes the stop.

### Arm transitions

- Every disarm cancels an earlier ARM that has yet to commit, including one
  waiting in the config queue. This applies even if the device was already
  disarmed. An ARM received afterward goes through the normal arming checks.
- ACK_FAULT does not count as a disarm. An ARM queued immediately after
  ACK_FAULT can succeed once the acknowledgement clears the fault.
- At the next tick each loop resets its bound inputs and calls
  `onArmTransition(false)`; on ARM it also calls `onArmTransition(true)`. An
  intervening disarm is preserved when disarm/re-arm both occur between loop
  ticks.
- Command values must have arrived strictly after the ARM instant; a prefix-only
  keepalive updates receipt time without reviving older values.

### Monitor and watchdog

The 10 ms monitor runs independently on the platform's timer task (`esp_timer` on
the S3, `timer_service` on the H723), not on a loop.

- **Loop stall.** All running loops, including non-real-time loops and sparse loop
  ids, are monitored. No heartbeat advance for more than three periods plus 5 ms
  raises `core.LoopStalled` for that loop, disarms and latches Fault. Heartbeat
  recovery clears the active condition even while disarmed, after which ACK_FAULT
  is possible. Paused loops continue their heartbeat; real-time paused actions are
  refused armed.
- **Command watchdog.** `system.watchdog_ms` (item 4, u16, persisted, locked
  armed) defaults to 200 ms and clamps to 20..1000. Any valid command-group frame
  received after ARM feeds the watchdog. Until the first such frame, ARM grants
  one watchdog interval. An unavailable nonblocking receipt snapshot defers the
  check. Expiry raises and clears `core.WatchdogTimeout`, disarms without Fault
  and permits re-arm. Rejected frames never feed it.
- **Emergency stop.** On a detected stall or timeout the monitor calls
  `emergencyStop()` on every type with the
  [`emergency_stop` flag](definitions.md#type): every actuator and
  `controller.aux_cascade_pid`. It repeats the force while disarmed, without
  depending on a loop transition. A stop gate prevents a concurrent ARM commit
  during those calls; ARM and ACK_FAULT wait for it to open.
- **Task WDT.** Real-time loop tasks also feed the panic-reset Task WDT after each
  completed tick, providing a backstop when the monitor's timer task itself cannot
  run.

### Loss of a USB link

On USB CDC (the H723) a lost connection disarms at once (multi_controller/D-36,
multi_controller/D-114).

- Bus reset, suspend, unplug, unmount and a USB event-queue overflow first close
  the connection, then disarm with reason Watchdog, from the USB interrupt if need
  be. No fault is latched and re-arm is allowed on the next connection.
- Every command frame carries its connection: a frame from a closed connection
  runs nothing and gets no reply, ARM, CLEAR, ACK_FAULT and every mutation
  included.
- ARM and ACK_FAULT check that their connection is open between taking the safety
  ticket and committing. SET and group CLEAR recheck their connection when the
  config task or the owning loop accepts the update. A mutation accepted before
  loss may finish.
- One `core.UsbLinkLost` record follows each loss that disarmed an armed core;
  other losses report nothing.

## Motor controller commands

`controller.cascade_pid` (type 0x20) is discovered through the ordinary module
and item descriptors; it has no wire encoding of its own. Position control
cascades position PID to a velocity target to velocity PID to duty. The live
`mode`, tuning and limits, signals and command inputs are in its
[type table](types/controller.cascade_pid.md). References use ordinary structural
same-loop wiring.

- **Mode change.** An armed mode change holds the previous duty for the transition
  tick, within current limits, and starts the new mode from measured feedback. The
  controller then requires an active-input value frame received strictly after
  mode application. Equal timestamps, preexisting inputs and keepalives cannot
  release `waiting_for_command`. A new frame during the transition tick takes
  effect on the next tick. Rewriting an unchanged mode does not reset this
  boundary. The watchdog remains active while waiting; keepalives still feed it.
- **Ownership.** Only one controller can claim an actuator. Duplicate ownership
  fails startup and blocks ARM using the existing failed-instance rule. A claimed
  mock ignores its standalone duty input and refuses its `drive` action with
  Busy/AlreadyBound.
- **Arm transitions.** ARM/DISARM reset controller state and receipts, holding zero
  duty/velocity or measured position; they preserve encoder position and source
  storage.

See [mod_motor](../../firmware/components/mod_motor/README.md) for
implementation contracts.

## IMU modules

The [IMU contract](imu.md) uses ordinary descriptors, subscription groups, paused
actions and persistent parameters. It has no wire encoding of its own.
