# M14 — H723 UART host link

Approved on 2026-12-17. M14 gives the STM32H723 (WeAct MiniSTM32H723) a
UART host link beside its USB CDC link, chosen by a saved setting in one
image (roadmap M14; design §6, §7; D-2, D-32, D-49, D-79).

Base: `origin/main` at `56c689cf`. The estimate is about 3,600 changed
lines: firmware ~1,450, host ~650, tests ~1,000, docs and plans ~500. It
stays one phase. Difficulty 6/10, importance 5/10.

The phase runs in two parts in one PR (D-175):
- **Part 1 (Tarun's PC, no hardware):** all the code, tests and docs,
  until every CI job is green. The PR description holds the Part 2
  checklist.
- **Part 2 (Tarun's PC):** builds, flashes and runs the bench (B0–B9). It
  pushes fixes and results to the same branch. The PR merges only after
  Part 2 passes.

## Decisions

D-169 to D-175 in [decisions.md](decisions.md):
- The host link transport is a saved system param, `link.transport`,
  switched through the link trial in one image. D-49 is partly superseded:
  a USB link accepts link settings on a board that offers UART.
- K1 pressed at reset and released within 1.5 s runs a factory-link trial
  on USB.
- The WeAct's factory UART link is PD8 TX / PD9 RX (USART3, AF7).
- The STM32 USART driver uses its FIFOs and interrupts, no DMA.
- The running system descriptor carries the board's link defaults.
- The bench uses COM3's CH343 with the main S3 held in reset.
- The two-part workflow.

## Wire and data changes

No core protocol bump (as M5's system-item change): the descriptor hash
changes.
- `protocol/defs/system.yaml`: `link.transport` (id `0x0033`, enum
  `uart: 1, usb_cdc: 2`, the values of `hwcaps::LinkTransport`,
  `reboot_required`, YAML default `uart`).
- A new detail `TransportUnavailable` for a transport the board does not
  offer. `UartSettingsUnavailable` stays for a board with no UART link.
- `core.LinkReverted`: arg0 0 names the USB link; cause 3 reads "its
  transport failed to open".
- The link records gain a transport byte (format 2). Format-1 records read
  as missing, so a board falls back to its factory link once.
- A transport change is a pin-length trial (120 s). The K1 recovery trial
  stores no trial record: a reset without K1 returns to the confirmed link.
- Board YAML: `link: {transport: <default>, uart: {tx, rx}}`. The S3 is
  `uart` on GPIO43/44; the WeAct is `usb_cdc` with a UART option on PD8/PD9.

## Part 1 steps

1. **Plan record and draft PR.** This file, the roadmap link, status rows
   (M11 merged, M14 in progress), D-169–D-175, design notes in §6, §7
   and §19.
2. **Primary-source facts**, recorded in design §19 and the PR:
   - RM0468 USART: the FIFO and its thresholds, the receiver timeout on each
     instance, BRR with OVER16, the error flags and how they clear, the
     kernel clock defaults;
   - the WeAct schematic: PD8/PD9 reach the headers unconnected;
   - ESP32-S3-DevKitC-1: how the CH343 meets U0TXD/U0RXD and the header,
     and the S3's pins while EN is low;
   - the CH343 rates from 115200 to 3 Mbaud.
3. **`hwcaps`.** The YAML schema and model (`tools/hwcaps/`), `Board`'s
   UART option pins, `offersUartLink()` and `offersTransport()` in place of
   `usesUartLink()`, `isLinkPinAllowed()` keyed on the option, regenerated
   tables. Tests: `hwcaps/test/test_boards.cpp`, `test_checker.cpp`,
   `tools/hwcaps/tests/test_gen.py`, the aux board fixtures.
4. **Protocol definitions.** The system item, the detail, the diag text,
   `python tools/gen/gen.py`, `docs/protocol/core.md` and
   `docs/protocol/types/system.md`.
5. **Core link settings** (`firmware/components/core/`):
   - `LinkSettings` carries the transport; `factoryLink(board)`;
   - `linkValid()` checks that the board offers the transport and, for UART,
     the pin pair with `isValidUartLink()`;
   - record format 2;
   - link changes and LINK_CONFIRM on boards that offer UART;
   - link pins close only for UART links (running, next, confirmed, saved);
   - the trial window by what changed;
   - `bootLink()` with the K1 recovery trial;
   - `systemTypeFor(board)`: the live system descriptor with the board's
     link defaults, hashed by the existing override path;
   - the link trial guard moves from the S3 main into core.

   Tests: `test_core_link.cpp`, `test_core_system_settings.cpp`, layout
   tests for closed link pins, a descriptor-override hash test.
6. **STM32 USART driver**, `firmware/platforms/stm32/usart/` with a README:
   - the H72x unit table (USART1/2/3/6/10, UART4/5/7/8/9: base, RCC bit,
     kernel clock, IRQ);
   - 8N1, OVER16, FIFO mode with the RX threshold at half and the TX
     threshold at empty, a receiver timeout of about two characters;
   - lock-free single-producer rings for RX and TX;
   - overrun maps to `Overflow`, framing and noise to `LineError`, and the
     buffered bytes stay;
   - `drain()` waits on TC, bounded;
   - pure BRR and baud-error math (at most 2 %);
   - the clock-plan validator gains the USART kernel clocks.

   Tests: `test_stm32_usart_math.cpp`, `test_stm32_usart_driver.cpp` on the
   register shim.
7. **H723 target.**
   - `src/uart_link.cpp`, the `ByteTransport` over the driver;
   - `app/main.cpp` opens the running link's transport with the
     `fallBackLink()` loop; USB starts only when it is the running link, and
     the USB-loss hook and USB supervision apply only then;
   - the K1 gesture is read before `loadBoot()`, and a recovery boot shows
     an LED pattern;
   - USART IRQ handlers at the link priority;
   - `CoreConfig::system_type` from `systemTypeFor()`, on both targets;
   - the shared trial guard in both mains;
   - the RAM estimate covers the rings.

   Tests: `fw-h723`, `fw-s3`, `fw-s3-hil-app`.
8. **Host.**
   - `libdrivelink`: `LinkSettings` and the link refs carry the transport;
     link state and staging work over USB on a board that offers UART;
   - `link_probe` and the CLI take a transport;
   - the GUI's Device settings card shows a transport choice where the board
     offers two, and on a transport switch says to confirm from the new
     host within 120 s; `link.*` items stay visible on USB on such boards;
   - planning reserves UART pins only when the running or pending transport
     is UART; offline, `offline_link_pins` implies UART;
   - vdev with the WeAct board reports the running transport after a
     transport trial.

   Tests: `test_planning.cpp`, `test_config.cpp`, the GUI's
   `test_backend.cpp`, a link trial against vdev, the CLI fixtures.
9. **Bench tooling.** `host/test/h723_uart_bench.py` runs B2–B7 through the
   CLI and `link_probe`, holding the main S3's EN through the fixture under
   both locks, and writes a JSON report. The inventory gains the H723's
   UART link (port, pins). `deploy_check.py --expect-transport uart` prints
   and checks the board and transport. Tests: unit tests (`hil-unit`).
10. **Docs and checklists.** READMEs (the H723 target, core, `hwcaps`, the
    CLI, the new driver), the guide (`reference/h723.mdx`, `boards.mdx`,
    `cli.mdx`, the Pi wiring), a `docs/bench.md` M14 section, and the
    hardware checklist: Part 2's criteria and the deferred Pi deployment
    check for the H723.
11. **Check and hand over.** `validate.py --only gen native fw-h723 fw-s3
    fw-s3-hil-app host-win hil-unit aux-native` at zero warnings, then
    `quick`; every selected CI job green.

## Part 2 bench

The H723 unloaded with the motor and driver supply off, the shared locks
held (`bench-h723.lock`, `bench.lock` for the held S3, `fixture.lock`).
Each flash and each run that drives a pin asks first.

| Step | Run | Pass |
|---|---|---|
| B0 | Build the CLI and `link_probe`; flash the normal H723 image with `bench_fw.py h723`. | The image runs confirmed on USB. |
| B1 | Tarun wires PD8 to the S3 header's GPIO43 (the CH343's RXD), PD9 to GPIO44 (its TXD) and GND. The fixture holds the main S3's EN low. | COM3 stays silent with the S3 held. |
| B2 | Over USB: stage `uart` at 921600 on PD8/PD9, save, reboot, confirm on COM3. A second switch left unconfirmed. | The first is confirmed on UART; the second returns to USB with `LinkReverted` cause 1. |
| B3 | Over UART: GET_INFO, 100 pings, `time_smoke` idle and with traffic. | Transport `uart`; at least 95 % pings answered; a residual of at most 100 µs (F8's criteria). |
| B4 | A trial at every rate from 115200 to 3 Mbaud, then one left unconfirmed. | Each rate confirms and survives a reset; the unconfirmed one reverts within 30 s. |
| B5 | `ota_smoke` over UART to a candidate, then back. | Confirmed candidate, then the baseline restored. |
| B6 | Tarun presses K1 at reset: once without a confirm, once confirming on USB. | Without: back on UART after 120 s. With: USB is the confirmed link. |
| B7 | Task stats and heap on UART. | Every task has more than 1 KiB free; the heap is reported beside M11's. |
| B8 | Restore. | The H723 on the confirmed USB normal image and its saved layout, disarmed; the S3's EN released and the S3 answering on COM3; the jumpers removed. |
| B9 | Record. | Hardware log rows, the board state in the checklist, the numbers in the PR. |

## Gate

- CI: every job `--affected` selects passes (`fw-h723`, `native`,
  `host-win` and the others the change touches).
- Bench: B1–B8.

## Exit criteria

- **Part 1:** every CI job is green and the PR holds the Part 2
  checklist. No hardware result is claimed.
- **Part 2:** B1–B8 pass, or each blocked check is deferred with its pass
  criteria. The Pi deployment check for the H723 is deferred (no Pi on the
  bench).
- The PR merges only after Part 2 passes.
