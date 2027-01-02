# OTA (core v15, family 0x09)

OTA uses ordinary core requests/replies, with the core version/sequence/family/
op header and result/detail. Integers are little-endian. There is no separate
OTA protocol version. Time uses v1 and diagnostics use v4. No image is signed or
encrypted: SHA-256 checks integrity, not authenticity.

## Operations

| Op | Request body | Successful reply body |
|---|---|---|
| BEGIN 1 | size u32, SHA-256 32 bytes | next_offset u32 |
| WRITE 2 | offset u32, length u16, bytes[length] | next_offset u32 |
| FINISH 3 | empty | empty |
| ABORT 4 | empty | empty |
| CONFIRM 5 | empty | empty |
| STATUS 6 | empty | 89 bytes, below |

- **Lengths.** Exact lengths are required. WRITE length is 1..512; size is
  1..slot capacity. An overrun is rejected, never clamped. Response space is
  checked before any side effect.
- **Slot capacity** is 0x1F0000 on the 4 MB S3 table and 917,504 bytes on the
  H723. An S3 board still on the older 16 MB table reports 4 MiB
  ([partition table](#partition-table-and-simulator)).
- **Arm state.** All mutations require disarmed, even ABORT/CONFIRM. STATUS is
  read-only and works armed and in safe mode.
- **Aux updates.** BEGIN is Busy/AuxUpdateActive (76) while an
  [aux update](aux-update.md) is active.
- **Safe mode.** OTA needs no loop or working module and can repair firmware
  while the core is in safe mode.

### Error bodies

| Result/detail | Body |
|---|---|
| InvalidArgument/OtaOffset (detail 49) | next_offset u32 |
| Fault/OtaBackend (detail 52) | `error_category u8 \| backend_error i32 \| stage u8` |
| Any other rejected command | empty |

Offsets are separate from sequence IDs; retried requests use fresh ordinary
correlation IDs and identical chunk data.

### Devices without an update slot

A device without an update slot reports STATUS Idle with slot capacity 0, no
pending confirmation and equal running and boot slots: OTA is unsupported
(multi_controller/D-121). The H723 reports this when its external NOR does not
answer.

- BEGIN then returns InvalidArgument/Unsupported (1/9) after the disarmed check
  and never enters Error, so ARM stays available.
- ABORT and CONFIRM succeed without effect.
- The SDK refuses an upload to such a device before BEGIN, and rejects capacity
  0 in any other state as malformed.

### BEGIN

BEGIN starts the inactive slot (IDF sequential erasure on the S3, the NOR
staging slot on the H723). The SHA is over every byte of the application .bin,
including its appended checksum/hash.

- Repeating BEGIN with the identical size/hash in Receiving returns the
  existing offset without erasing data; a different active transfer returns
  Busy/OtaActive.
- BEGIN refuses pending confirmation and active capture/testgen, a
  [link trial](core.md#link-settings-and-trial) (Busy/LinkTrialActive) and a
  staged or saved link change (Busy/RebootPending).
- No uploaded bytes or handles survive a reset; begin again after reconnect.

### WRITE

WRITE at next_offset appends bytes and advances progress only after success.

- A duplicate wholly below next_offset is acknowledged only if its bytes match
  flash. It neither writes nor hashes them again.
- A gap, different duplicate, partial overlap or write beyond the declared size
  returns InvalidArgument/OtaOffset with next_offset u32 as the error body.

### FINISH

FINISH needs all declared bytes, the expected complete-file SHA, and a valid app
descriptor matching the running MCU and board ID. It prepares the candidate and
leaves boot selection untouched. It does not reboot.

- Incomplete data returns WrongState.
- A hash mismatch returns OtaHash and remains Receiving until ABORT.
- A missing, invalid or wrong-target descriptor returns OtaImage and remains
  Receiving until ABORT.
- The S3 also runs ESP-IDF image validation; the H723 reads the staged bytes
  back from NOR and checks their SHA-256 and descriptor again. Backend/IDF image
  failures enter Error with a diagnostic.
- Repeating FINISH in Ready succeeds without another write.

### ABORT

ABORT releases an upload or a prepared Ready image without writing boot
metadata.

- Idle ABORT is idempotent.
- On an unconfirmed running candidate ABORT returns Busy/OtaPendingConfirm;
  reset to roll back, or deliberately CONFIRM.
- If a commit has already selected another slot, ABORT returns Busy/OtaCommitted
  (detail 53); reset rather than attempting to undo the selection.

### Commit and reboot

Use SYSTEM REBOOT after FINISH. After its reply drains, the config caller
selects the prepared candidate and immediately restarts, without another
configuration command.

- A failed drain leaves Ready unchanged; a failed selection enters Error,
  retains the ARM gate and cancels the restart.
- The reply means acceptance, not proof of commit or reboot. Query STATUS after
  an uncertain outcome; never automatically repeat REBOOT.
- Other reset paths, including EXIT_SAFE_MODE, do not commit a prepared image; a
  physical reset before commit keeps the confirmed baseline.

### CONFIRM

The new app boots pending confirmation.

1. The host reconnects and checks GET_INFO/core v15, the running slot, and the
   MCU, board ID, `hwcaps` hash and full ELF hash against its uploaded app
   descriptor.
2. The host compares the device with how it was before the upload. If something
   was [lost in the update](#what-holds-back-the-confirm), automatic confirmation holds back and requires
   an explicit user CONFIRM (or a reset to roll back).
3. Otherwise the host sends CONFIRM.

- Firmware never confirms itself at startup. The next reset without
  confirmation rolls back; there is no confirmation timeout.
- CONFIRM is idempotent on an already confirmed image.
- Do not repeat REBOOT merely because its reply was lost: a second reset of an
  unconfirmed candidate is itself a rollback request.

#### What holds back the confirm

The old image still has what was lost, so the user decides (distribution/D-42):

| Reason | Sign in the new image | CLI name |
|---|---|---|
| An invalid layout | GET_INFO's `layout_invalid` is set and was clear before | `layout_invalid` |
| A lost configuration | It reports `core.ConfigLoadFailed`, or `config_loaded_from_nvs` went from set to clear | `config_lost` |
| A failed module | An instance that ran before is in the state failed | `module_failed` |

- `config_loaded_from_nvs` alone isn't enough: the firmware sets it at boot, so it is clear before and after an update
  that follows a first SAVE without a restart.
- `ConfigLoadFailed` counts even if the old image had reported it too, because a configuration can have been saved since
  (distribution/D-48). A layout that was invalid, or a module that had failed, before the upload holds nothing back.
- [An older device](#devices-of-older-core-versions) doesn't tell which instances run. There a failed instance counts when
  fewer run than before (distribution/D-47).
- **Not noticed:** the device keeps two saved generations and loads the older one without a report when it can't read the newer. An update to
  firmware that reads only the older one is confirmed, and runs the settings before the last SAVE. No firmware so far writes
  another layout format. The PR that raises the format has to close this.

## H723 slots

The H723 runs its app from internal flash (sectors 1–7, 917,504 bytes) and
has no second internal slot. Its two logical slots are a generation bit in
the boot-state journal on the external NOR (multi_controller/D-140).

1. BEGIN and WRITE fill the NOR `staging` slot, erasing 4 KiB sectors as writes
   advance.
2. The commit appends an install request to the journal; STATUS then reports the
   other logical slot as boot_slot.
3. At the next reset the loader backs the running app up to the NOR `previous`
   slot, programs the staged image, flips the generation bit and starts it once,
   pending confirmation (multi_controller/D-141).
4. CONFIRM journals it as confirmed. A reset without CONFIRM makes the loader
   restore the `previous` copy and flip the bit back, so the old slot number and
   ELF hash return and the host sees a rollback.

Every step is journalled per 128 KB flash sector, so a power cut during the
backup, the programming or a rollback finishes at the next boot
(multi_controller/D-144, multi_controller/D-145). A loader that cannot read the
NOR still launches a valid internal app; recovery from an erased or damaged app
is ROM DFU.

## STATUS

The successful body is exactly:

```
state u8 | running_slot u8 | boot_slot u8 | pending_confirm u8
size u32 | next_offset u32 | slot_capacity u32
chunk_bytes u16 | window u8 | error_category u8 | backend_error i32 | stage u8
expected_file_sha256[32] | running_elf_sha256[32]
```

- **Slots** are 0/1, pending_confirm is 0/1.
- **chunk_bytes** is min(512, max_payload-10), accounting for the request
  header, offset and length.
- **window** is 1..4, bounded by the config queue depth.

| State | Meaning |
|---|---|
| Idle 0 | Zero size/offset/digest; pending confirmation is an independent boot flag |
| Receiving 1 | A transfer is active |
| Ready 2 | Keeps the completed transfer's size/hash/progress until reboot or ABORT |
| Error 3 | Retains the portable error category, raw backend error and stage |

- A service reconstructed with a different selected boot slot reports Ready even
  when upload metadata is unavailable; if boot_slot differs from running_slot,
  ABORT refuses it as already committed.
- STATUS remains successful in Error so the host can see the failure; boot
  fields after an info failure are the last known values and must not be trusted
  to confirm an image.

Stages: None 0, Info 1, Begin 2, Write 3, Read 4, Finish 5, Select 6,
Abort 7, Confirm 8. Non-error state has error/stage zero. Categories match
[diagnostics](diag.md). `core.OtaFailed` (0x0107) reports the same stage in arg0
and offset in arg1.

The raw backend error is an ESP-IDF `esp_err_t` on S3 and -1 natively. On the
H723:

| Value | Meaning |
|---|---|
| -2001 | NOR unavailable |
| -2002 | NOR or journal I/O |
| -2003 | Wrong journal state |
| -2004 | Size |
| -2005 | Image |

## App descriptor

The first 4,096 bytes contain exactly one complete 104-byte DriveLink descriptor.
The decoder finds it by its eight-byte magic `44 4C 41 50 50 00 0D 0A`, followed by:

```text
format u8 (2) | mcu_kind u8 | board_id u16 | hwcaps_hash u32
firmware_version[32] (NUL-terminated) | build_id[8] | elf_sha256[32] | image[16]
```

`image` is the image name, NUL-padded: 1–16 printable ASCII bytes without
spaces, then zeros (`esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip`, `stm32h723`).
The ESP-IDF build takes it from `CONFIG_DRIVELINK_IMAGE_NAME`, which each S3
image's sdkconfig fragment sets; the H723 build has one fixed name. An aux image's
name says its bus ([aux update](aux-update.md#begin)). The ESP32-S3 aux has one only so that its
file shows the board and bus (`s3aux_spi`, `s3aux_i2c`, `s3aux_i2c_100khz`): nothing installs
it over a link, and a main refuses it for its board ID.

There is no fallback between descriptor formats. A device running format 1
firmware (an 88-byte descriptor) refuses a format 2 file, and a format 2 host
refuses a format 1 file, so such a board moves to format 2 firmware by one USB
flash; OTA works from then on.

The MCU and board use values from the `hwcaps` registry. The build ID is the
first eight bytes of the ELF SHA-256. GET_INFO renders it as 16 hex characters.
The file SHA, ELF SHA and ESP image digest represent three different byte ranges.

- The SDK checks the descriptor and live device identity before upload, and uses
  the advertised slot capacity. A change to the capability table is allowed when
  MCU and board ID match.
- When the file's image name differs from the one GET_INFO reports, the SDK
  passes a warning to the caller and still uploads: an image that does not suit
  the board fails at boot and rolls back. The CLI prints it and adds
  `image_warning` to its JSON; the GUI shows it in the update dialog.

On S3 the build stamps the descriptor immediately
after `esp_app_desc_t`, and the ESP and DriveLink fields share the ELF SHA-256.
ESP-IDF remains the authoritative S3 chip and revision validator.

## Safety, recovery and host behavior

### The ARM gate

- ARM returns Busy/OtaActive (47) during Receiving, Ready, Error or uncertain
  boot selection, and Busy/OtaPendingConfirm (48) for an unconfirmed running
  image. The blocks-arm status indication includes the OTA gate.
- No timeout clears it. Backend failure retains the gate until successful
  ABORT/CONFIRM or reset.
- SAVE, REVERT, FACTORY_RESET, layout and PARAM SET mutations are refused
  Busy/OtaActive during a transaction, as are new capture ARM and testgen START.
- Read-only requests, fast DISARM and explicit REBOOT remain usable.

### Upload and retries

- The SDK pipelines at most the advertised window. Every WRITE reply correlates
  type/sequence/family/op.
- Retry only identical chunks, with bounded attempts; queue Busy/StagingBusy is
  a no-effect rejection.
- After a missing reply, or a malformed BEGIN or FINISH one, STATUS must describe
  the same transfer, with progress inside the sent prefix. A device reset or
  changed identity ends recovery, and so does a malformed WRITE reply.
- Timed-out IDs are retired until reconnect; exhausted IDs require reconnect,
  never unsafe reuse.

### Host workflow

- Normal CLI upload finishes, reboots, reconnects and confirms only the matching
  build. `--upload-only` stops in Ready; `--no-confirm` leaves the booted
  candidate pending for a deliberate rollback check.
- The host waits 30 s for the device after an update's REBOOT, and 90 s for an
  H723, whose loader first backs up the old app and programs the new one. That took
  35 s with a new app near the slot capacity and a small old one; with two apps near
  the capacity it is estimated at 50 s. An agent that answers `Busy/DeviceOffline`
  meanwhile is asked again.
- A failure or cancellation before reboot sends ABORT only when STATUS shows the
  same size and SHA-256. Another client's upload is left alone, and so is
  everything when STATUS can't be read; a staged upload blocks ARM until ABORT.
- Cancellation after reboot leaves the candidate unconfirmed. An uncertain
  cleanup reports recovery commands. It never confirms as an error-cleanup step.
- An observed Boot invalidating a request sets the host-only
  `Error::boot_changed` marker. If it interrupts REBOOT acceptance, the outcome
  is uncertain; if it interrupts readiness GET_INFO/STATUS, those reads may
  restart. The CLI then verifies the full image identity and slots before
  confirmation. It never repeats REBOOT, and other protocol/identity errors
  remain fatal.
- A new image whose core version the host can't speak refuses it after the reboot. The
  update ends at once: the image runs unconfirmed until a CLI of its version sends
  CONFIRM, and a reset rolls it back.

The library holds this workflow (`drivelink/ota.hpp`): the CLI runs it through
`otaUpdate`, and the GUI runs the same steps on its connection. The GUI sends
CONFIRM automatically only after the identity check of the image it uploaded
("Install without confirming" skips it); an unconfirmed build it did not
install is confirmed only by the user, and a roll back is one explicit REBOOT.

## Devices of older core versions

A host updates a device of an older core version in **update mode** (distribution/D-1, distribution/D-43). It sends
GET_INFO, the OTA family, DISARM, REBOOT and, where the version has it, REBOOT_TO_LOADER, in the device's version.
Everything else is refused before it is sent, ARM first of all. The device itself still refuses every other version.

1. GET_INFO or DISARM in the host's version is refused, and the refusal names the device's version
   ([core](core.md#messages)). The device applied nothing, so the host sends the request again in that version.
2. The upload runs as usual. After the REBOOT the new image speaks its own version, and after a rollback the
   device speaks the older one again, so the host settles the version anew.

What differs from the current messages, with the releases that speak each version:

| Core | Diag | Releases | Differences |
|---|---|---|---|
| v12 | v3 | v0.2.0 to v0.3.2, all for the ESP32-S3 main | GET_INFO has a device ID of 6 bytes without its length and ends after `link_trial_ms`, so the host supplies MCU and board. STATUS has no `error_category` (88 bytes). An OtaBackend refusal has no body. FINISH doesn't check the DriveLink descriptor. No REBOOT_TO_LOADER |

- v13 and v14 were never released, and v10 (v0.1.x) isn't supported: flash those boards by cable (distribution/D-40).
- The configuration can't be read in update mode, so there is no backup. What v0.2.0 to v0.3.2 saved is kept by the update,
  but two kinds of module need something that those releases didn't have. ARM is refused until they have it, the confirm is
  held back, and the CLI says so before the upload:
  - **Motors, encoders and servos** need their hardware unit (`unit`), because the firmware never picks one
    (multi_controller/D-87). Until then the layout is invalid. Pins, gains and limits stay.
  - **A BNO055** has its pins in the IMU and needs a `bus.i2c`. Until then it fails. Its calibration stays.
- The table is `host/libdrivelink/src/core_version.cpp`. `protocol/CLAUDE.md` says what a raised version adds.

## Partition table and simulator

`firmware/targets/esp32s3/partitions.csv` is the 4 MB table every ESP32-S3 image
uses. The flash setting is 4 MB; flash beyond it stays unused. Rollback is
enabled; there is no factory slot.

| Partition | Offset | Size |
|---|---|---|
| NVS | 0x9000 | 0x6000 |
| otadata | 0xF000 | 0x2000 |
| phy_init | 0x11000 | 0x1000 |
| ota_0 | 0x20000 | 0x1F0000 |
| ota_1 | 0x210000 | 0x1F0000 |

- OTA never rewrites the partition table. A board flashed with the older 16 MB
  table (two 4 MiB slots at 0x20000 and 0x420000) keeps it through OTA and
  reports its own slot capacity; a USB flash moves it to the 4 MB table. A
  4 MB-configured app also boots and is confirmed from that table's `ota_1` at
  0x420000, with NVS preserved.
- `bench_fw.py normal` (or flashing the parts) keeps NVS; writing the merged
  image at 0x0 erases it, because the merged image fills the gaps with 0xFF.
- A board without this table needs UART flashing of bootloader/table/app/initial
  otadata without erasing NVS. The first baseline must be verified VALID before
  testing OTA.

Vdev persists simulated slot identities and checked boot metadata in its state
directory. It runs the real core OTA service but keeps executing the same native
program when a simulated candidate boots. GET_INFO keeps the `-vdev` version
suffix so hardware-only preflights still recognize the simulator. It cannot
prove ESP image execution, eFuse compatibility, cache/flash timing, or physical
power-loss behavior.
