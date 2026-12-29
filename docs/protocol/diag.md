# Diagnostic protocol, wire version 4

Queries are MSG_TYPE 0x23, responses 0x63, events 0xC0. All multi-byte fields
are little-endian. Timestamps are monotonic microseconds from boot; events
and info have reserved flags 0. Host time synchronization does not affect diag.

## Events

Event prefix: `version u8 | sequence u16 | kind u8 | flags u8`.

| Kind | Body |
|---|---|
| Record 1 | timestamp u64, severity u8, source u8, instance u8, code u16, error_category u8, raw_error i32, arg0 u32, arg1 u32 (26 bytes) |
| CounterDelta 2 | timestamp u64, count u8, entries: source u8, instance u8, code u16, delta u32, total u32 |
| Cleared 3 | timestamp u64, source u8, instance u8, code u16 |
| Boot 4 | timestamp u64, reset_reason u8, instances_ok u8, instances_failed u8, safe_mode u8 |

- Instance 0xFF means no instance.
- Source/code definitions are in [diag-codes.md](diag-codes.md); module source
  IDs match module type IDs. A removed manager's source id stays reserved and
  its codes are retired (for example motor_manager 0x10); never reuse them.
- The two args have their documented per-code meanings. A module's InitFailed
  has the stage in arg0, the instance in its own field, and arg1 as its code
  documents (mostly unused).

### Reset reasons

`reset_reason` is a portable list in ESP-IDF's `esp_reset_reason_t` numbering.
The S3 reports `esp_reset_reason()`. The H723 maps its `RCC_RSR` flags
(multi_controller/D-115). vdev reports 0, or 4 after a simulated crash reset (simulation/D-79).

| Value | Reason | H723 |
|---|---|---|
| 0 | unknown | |
| 1 | power-on | `PORRSTF` without a later cause |
| 2 | external pin | NRST: `PINRSTF` alone |
| 3 | software | `SFTRSTF` without a crash record |
| 4 | panic | a fault record from this reset |
| 5 | interrupt watchdog | |
| 6 | task watchdog | `IWDG1RSTF` with the supervisor's named record |
| 7 | other watchdog | `IWDG1RSTF` or `WWDG1RSTF` otherwise |
| 8 | deep sleep | |
| 9 | brownout | `BORRSTF` without `PORRSTF` |
| 10 | SDIO | |

### Error categories

Categories are ok (0), fail (1), no_mem (2), invalid_arg (3),
invalid_state (4), timeout (5), busy (6), not_found (7), not_supported (8)
and io (9). The raw code retains the platform value, including unknown
codes classified as fail. On the S3 the raw code is the ESP-IDF error.

## Queries

Query: `version u8 | seq u8 | op u8 | body`.
Response: `version u8 | seq u8 | op u8 | result u8 | body`.
Results: Ok 0, InvalidArgument 1, NotSupported 2. An unparsed op is 0xFF.

- **GetInfo (1)**, empty request: flags u8, uptime_us u64, reset_reason u8,
  instances_ok u8, instances_failed u8, safe_mode u8, records_dropped u32,
  events_tx_dropped u32, version_length u8, firmware version bytes (max 32).
  Identity and descriptors belong to core system.GET_INFO.
- **GetEntries (2)**, start slot u8: total u8, next u8, count u8, entries:
  source u8, instance u8, code u16, state u8, count u32. Next 0xFF means done.
  State bits: occurred 1, active 2. Empty slots are skipped.
- **Clear (3)**, what u8: bit 1 clears occurred, bit 2 zeros counts. A query
  whose connection closed before CLEAR takes effect is discarded. Active
  conditions remain active and instance slot identities remain stable.

## Slots and delivery

- There are 254 fixed slots. Non-instance slots retain their generated indexes;
  instance identities claim remaining slots atomically, without allocation or
  blocking. Slots persist until reboot. Exhaustion is counted as RecordDropped.
- Records and clear events retry while the TX pool is full; queries can be
  lost and are counted.
- Code metadata is served by describe.GET_CODES and is covered by the descriptor
  hash.

## Code kinds

Core GET_CODES serves each code's kind: Record (0), Counter (1) or Latched (2).

Latched codes have an active bit and no args. DIAG_RAISE and recovery update
atomics and dirty bits; the reporter sends ordinary Record/Cleared events with
zero args and its observation time. Repeated occurrences may coalesce, retaining
both raise and clear when they happen before a scan. Counts and current state
remain queryable.

## The arm interlock

- Every occurrence of a `disarms` code synchronously notifies the arm
  interlock, independently of event queue or TX availability. It latches Fault
  except for WatchdogTimeout.
- Active `blocks_arm` or `disarms` conditions refuse ARM; active disarming
  conditions also refuse ACK_FAULT.
- Clear queries never clear active conditions or acknowledge Fault.
- If report slots are exhausted, fixed overflow bitmaps still track each safety
  code/instance until its condition clears. Reporting loss never drops the
  arm/ACK interlock, and recovery does not require a reboot.
