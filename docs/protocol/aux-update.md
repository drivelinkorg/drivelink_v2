# Aux updates (core v15, family 0x0A)

The host updates an aux controller's firmware through the main controller. The
main stages nothing: it streams the image to the aux's bootloader over the
[aux link](aux-link.md#updates), from the loop of the aux's `link.aux` node.
The aux has one image, so there is no slot, CONFIRM or rollback, and the main
doesn't reboot. An aux whose bootloader is gone is [recovered](#recovery)
through the STM32 ROM bootloader with the same operations.

Requests and replies use the core header and result/detail
([core](core.md#messages)). Integers are little-endian. No image is signed:
SHA-256 checks integrity, not authenticity.

## Operations

| Op | Request body | Successful reply body |
|---|---|---|
| BEGIN 1 | node type u8, node instance u8, size u32, SHA-256 [32], MCU u8, board ID u16, image name [16] | empty |
| WRITE 2 | offset u32, length u16, bytes[length] | next_offset u32, free u16 |
| FINISH 3 | empty | empty |
| ABORT 4 | empty | empty |
| STATUS 5 | empty | 60 bytes, [below](#status) |
| RECOVER 6 | as BEGIN | empty |

- **Lengths** are exact. A WRITE carries 1 to `chunk` bytes, at most 512.
- **Arm state.** Every op but STATUS requires disarmed. An active update
  refuses ARM with Busy/AuxUpdateActive, from BEGIN on; when it ends,
  `link.aux`'s own codes block ARM until the aux is cyclic again.
- **One at a time.** One update runs per device. An update and an
  [OTA](ota.md) transaction refuse each other.
- **Target.** The MCU, board ID and image name come from the image's
  [app descriptor](ota.md#app-descriptor); the SHA-256 is over the whole file.

### BEGIN

BEGIN is accepted at once. The host then polls STATUS until Receiving and
sends from its `next_offset`, which is not 0 when the aux goes on with an
earlier update of the same image.

Repeating the active BEGIN succeeds without effect; another one is refused.

| Refusal | Answer |
|---|---|
| armed | Armed/LockedWhileArmed |
| no such instance | NotFound/UnknownRef |
| the instance failed to start, or safe mode | Fault/StartFailed, Fault/SafeMode |
| the instance has no aux | InvalidArgument/Unsupported |
| an OTA transaction | Busy/OtaActive (47) |
| another update is active | Busy/AuxUpdateActive (76) |
| the core is not running | Busy/NotAtBoot (31) |
| the image is for another bus or bus clock than the node's | InvalidArgument/AuxUpdateImage (79) |

The image name says the link it is built for: `…_spi`, `…_i2c` (400 kHz) or
`…_i2c_100khz`. Any other name is refused (aux_controller/D-38). The MCU and
board are compared once the aux answers, still before anything is erased; a
mismatch ends the update in Error Board.

### WRITE

The main takes the bytes in order into a 2 KB buffer.

- `free` in the reply is what the buffer can take now. The host stops there
  and asks STATUS until there is room.
- A range that ends at or below `next_offset` was sent before: accepted without a
  comparison, since the SHA-256 covers what was taken.
- Any other offset, or bytes past the size, is InvalidArgument/AuxUpdateOffset
  (77); more than `free` is Busy/AuxUpdateFull (78). Both carry WRITE's reply
  body, and nothing was taken.
- Outside Receiving it is InvalidArgument/WrongState.

### FINISH

FINISH needs every byte accepted (otherwise InvalidArgument/WrongState). The
main sends the rest, has the aux check its flash against the SHA-256, starts the
new app and waits for its HELLO: only then is the state Done. Repeating FINISH
is accepted.

### ABORT

- **Before anything was erased**, the aux starts its app again.
- **After that** its image is gone: it stays in its bootloader
  (`AuxInBootloader`, which blocks ARM) until an update completes. BEGIN with
  the same image goes on where it stopped.
- **In Starting** the new app is already told to start, and does: ABORT only
  ends the wait for its answer.

STATUS stays active until the loop has let go, then reads Idle. ABORT of an
update that already ended clears its STATUS.

### STATUS

| Field | Meaning |
|---|---|
| `state u8` | the states below |
| `error u8` | why the state is Error, else 0 |
| `node type u8, node instance u8` | BEGIN's node |
| `size u32` | BEGIN's size |
| `next_offset u32` | image bytes taken from the host: where the next WRITE goes |
| `programmed u32` | image bytes the aux acknowledged |
| `free u16` | room in the buffer; 0 outside Receiving |
| `chunk u16` | the most bytes of one WRITE on this connection |
| `erase_done u8, erase_total u8` | sectors erased of those the image needs |
| `hold_reason u8` | the bootloader's [hold reason](aux-link.md#updates) |
| `error_detail u32` | with some errors, below |
| `SHA-256 [32]` | BEGIN's |
| `kind u8` | 0 an update, 1 a [recovery](#recovery) |

The last update's STATUS stays until the next BEGIN, an ABORT or a reboot. With
none, every field but `chunk` is 0.

| State | Value | Meaning |
|---|---|---|
| Idle | 0 | no update |
| Entering | 1 | reaching the aux's bootloader |
| Erasing | 2 | the aux erases |
| Receiving | 3 | WRITE is taken |
| Verifying | 4 | the aux checks its flash |
| Starting | 5 | the new app starts |
| Done | 6 | the new app answered HELLO |
| Error | 7 | see `error` |

| Error | Value | Meaning, and `error_detail` |
|---|---|---|
| Unreachable | 1 | the aux doesn't answer, also after its NRST pulses |
| Unsupported | 2 | the aux has no bootloader (the S3 aux) |
| LinkVersion | 3 | the aux speaks another aux link version (the detail) |
| Board | 4 | the image is for another MCU or board; the detail is the aux's board ID |
| Refused | 5 | the aux refused a request: `request << 8 \| answer` |
| Hash | 6 | the flash doesn't match the SHA-256 |
| Image | 7 | the bootloader can't start the image |
| Flash | 8 | the aux's flash failed: its status register; in a recovery, the image offset that read back wrong |
| LinkLost | 9 | the aux stopped answering, or restarted after it took image bytes |
| StartFailed | 10 | the new app didn't answer HELLO; after a recovery, nothing did |
| Rom | 11 | the ROM bootloader didn't answer, or refused: the step (1 enter, 2 identify, 3 erase, 4 write, 5 read) |
| Chip | 12 | another chip answered, or not the one the image is for; the detail is its product ID |

- **A restart before the first image bytes** (during the erase, say) ends
  nothing: the main starts the update over.
- **An image that doesn't fit** is Refused before anything is erased, and the
  aux's app starts again before the state turns to Error.

## Reaching the bootloader

- **A running app**, also one of another firmware version, is asked with
  ENTER_BOOTLOADER.
- **An aux already in its bootloader** is taken over there.
- **A hung app:** when nothing answers and the node's `nrst` is wired, the main
  pulses it, up to three times, and catches the bootloader in its
  [reset window](aux-link.md#reset-window) (aux_controller/D-39). Without
  `nrst` the update ends Unreachable.

A reset turns the aux's outputs off, and the device is disarmed throughout. The
other auxes on the bus keep running (aux_controller/D-37).

**Drive levels.** Once the bootloader answers HELLO, the main sends it the link pins'
levels ([PIN_DRIVE](aux-link.md#pin_drive)), then UPDATE_STATUS. A bootloader that
doesn't take them is updated at its default levels. When the aux goes silent after
PIN_DRIVE five times in a row, the update ends Unreachable, or LinkLost once
UPDATE_BEGIN went out.

## Recovery

RECOVER writes the aux's own bootloader back through the STM32 ROM bootloader,
over the link's bus. The app isn't touched: when it is intact it starts, else
the aux holds in its bootloader for a normal update. Its request is BEGIN's body
for the bootloader image; WRITE, FINISH, ABORT and STATUS work as in an update.

RECOVER's refusals are BEGIN's, and these:

| Refusal | Answer |
|---|---|
| the image isn't the bootloader for the node's bus | InvalidArgument/AuxUpdateImage (79) |
| the bus has no `boot0`, the node has no `nrst`, or another aux on the bus has no `nrst` | InvalidArgument/AuxRecoveryWiring (80) |

The image names are `…_boot_spi` and `…_boot_i2c` (either clock). BEGIN refuses
them, and RECOVER refuses every other name (aux_controller/D-49).

1. **Entering:** every other aux on the bus is held in reset. BOOT0 goes high,
   the target's NRST is pulsed, and the ROM's product ID is compared with the
   chip the image is for.
2. **Erasing:** the bootloader's sectors, and no other.
3. **Receiving:** each block is written and read back. The first block, which
   holds the reset vectors, is kept back.
4. **Verifying:** the SHA-256 of what was read back is compared with RECOVER's,
   and then the first block is written.
5. **Starting:** BOOT0 goes low, NRST is pulsed, the other auxes are released,
   and the aux answers HELLO from its bootloader or its app: Done.

- **The other auxes** show `HeldInReset`; their outputs are off. BOOT0 is shared
  by the bus, so one that reset meanwhile would start its own ROM bootloader
  (aux_controller/D-47).
- **However it ends**, BOOT0 goes low and every aux is released.
- **After an error or an ABORT** past Entering, the aux has no working bootloader
  and doesn't start, unless the last block was already in. A new RECOVER starts
  over from the first byte.
- **When the main reboots** meanwhile (REBOOT isn't refused), the recovery is
  gone. The target may stay in its ROM bootloader until its NRST is pulsed or
  its power cycled: recover it again. BOOT0 needs a pull-down, because the main
  doesn't drive it while it restarts.
- **Never touched:** option bytes and readout protection. A chip with readout
  protection on refuses the ROM's commands, so the recovery ends in Error Rom.
- **USB:** the F411's ROM bootloader prefers a connected USB host over the link.
  Unplug the aux's USB data cable first, from a charger too: activity on D+ and
  D− alone may keep the ROM off the link.
- **Drive levels** of the aux don't apply to the ROM bootloader; the main's own pins
  keep theirs.

## Rate

The node sends one exchange per tick of its loop, so the loop's rate sets the
update's: about 18 bytes a tick on the simulated bus, so 18 KB/s on a 1 kHz loop
and a tenth of that at 100 Hz, besides the aux's erase.

There is no host timeout. When the host goes away mid-update, the update waits
and ARM stays refused until a host goes on with it or aborts it.

A recovery makes one ROM transfer per tick. Writing and reading back 256 bytes
takes about 25 ticks and 30 ms on SPI, and 13 ticks on I2C at 400 kHz. The erase
and its blank check come on top: on a 100 Hz loop a 30 KB bootloader takes about
50 s over SPI and 25 s over I2C.

## Host behavior

`auxUpdate()` in [aux_update.hpp](../../host/libdrivelink/include/drivelink/aux_update.hpp)
and the CLI's [`aux-update`](../../host/cli/README.md#aux-updates) run the whole
update.

- **Version check.** They refuse an image whose MAJOR.MINOR.PATCH differs from
  the main's unless told to allow it (aux_controller/D-40). The device takes it,
  and `VersionMismatch` then blocks ARM.
- **Lost or malformed replies.** A WRITE may be repeated with identical bytes at
  the same offset; STATUS settles a BEGIN, WRITE or FINISH whose reply was lost
  or malformed. For BEGIN only an active STATUS of the same image shows that it
  arrived: an ended one may be an earlier update's.
- **WrongState** to a WRITE or FINISH means that the update ended since the last
  STATUS: ask it for the reason, and don't ABORT, which clears it.
- **An unknown BEGIN** (neither its reply nor STATUS usable) is not aborted: the
  active update may be another host's.
- **Cancelling or an error** aborts the update. The same command goes on
  from there.
- **Through an agent** every op but STATUS needs the lease, or that nobody holds
  it ([agent](agent.md)).
