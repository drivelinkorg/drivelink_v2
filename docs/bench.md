# Bench board

Bench setup, rules, procedures and recovery.

- What is on the bench now: [board state](#board-state).
- Open checks and pass criteria: [plans/hardware-checks](../plans/hardware-checks/README.md)
  (`python tools/hwchecks.py list`).
- Past runs: [run log](../plans/hardware-log.md).
- Build, flash and bench-build commands: [development guide](development.md).

| Task | Section |
|---|---|
| Find a port, use the board from WSL | [Ports](#ports-on-this-pc), [agent](#the-board-through-the-agent-wsl) |
| Rules before driving a pin, resetting or halting | [Approvals](#approvals), [JTAG](#jtag) |
| Automated runs and a board left mid-run | [HIL runner and recovery](#hil-runner-and-recovery) |
| Bare H723 or F411 | [H723](#stm32h723-bare-board-checks), [F411](#stm32f411-aux-black-pill) |
| Fixture | [RP2350 fixture](#rp2350-hil-fixture-and-harness-v1), [recovery cases](#h723-recovery-through-the-fixture) |
| Main and aux wired together | [S3 main](#aux-bench-on-the-s3-main), [H723 main](#h723-main-with-an-aux) |
| H723 over UART | [UART host link](#h723-uart-host-link) |

## The board

ESP32-S3 (QFN56 rev 0.2, 8 MB PSRAM, 16 MB flash) with the dual-slot OTA
partition table. Every image uses the 4 MB table (two 0x1F0000 slots). A board
still on the older 16 MB table keeps it through OTA until a USB flash of
`bench_fw.py normal` writes the new one.

## Board state

`python tools/hil.py status --all` asks every board of the inventory, with
read-only requests under each board's lock. No file in the repository records it.
Run it before using the bench.

| Board | Shows |
|---|---|
| S3 and H723 mains | Port, firmware version and build, protocol, slot, armed state, running loops and modules. No settings |
| F411 aux | Port and the boot line of its console |
| S3 aux and fixture | Connected or absent |

A board that another run holds is reported as busy, and one that doesn't answer
with the reason. A board held in its loader or in ROM DFU has no port and shows as
absent. Below each board stands its `note` from the local inventory
([template](bench.example.toml)): the wiring, supplies and leftovers that the
board can't report. **After a bench session, update the notes of the boards it
touched.** Notes don't change the inventory hash that runs record. For a main it also shows when each
[group](../host/test/hil/README.md#groups) last passed. The last lines name each harness of the inventory,
and until when its wiring is [confirmed](#wiring-confirmation).

## Ports on this PC

The tools find the main board's protocol port in `bench.local.toml` by its USB
serial, as the HIL runner does: `--port auto` (`tools/bench_fw.py`, the
default) and `--endpoint auto` or `serial://auto` (`tools/dev.py`, the default
of the VS Code tasks). `python tools/doctor.py --for bench` checks the
inventory, that its ports are connected, and the bench lock path.

The COM numbers are this desk's example; another PC gets its own.

| Port | Device | Use |
|---|---|---|
| COM3 | CH343 on the main S3's UART0 (GPIO43/44) | The protocol; also flashes the board through DTR/RTS |
| COM4 | Main S3 native USB | [JTAG](#jtag) and USB flashing; the firmware console is disabled |
| COM5 | CH343 of the second devkit (`1cdbd446eba8`), the S3 aux | Flash the [S3 aux target](../aux_controller/targets/esp32s3/README.md) and read its console (boot log and stats lines, 115200). Its aux buses: SPI on GPIO 10–13, I2C on 4/5 |
| COM10 | STM32H723 USB CDC, when last seen | Resolve it by the WeAct's 24-hex UID in the inventory: Windows can assign another port after DFU |

The S3 and H723 can run independently.

## The board through the agent (WSL)

`drivelink-agent` is Linux only. To put the board behind it, lend COM3's
adapter to WSL with `tools/wsl_serial.py` (one-time setup: `usbipd bind` in an
admin shell and the `dialout` group in WSL; see "Serial adapter in WSL" in
[development.md](development.md)). `run` attaches the adapter
(`/dev/ttyACM0`), runs the command and always gives it back:

```
python tools/wsl_serial.py run -- wsl.exe --exec bash -c 'drivelink-agent --port 47620 --token <token> --device "bench=serial://$DRIVELINK_WSL_TTY@921600"'
```

- Windows reaches the agent at `127.0.0.1:47620` (WSL forwards localhost).
- While the adapter is attached, COM3 is gone from Windows. Stop the agent
  (Ctrl+C) to give it back before flashing or a direct check.
- The GUI's PC check `gui_remote_tests benchRemote`
  (`DRIVELINK_GUI_BENCH_AGENT=127.0.0.1:47620`, `_TOKEN`, `_DEVICE=bench`,
  `_CLI=<drivelink-cli.exe>`) runs against it and writes nothing to the board.
- Over serial the agent keeps the port across a REBOOT, so its Boot path runs
  here. A TCP vdev looks like device loss.

### The agent package in WSL

The Ubuntu-26.04 distro runs systemd, so the packaged agent runs there as a
service. `host/test/deploy_check.py` installs the `build/deb/` packages (after
the `deb` check), adds the board through the udev name and
`drivelink-agent --list-ports`, checks that an upgrade leaves the service's
MainPID alone, then removes and purges:

```
python tools/wsl_serial.py run -- wsl.exe -d Ubuntu-26.04 -u root --cd <repo> --exec python3 host/test/deploy_check.py --debs build/deb --phase all
```

- It needs root, given with `wsl -u root`; the user approved that for this
  check on 2026-11-20.
- `wsl_serial.py run` attaches the CH343 for the run and always gives it back.
  It shows up as `/dev/drivelink/<USB serial>` and `/dev/ttyACM0`.
- The check only reads (`info`, `status`); the agent DISARMs the board when it
  opens it and when it stops.
- `--endpoint vdev` is the same run without the board (the installed vdev as
  the device).
- It needs a distro without `drivelink-agent` installed and leaves none behind.

### Finding the agent (mDNS)

An agent bound to a LAN address advertises itself (`_drivelink._tcp`); one
bound to `127.0.0.1`, as above, never does.

- **WSL needs mirrored networking** (`networkingMode=Mirrored` in
  `%USERPROFILE%\.wslconfig`, then `wsl --shutdown`), so WSL holds the PC's
  LAN address. The agent then shares UDP 5353 with Windows' own mDNS.
  Mirrored mode keeps the localhost forwarding `benchRemote` uses.
- **Who finds it:** `drivelink-cli agent-browse` inside WSL and other machines
  on the LAN. The GUI on the same PC cannot: Windows' own multicast never
  reaches mirrored WSL, and Windows reaches the agent's LAN address only with
  `hostAddressLoopback=true` and a Hyper-V firewall rule.
- **On one PC,** bind the agent to `127.0.0.1` and type `127.0.0.1:47620`.
- **From another machine,** `gui_remote_tests benchDiscovery`
  (`DRIVELINK_GUI_BENCH_DISCOVER=<instance>`, `_TOKEN`, `_DEVICE`) is the GUI
  check.

## Serial traps

- **First open resets the board.** The first time the adapter's port is opened
  after a flash, the board resets and the first command is lost.
  `smoke_protocol_firmware.py` retries its first query for this reason.
- **Windows serial in `libdrivelink`.** Asio's `flow_control(none)` reasserts
  DTR/RTS and resets the board, so keep the bootstrap lines that `open()`
  leaves disabled. A native Win32 `AccessDenied` or `FileNotFound` at reopen
  is retried before any request is sent.
- **Status backlog.** On Windows over the CH343, each new CLI process reads
  queued status frames, not the newest one, so a check that polls `status`
  sees device events late. Judge timing from device data (timestamps, overrun
  counts), as `motor_smoke.py --stall` does. Never time anything with host
  clocks over the CH343.
- **Lost frames.** Now and then a CLI call over the CH343 loses a frame (3 in about 11,000 kept calls).
  A smoke that commands an armed board then has to send again within the 1 s
  command watchdog: use `bench.Device`, which gives `cmd-send` and `sub-stream` a
  short request timeout. `Disarmed` in a failure names the disarm reason and the
  longest time without a command, over 1 s for a watchdog disarm; its `last_calls` show one slow call (a
  lost frame) or several (a busy PC). `host/test/link_loss.py` counts slow calls
  and reads the link counters, without changing the board.
- **A CLI command that prints late.** Each command except `disarm` first waits for the board's
  GET_INFO reply and prints nothing before it, so a late first line can mean a
  late reply while the status frames arrived on time. Firmware without the fix
  for [issue 397](https://github.com/drivelinkorg/drivelink_v2/issues/397)
  could leave that request unread for a whole loop stall. With the fix, a
  stall on core 0 (the factory `sensor` loop) still delays the reply and the
  status frames: `core_cfg`, which sends them, is pinned there.
- **A silent board can be an old one.** A board that enumerates but fails
  `info` may run firmware with another protocol version, older or newer than the
  checkout. There is no wire backward compatibility. The CLI names both versions
  (`incompatible core protocol v14; expected v15`, exit 6). A CLI built before the
  fix for [issue 444](https://github.com/drivelinkorg/drivelink_v2/issues/444)
  reports a timeout or "no device answered at any baud rate" instead; only its
  `disarm` recognizes the refusal. Before calling
  the board unresponsive, compare the protocol version that the error names, or
  that of the board's last run in the [run log](../plans/hardware-log.md), with
  `kVersion` in
  `protocol/include/drivelink/protocol/core_codec.hpp`. Flashing the checkout's
  firmware fixes it (`python tools/bench_fw.py normal` on the S3).
- **Rate detection can miss 2 s of frames.** With `--baud auto` (the default)
  each CLI process first sends GET_INFO (`disarm` sends DISARM) at 921600. If two attempts there get no
  answer within 200 ms each, it tries the seven other rates for 200 ms each and hears nothing
  meanwhile; the board counts the probes as `uart_comm.DiscardedBytes`. A check
  that must receive frames from a short window reads them at a fixed rate:
  `Device.frames(..., baud=device.link_baud())`.
- **Native USB and reboots.** Native USB (`USB-Serial-JTAG`) control-line
  transitions can reset the ESP (reset reason 11, `ESP_RST_USB`). After any
  USB flash or JTAG reset, establish readiness with GET_INFO before cleanup
  mutations.
- **Host PC bugcheck.** The PC bugchecked (0xD1) once during a run on the
  CH343 and the rerun passed. Rerun once before suspecting the firmware.

## JTAG

Use `python tools/jtag.py` ([commands](development.md#jtag-debugging-toolsjtagpy)).

**Rules**

- **Cut motor power or DISARM first.** A halt stops control and safety code, but
  the PWM outputs keep their last value. The tool warns; it does not check.
- **Reboot before arming.** OpenOCD turns all watchdogs off at the first halt and
  they stay off until a reset.
- **Check that nobody else uses the board** (a GUI or CLI on COM3, another
  session) before attaching: a halt freezes their link too.
- **Agents.** While the board is bare, an agent may attach, halt, read and resume
  without asking. It asks before writing memory or registers, calling functions,
  or resetting through JTAG, and before any session once a motor or sensor is
  attached.

**Traps**

- **Use `tools/jtag/openocd.cfg`, not `board/esp32s3-builtin.cfg`.** The stock
  config resets the board when GDB attaches (memory protection is on) and leaves
  it halted when GDB leaves.
- **Resume on `gdb-detach`, never `gdb-end`.** `gdb-end` comes at every stop. A
  resume there runs a core behind GDB's back and can leave the firmware stuck in
  `esp_timer`'s list with no watchdog to recover it.
- **Port 3333** can be reserved by Hyper-V (`netsh interface ipv4 show
  excludedportrange tcp`), so the tool uses 23333 and 23334.
- **The first GDB connection** to a new OpenOCD mixes up task names and registers.
  The tool makes a throwaway connection first.
- **Don't `stepi` the idle task**: a step of `waiti` fails and GDB hangs.
- **`xtensa-esp32s3-elf-gdb.exe` is a wrapper.** Killing it leaves the real GDB
  running; end the process tree.
- **Overruns are expected.** A one-shot command costs about 45 ms of halt (45
  overruns at 1 kHz), plus every stop.

## Approvals

<a id="hil-pin-approval"></a>

| An agent | Actions |
|---|---|
| **Needs no question** | Flashing a board, wired or not, while no motor or driver supply is connected (hw_tests/D-1, hw_tests/D-57). An [unwired run](#unwired-runs), also a direct test (hw_tests/D-14). [ST-Link](#st-link) for anything but option bytes, while no motor or driver supply is connected (hw_tests/D-3) |
| **Asks the user in chat** | A [wired run](#wired-runs), unless the user has [confirmed the harness](#wiring-confirmation) in the last 12 hours (hw_tests/D-11, hw_tests/D-14). Each time: every rewiring. Toggling a board's reset or boot line (`EN`, `GPIO0`, the H723's NRST) outside an approved run. Any flash and any SWD connection while a motor or driver supply is declared (hw_tests/D-51, hw_tests/D-57). A powered run, which also needs the user at the bench (hw_tests/D-9) |
| **Never does** | Write option bytes, not even after a question (hw_tests/D-13) |

If it isn't certain that nothing is wired to a pin, ask. Three other questions stay: before
JTAG writes and resets ([JTAG](#jtag)), before a saved layout is wiped, and before a USB
device of the PC is disabled. An F411 on the harness is flashed only while the H723's aux
buses are idle ([why](#stm32f411-aux-black-pill)).

### Unwired runs

A run is unwired when all of these hold:

- The inventory declares an unloaded bench with the driver supply and motor
  off.
- Every pin that the run drives is declared unconnected there and isn't on a wired harness, and the
  board's `note` ([board state](#board-state)) names nothing on it.
- The run holds the board's lock, and the board is the matching one, clean and
  disarmed.

The HIL runner checks the inventory, the lock and the board itself:

| Board | Pins covered |
|---|---|
| ESP32-S3 | GPIOs declared unconnected. The inventory loader refuses GPIOs that are not module pins of the S3 devkit ([pin table](boards/esp32s3_devkit.md): 19–20, 22–37 and 43–44) |
| WeAct MiniSTM32H723 (multi_controller/D-55) | Only the STM32 pins declared in `[boards.h723.harness] unconnected`, and the `roles` drawn from them |

Pins of the wired harness don't count as unconnected, whatever `unconnected` lists (hw_tests/D-53). A case
or a script that needs one of them is not run, and the reason names the pin and the harness.

`--confirm-bare-board` and `--confirm-pins` of the scripts in `host/test` state that the pins were
checked. An agent may pass them for an unwired run when the list above holds.

### Wired runs

Only the user can tell whether the wiring is right. Any run that uses a wired pin counts, also one
that this table doesn't name:

| Harness | Runs | Who asks |
|---|---|---|
| Fixture on the S3 | The group `measured`, and every other wired case of the S3 (`hil.py list s3 GROUP` marks them) | The runner: the [wiring confirmation](#wiring-confirmation) of the harness |
| Fixture on the H723 | The groups `measured` and `recovery` | The runner, the same way |
| Fixture on the H723 | `hil.py recover`, only if the loader holds and nothing but a double NRST reaches it | The confirmation, or a question at the terminal just before the pulse ([recovery](#h723-recovery)) |
| Main and aux | Every case of `aux_hil_bench.py` but `bare` | The script, at the start of the case |
| Main and aux | `pin_drive_bench.py aux-drive` and `f411-boot` | `--confirm-pins` of the script, with no question about the wiring |
| UART link | `h723_uart_bench.py` | `--confirm-pins` of the script |

**The three scripts keep their own questions and flags** until their cases move to the runner (hw_tests
T9b2, T11 and T13a). A stored confirmation doesn't answer them: an agent asks the user before each
of those runs, and passes a flag only after the yes. A new harness needs its own qualification first.

<a id="wiring-confirmation"></a>

**Wiring confirmation** (hw_tests/D-11). The user looks at the wires once and confirms the harness. For the next 12
hours that covers every run of the runner and of direct pytest on it, on every board it holds, reruns
included.

    python tools/hil.py confirm                      # each harness: wired or not, confirmed until when
    python tools/hil.py confirm fixture              # at a terminal: shows the lines, asks, stores the yes
    python tools/hil.py confirm fixture --withdraw   # takes it back, also while a run uses it

- **A run asks by itself** at a terminal and in the VS Code extension, before it starts anything. `skip` starts the
  other cases. Any other client and a run without a terminal don't ask: the wired cases are reported as not run,
  with the command that confirms the harness.
- **An agent asks the user in chat,** shows the lines (`confirm NAME --json`), and stores a yes with
  `confirm NAME --by-agent`. The report names who passed it on. It never passes `--client vscode`, which is for
  a dialog that the user answered.
- **It ends** after 12 hours, when the harness or one of its boards changes in the inventory (notes and ports don't
  count), when the user withdraws it, or when another harness that shares a board or the fixture is confirmed.
  Once a command that uses the wiring has seen the change, the confirmation stays ended, also when the file is changed
  back. The runner, direct pytest and the bench scripts look; `list`, `review` and a recovery over USB don't.
  **So withdraw it when you take a harness off** and nothing runs before you fit it again.
- **During a run** the 12 hours don't count any more. A withdrawal or a changed harness does: the run ends before its next
  session with wired cases and restores the board over USB.
- **To change a harness,** set `wired = false` for the old one and `true` for the new one in the inventory, rewire
  with the power off, and confirm the new one.
- A harness with a motor or a driver supply on one of its boards can't be confirmed (hw_tests/D-49).
- The files (`confirm-<harness>.json`) stand beside the shared `bench.lock`. The run folder keeps a copy
  (`confirmation.json`), and the report shows it under `bench.confirmation`.

**Pins on a wired Harness v1 bench:**

- Keep the bare motor and servo roles in `[boards.main.harness.roles]` on separately
  verified unconnected pins (for example `pwm = 6`, `dir = 7`).
- Keep 14 eligible pins in the bare motor pool.
- Declare the lines in `[harness.fixture.main]` and `[harness.fixture.h723]`
  ([example](bench.example.toml)). The measured cases know only the signal maps given there. The pins may
  stay in `unconnected`: the loader takes them out while the harness is wired.

**Unattended S3 reset pulse.** Once Harness v1 is qualified, an unloaded,
disarmed S3 whose identity matches `inventory.boards.main` may use one
unattended open-drain `EN` reset pulse (`GP18` via `open_fixture_for_reset`,
holding `bench.lock` before `fixture.lock`), only in a run on a
[confirmed](#wiring-confirmation) harness and strictly after an intentional `bench-stall`. Unexpected loss of communication never authorizes a pulse.

### ST-Link

- Flash, reset, halt and read freely while no motor or driver supply is connected.
- **Never write option bytes** or change the read protection, with any tool.
- With a motor or driver supply declared, ask before every connection, also to read: reading
  core registers halts the core, and motor outputs then hold their last value. The tools refuse
  one when any board of the inventory declares a supply, until `--allow-powered` is passed.
  An agent passes it only after the user's yes.
- **Wiring:** SWDIO, SWCLK and GND from a probe to the board's debug header, and nothing else.
  The board keeps its own USB supply; leave the probe's 3.3 V and NRST off.
- **One probe or two.** The aim is one on each STM32 board; both then stay wired. With a single one, leave it on
  the F411, which otherwise needs BOOT0 and NRST by hand for a flash, and move it to the H723 for its rescue, a register dump or debugging
  (hw_tests/D-94). No setting names it: a command that needs it on the other board says so and writes nothing.
- **Which probe:** the ST-Link V2 clones share one serial number, so no tool takes one. The
  tools connect to each probe in turn, read the chip's device ID and 96-bit unique ID, and take
  the probe whose chip has the inventory entry's `device_id` (hw_tests/D-27). The entry is
  therefore required. The unique ID is read again directly before each write.
- **Locks:** the search touches every STM32 board, so it takes the locks of the H723 and the F411
  and refuses while either is in use. Afterwards only the found board's lock stays held.
- **No verdict from a halted core** on a watchdog, a stall or timing. A reset over SWD is a
  software reset: it tests neither NRST nor power-up (hw_tests/D-10).

**A halt and the watchdog,** measured with `swd_bench.py halt` for 10 s on both boards:

| Tool | Debug bits | A halted board | After the halt |
|---|---|---|---|
| CubeProgrammer | Sets none | The watchdog (IWDG1, IWDG) keeps running and resets it | The core runs again as soon as the programmer disconnects: a halt lasts only as long as its session |
| OpenOCD, its STM32 target files | Sets the freeze bits (H723 `DBGMCU_CR` `0x0070003F`, `APB4FZ1` `0x000C0000`; F411 `DBGMCU_CR` `0x7`, `APB1_FZ` `0x1800`) | The watchdog stops | The bits stay set after the detach and a software reset; a power cycle clears them. The H723's `tim5_clock` check sees the pause, records a watchdog crash and IWDG1 resets the board some seconds later. The F411 ran on |

The bits that OpenOCD leaves act only while the core is halted: a board that runs keeps its watchdog. Power-cycle it
before another halt that is to show what the watchdog does.

| Command | ST-Link does |
|---|---|
| `bench_fw.py f411` | Flashes the F411 ([below](#stm32f411-aux-black-pill)) |
| `hil.py recover h723` | Rescues an H723 that nothing else reaches ([H723 recovery](#h723-recovery)) |
| `hil.py run h723+f411:spi aux` | Finds and flashes the F411 of a [pair](#runs-of-a-main-with-an-aux), and resets it in a case. `hil.py recover f411` flashes it again |
| `hil.py run h723 GROUP` | Reads the registers of an H723 that stopped answering ([register dump](#run-folders-and-reports)) |
| `pin_drive_bench.py` | Reads the live pin-drive registers of either board, without halting it |
| `swd_bench.py` | Lists the probes with the board behind each (`probes`), and measures reads, flash cycles and halts |

## HIL runner and recovery

### Setup and locks

- **Inventory** ([template](bench.example.toml)): each board's entry holds its loose pins and equipment, and each
  `[harness.<name>]` the lines of one harness and whether it is `wired`. Every harness stays in the file. Two wired
  ones can't share a main, an aux board or the fixture.
- **Where it is:** set `bench.inventory` in the
  [machine config](development.md#toolchain-locations) or
  `DRIVELINK_BENCH_INVENTORY` to the verified inventory outside the checkout.
  `--inventory` overrides and checkout-local inventories also work. The runner,
  `bench_fw.py` and the bench scripts in `host/test` all use this order.
- **Lock:** set `bench.lock` or `DRIVELINK_BENCH_LOCK` to the shared state
  path. Without it the tools use the primary Git checkout's
  `build/hil/bench.lock`.
- **Check:** `python tools/doctor.py --for bench` checks those settings and the
  flash tools.

| Lock | Holder |
|---|---|
| `bench.lock` | S3 runs: the runner, direct bench pytest, `wsl_serial.py run`, `bench_fw.py` while it flashes, `aux_hil_bench.py` and `aux_bus_bench.py` with the S3 as main |
| `bench-h723.lock` (beside the S3 lock) | H723 runs, `bench_fw.py h723` and the two aux scripts with `--main h723`, so S3 runs are not blocked (multi_controller/D-53). Override with `DRIVELINK_H723_BENCH_LOCK`, the same absolute path for manual tools and the service |
| `bench-h723.lock` and `bench-f411.lock` together | Every [ST-Link](#st-link) command while it looks for its probe |
| `bench-f411.lock` | `bench_fw.py f411`, and `aux_hil_bench.py` with the F411 as aux, except while one of its prompts asks for a flash of the F411 (hw_tests/D-54). A run of a [pair](#runs-of-a-main-with-an-aux), after the main's lock. Override with `DRIVELINK_F411_BENCH_LOCK` |
| `bench-aux-peer.lock` | Wired cases of `aux_hil_bench.py`, for the shared aux |
| `fixture.lock` (`DRIVELINK_FIXTURE_LOCK`) | Fixture runs and flashes, taken after the board's lock |

- Smoke scripts that call the shared `preflight` on a physical board, and
  `bench_fw.py` flashes, refuse while another live process owns the lock. They
  accept the runner's pytest children and the command a `wsl_serial.py run`
  lends the adapter to. `aux_bus_bench.py` takes the lock itself, so it doesn't run
  under such a lend.
- GUI bench tests fail, rather than skip, when the lock file or a recovery
  record is present.
- `hil.py lock` shows the owner. `hil.py unlock` only clears a provably stale
  owner. A recovery record survives stale-lock takeover.

### Groups and commands

A run names a target (`s3`, `h723`, a main of the inventory, a [pair](#runs-of-a-main-with-an-aux), or `all` for each
connected main and pair in turn) and the [groups](../host/test/hil/README.md#groups) of cases to run:

    python tools/hil.py list                    # the groups of both mains, and when each last passed
    python tools/hil.py list s3 safety          # its cases, their usual time and last result
    python tools/hil.py run s3 core safety
    python tools/hil.py run h723 everything

- **From VS Code:** the user can start, stop and answer the same runs in the
  [Testing panel](development.md#hardware-tests-in-the-testing-panel). It shows the runner's question about the wiring.
  An agent uses the commands here.
- **Filters** take the place of the groups or narrow them: `--ids FILE`, `--failed`,
  `--changed [BASE]`, and `--only EXPR` with a pytest `-k` expression. `list` takes the same ones.
- **What doesn't run.** Before it starts, a run says how many cases it leaves out and why. A
  [wired case](#wired-runs) needs the wiring confirmation of its harness, and a case that needs a
  person needs `--attended` at a terminal.
- **To stop a run,** press Ctrl+C once. The running case is cut off, its fixtures restore the layout,
  and the run restores the board. A client of `--events` sends a
  [stop line](../host/test/hil/README.md#event-stream).

### S3 images

- The runner builds the main image with `bench_fw.py` and replaces only the
  verified active app slot. Before an app write it checks the device identity,
  the production partition table and the OTA select data.
- `bench_fw.py hil-app` builds the UART test app for this path. Its default
  standalone partition layout is unsuitable for a whole-image flash over
  DriveLink's production layout.
- `normal` and `bench` are built on r8-xip, the image the bench board runs.
  `generic` is the normal firmware on the generic S3 image. Every run restores
  the r8-xip normal image.
- **`everything`** runs each case on its own image, then the cases marked `generic` again
  on generic: hardware smoke, core layout, identity, stacks, clock, OTA and capture
  (hw_tests/D-82). `bench` and `hil-app` are not rebuilt on generic.
- **`--changed`** stays on r8-xip unless a change touches what differs between the
  images (`generic` in [areas.toml](../tools/hilrun/README.md#code-areas)). Then the selected
  cases marked `generic` also run on that image, and `list --changed` shows them.
  `--generic` asks for the same in a run of groups.
- **The wired cases** (`measured`, with `bench-stall` `EN` recovery on `normal` and
  `bench`) need the tag `fixture`, which the board has while a wired harness joins it to the fixture. With it and
  a wiring confirmation, missing fixture ports, identity mismatches, missing `fixture_roles` or a failed
  `SELF_QUAL` are coverage failures. Without them the cases are reported as not run. The runner
  holds `bench.lock` before `fixture.lock` and records both board identities
  in `report.json`.
- r2-xip stays untested on hardware until an R2 board joins the bench.
- **The OTA case** (`test_ota.py`) is the group `update` of both mains
  (hw_tests/D-67, hw_tests/D-83). It installs a second image beside the one that runs:
  `ota-image` on r8-xip or on generic (hw_tests/D-82), and image B (`variant`) on the H723. The
  runner builds it only when the case is due. The campaign ends on the image and in the slot where
  it started, also after a failure. [Recovery](#recovery-record) does the same after a run that
  was cut off.

**Before a `v*` tag,** run `python tools/hil.py run all everything` from a
clean checkout of that commit on the bench PC, a manual step that no workflow runs.
Connect both mains and [confirm the harness](#wiring-confirmation) first:
`all` skips a main that isn't connected, and without a confirmation the wired cases don't run.
Exit code 0 shows neither, so check with `list` afterwards: what it shows for either main as
never passed, failed last or passed at an older commit is still open.

### Full bench run on `main`

The safety net for PRs that merged [without a bench run](development.md#when-a-pr-needs-a-bench-run). The user
starts it. It is no release gate (hw_tests/D-4).

**When it is due** (simulation/D-40): 10 merged PRs skipped the bench since the last one, or 14 days passed and at
least one did. A PR counts if it changed a file of a main or aux image and added no row to the hardware log
(simulation/D-92), however it was merged. A commit pushed without a PR counts as one. `python tools/full_bench.py status` and `hil.py list` show the count. Each night
`.github/workflows/full-bench.yml` writes it to the open issue labelled `full-bench`, with one comment when a run
becomes due (simulation/D-95).

1. Check out a commit of `origin/main` with no local change, on the bench PC. Both runs use this commit.
2. Connect the mains and the fixture, and [confirm the harness](#wiring-confirmation).
3. `python tools/hil.py run s3 everything`, then `python tools/hil.py run h723 everything`. A case that needs a
   person needs `--attended`, so the user starts that run.
4. `python tools/full_bench.py record RUN RUN` checks both runs and writes the row of the hardware log. Commit it in a
   PR. The count starts again at the tested commit once that PR has merged.

- **It passed** when every case passed on that commit, a rerun by the runner included. `record` refuses a run with a
  failed, deferred or left-out case, with filters, with local changes, or on another commit.
- **It didn't pass:** log the runs with `hil.py log RUN --write`. The count goes on, and no area gets free until the
  case has passed on a later commit. An area whose own case failed goes back, as below.
- **Main and aux pairs** aren't part of it yet, and the row says so (simulation/D-94).

**After a defect that a PR without a run brought in** (simulation/D-41), whether this run found it or something else:

1. File it, and find the PR among those that the issue lists.
2. Remove the area's `free` key in [areas.toml](../tools/hilrun/README.md#free-areas), in a PR of its own if the fix takes
   longer. Its PRs run their cases again.
3. The area gets free again with the fix, a software test that catches the defect, an entry in the
   [fault catalog](../tools/faults/README.md) and the user's yes.
4. After two such defects within 30 firmware PRs the user reviews the whole rule.

### H723 runs

Select the WeAct with the target `h723`.

- **Update path (multi_controller/D-146):** the runner verifies the CDC
  identity, then:

  | Board | Action |
  |---|---|
  | Answers with an idle engine, a confirmed app and enough capacity | Updates the app over OTA, reboots once more, checks image and slot again, and writes the slot it landed in to the recovery record |
  | Refuses the preflight | Stops with nothing written |
  | CDC does not answer, or the app reports capacity 0 (an app without OTA, or a NOR that does not answer) | Falls back to ROM DFU, which keeps the logical slot |

- The runner checks for `STM32_Programmer_CLI` before it starts, because DFU is
  the fallback and recovery path.
- **DFU write order:** it programs the app sectors for the matching serial and
  writes the app's first flash sector, which holds the vector table, after the
  rest (ROM DFU erases each sector a write touches, so a smaller head would
  erase what the tail just wrote). The loader launches any app whose vector
  table looks valid, so an interrupted write leaves that sector erased and the
  loader holds at "no valid app" instead of running a partial image. The runner
  verifies the running ELF digest after CDC reconnects.
- **First run on factory defaults:** save the clean board's current layout and
  reboot, so the runner can verify the loaded baseline.

| Group | Cases and needs |
|---|---|
| `core`, `clock` | Pinless cases, and the GPIO conformance on the pins in `unconnected` that no wired harness has. It finds pins and units for each module type itself. A clock case watches the clock for 75 s, at idle and again under traffic |
| `outputs`, `buses` | Bare cases on the roles in `[boards.h723.harness.roles]`: STM32 pin names that must also be in `unconnected` ([example](bench.example.toml)). The inventory refuses the WeAct's own pins (`bench.h723_pins.BOARD_PINS`), but for `PE12` to `PE14` on the TFT header. Declare those only with nothing plugged into it (hw_tests/D-80). A case with missing roles is deferred |
| `safety` | The safety smoke on the normal image. On the `bench` image (`--startup-test crash`): safe mode, BenchCrash, BenchStall, the watchdog, the motor and stall case, and the loop attribution |
| `update` | The [OTA case](#s3-images). It installs an update and rolls it back over USB alone |
| `measured` | `test_h723_fixture.py` measures the `fixture_roles` of the wired harness on Fixture Protocol v4. Those six pins stay separate from `roles`. The shared-timer case also needs bare `dir_b` declared unconnected. Need a [wiring confirmation](#wiring-confirmation), also in direct pytest |
| `recovery` | [Recovery through the fixture](#h723-recovery-through-the-fixture). Needs only `reset_target` and `led` in the wired harness, and its [wiring confirmation](#wiring-confirmation). These cases install updates, so they run after all others, in a pytest session of their own |

A change to the shared fixture code selects `measured` on both mains, and `recovery` on the H723. A change
to the core, the safety and watchdog code, their smokes or the runner also selects the cases of the
`bench` image, and one to the files that hold the startup images' code selects `recovery` (hw_tests/D-68).

### Runs of a main with an aux

A pair is a target too: `h723+f411:spi`, `h723+f411:i2c` and `h723+s3-aux:i2c`, each a main, an aux and the bus between them
(hw_tests/D-19). It runs the cases of the group `aux`, and a main alone never does. The S3 aux has no case yet.

    python tools/hil.py run h723+f411:spi aux

- **Needs:** the aux's own entry in the inventory with its `device_id`, its console port, and an [ST-Link](#st-link) on the F411.
- **Locks:** the main's, the aux's, then the fixture's. A busy aux, a pending recovery of either board, a probe that
  doesn't reach the F411 or a declared supply ends the run before a build, with nothing changed.
- **The aux image** of the bus is built and written in every run, with its bootloader and its record. The run goes on only when
  the aux's boot line names that image and version. The report has it under `boards.aux`.
- **Afterwards** the main gets its normal firmware and layout back. The aux keeps the image that was tested: it has no saved
  layout (hw_tests/D-99). The run checks its boot line once more.
- **`--changed`** selects cases of the mains only. It names the pairs that a change concerns, to be run by their group.

### Run folders and reports

- Run folders sit beside the lock, in the primary checkout's
  `build/hil/<run-id>/`, so removing a worktree does not remove them. Retain
  the run folders referenced by the hardware log.
- The report holds every attempt and points to pytest output, JUnit XML, stack
  captures and bounded CLI transcripts.
- When a `save` fails, the bench `Device` reads `diag-info` and `diag-entries`
  before anything recovers the board. It appends them, with the failed
  command's envelope and its `diag` records, as one line of
  `save-failures.jsonl` beside the transcript.
- The summary line and drafted log row count the tests that passed only after
  a rerun; such a run still exits 0.
- For each case that failed or was rerun, the report and the end of the run give
  its runs, failures and reruns over the kept runs of that board kind.
  `python tools/hil.py reruns [h723] [--all]` lists them for all cases. A
  case that keeps needing reruns has a cause to look for.
- The runner copies its host CLI into the run folder's `host-cli/` and records
  its SHA-256, so a later host build cannot change the binary recovery uses. For
  the H723 it keeps the loader (`loader.bin`) beside the app the same way.
- **Register dump:** when an H723 no longer answers at the end of a run, the runner
  reads it over ST-Link before it restores the board: fault registers, reset
  flags, the loader's boot record with the last crash, then PC, LR, SP and PSR
  from a short halt. `swd-dump.json` holds them, and the report's `dump` the
  summary. Without a probe the run says so and goes on.

**Stack floor:** more than 1,024 free bytes for every task. The normal and
guarded S3 builds report stack marks through `task-stats`. Commit both maps in
the HIL stack baseline with their run IDs in the hardware log. An empty map
allows baseline collection and still applies the absolute floor. A seeded map
additionally allows a decrease of up to 256 bytes. On the H723, the boot that
confirms an OTA update leaves `core_cfg` at about 4,040 bytes free, below that
allowance. The runner therefore reboots the H723 after its OTA install, before it
tests a board that already runs the image, and before it reruns another case after
the recovery cases (hw_tests/D-60). The OTA case ends with a reboot for the same reason. After an
install of your own, reboot before reading the marks.

### Recovery record

A pending recovery record beside the lock (`bench-recovery.json`,
`bench-h723-recovery.json` for the H723) blocks every later run, direct bench
pytest, lend, `preflight` and every `bench_fw.py` image except `normal`. It
notes whether any write or test could have changed the board. Before
restoring, the runner sends DISARM; a latched fault does not block the
normal-image flash, whose reboot clears it.

The F411 of a [pair](#runs-of-a-main-with-an-aux) has a record of its own, `bench-f411-recovery.json`. It names the files of
the image that the run wrote. `recover` takes the mains first, and refuses the aux while its main is still pending, so that no link
drives the bus meanwhile. Then it checks the files' digests, writes all of them again over ST-Link and checks the boot line. `bench_fw.py
f411` still works with a pending record, for a repair by hand, but doesn't clear it.

If restoration fails, keep the board unloaded and run `python tools/hil.py recover`. It
restores each board that has a pending record, or only the target you name (`s3`, `h723`, `f411`). The printed command
also names the lock, for a run with an override. It:

- waits up to two minutes for the pytest process of a killed runner, which ends by itself but
  puts the layout back first, and refuses while that process still runs;
- refuses when the run folder is gone, or its `host-cli/` copy is missing or changed;
- revalidates the saved board and image, restores normal firmware and checks
  the layout;
- uses the layout recovery record one test left, if any, to remove only that
  test's known temporary instances and restore its settings. Reconcile any
  remaining edits using the printed test recovery instructions before retrying;
- brings a board back that the run left in its OTA case: it aborts an open upload, rolls the
  second image back or installs the case's own image over it, and confirms a pending one of
  its own. Then it writes the normal image, if the case ran on generic. The record names both
  images and their digests while the session with the case runs. Any other image is refused, and on
  the S3 any other slot. The H723's slot is only a bit that each install flips
  (multi_controller/D-140);
- clears the record without flashing when no write or test began and the board
  still runs its preflight app, slot and saved layout, and reports that normal
  firmware was not restored (the runner does the same).

The record's inventory digest covers what the run of that board depended on: `[bench]`, the board's own
entry, the wired harness that holds it with the entries of its other boards, and `[fixture]` if that harness uses it.
Notes don't count. An edit of anything else, such as a harness that isn't wired, leaves the run and its
recovery valid.

A recovery needs no [wiring confirmation](#wiring-confirmation) as long as USB reaches the board (hw_tests/D-52).

### H723 recovery

Use the printed recovery command for its board entry and lock. If CDC is
absent and the validated board has entered ROM DFU, recovery uses the DFU
serial derived from its saved UID. In two other states neither reaches the board:

- **Neither port is present.** The loader is holding, with a blink code other
  than the 1 s heartbeat (2 blinks: no valid app). It has no USB.
- **CDC enumerates but does not answer.** The app is running but not
  responding.

In either state `recover` goes on over [ST-Link](#st-link), when a write or test of
the run could have changed the board (hw_tests/D-61):

1. While the loader copies an app, for an install or a rollback, it has no USB either:
   `recover` waits up to 180 s for the end, and tries USB again. When the copy
   doesn't end, it stops and writes nothing.
2. It saves a register dump as `recovery-swd-dump.json`.
3. It writes the saved app, and the saved loader only when the board's own is missing
   or too old for the app. The app's first sector goes last, so a rescue that is cut
   short leaves an app the loader refuses: run it again.
4. It clears the loader's boot record. After three failed starts the loader would
   otherwise go on holding, also through a reset over SWD.
5. The usual checks of image, layout and disarm decide, as after any flash.

A board that answers with an error, or whose port another program has open, is not
rescued: `recover` stops and says so. Without a probe it stops too. Either way it keeps
the record. Then by hand:

1. Hold K1 for 2 s until the LED blinks fast and the board resets into ROM DFU.
2. If that does not reach ROM DFU, hold BOOT0 while pressing NRST.
3. Rerun the printed recovery command. It verifies the saved app, layout,
   settings and disarm before clearing the record.

With the [fixture on NRST](#h723-recovery-through-the-fixture)
(`reset_target` and `led` in the wired harness, NRST on `GP22`), the runner reaches ROM DFU
through a double NRST inside the loader's window. `recover` tries that before ST-Link. The pulse uses a wired
line, so it needs the harness's [confirmation](#wiring-confirmation). If that has ended, `recover` asks just
before the pulse, at a terminal; the yes counts for this recovery only. Without a terminal it sends none and goes
on over ST-Link; without a probe either, it keeps the record: confirm the harness and recover again. BOOT0 is
not wired, so without the fixture and ST-Link these states need the steps above by hand.

### S3 recovery by hand

If S3 recovery cannot finish, for example because a full `bench_fw.py normal`
flash moved the boot slot:

1. Flash normal firmware with `python tools/bench_fw.py normal` (the r8-xip
   image the runner uses; `--image generic` is the fallback). While the
   recovery record is pending, only these two images may be flashed.
2. Compare `drivelink-cli info`, `instances` and the settings with the run's
   `snapshot.json`. To restore them, copy the file and run
   `python host/test/aux_bus_bench.py --cli <cli> --endpoint serial://COM3 --restore <copy>`
   (it deletes the file it restores from).
3. Confirm the board is disarmed and that `drivelink-cli --endpoint serial://COM3 bench-crash`
   is refused (exit 5).
4. Only then delete `bench-recovery.json`, and record the manual recovery in
   the hardware log.

## Smoke scripts

- `firmware/test/uart_comm/smoke_protocol_firmware.py`: diag v4 and time v1 on
  the main firmware. It creates no instance.
- `firmware/test/uart_comm/smoke_core_firmware.py`: the core with mock
  instances, which it removes again. `--safe-mode` needs a
  `CONFIG_CORE_BENCH_CRASH=y` build; flash the normal firmware again
  afterwards. It takes `--port`, or `--uid` for a board whose USB port goes away
  at a reboot. It expects the S3 devkit; for another board pass `--baud` and
  `--identity`, as the HIL cases do from the board adapter. `--port
  tcp://HOST:PORT` runs it, and the three others that share these options, on
  vdev without pyserial.
- `firmware/test/uart_comm/smoke_safety_firmware.py`: arming, the command groups
  and the loop limits, with the same options. `--bench` adds BenchStall and
  BenchCrash, and `--wdt` a watchdog reset. What the crash record then holds
  differs by board: `--panic-cause`, `--watchdog-names-task`. `--no-crash` leaves
  out the BenchCrash, for a vdev with `--allow-crash`, which ends there.
- `firmware/test/uart_comm/smoke_h723_cdc.py --port COMn --uid <uid>`: the
  H723's CDC identity and 100 pings, under the H723 lock. `--reconnect`
  repeats it across a host-side bus reset.
- `host/test/hardware_smoke.py`: the core checks through the CLI. It refuses to
  run with pending edits, and restores the layout and rates it found.
- The module smokes (`motor_smoke.py`, `imu_smoke.py`, `capture_smoke.py`,
  `testgen_smoke.py`, `ota_smoke.py`, `loop_affinity_smoke.py`,
  `time_smoke.py`) are described in [host/README.md](../host/README.md). Every
  one restores the layout and settings it found.

## Link trial

`link_probe` (built with the host tests, `host/superbuild/build/windows-mingw/test/link_probe.exe`)
runs a [link trial](protocol/core.md#link-settings-and-trial) with `libdrivelink` and
prints what it found. A rate change needs no permission. A pin change drives the new TX
pin: **ask unless that pin is declared unconnected** ([approvals](#approvals)). Use normal firmware, disarmed, with nothing pending.

```
link_probe serial://COM3 --baud auto state                          # read only
link_probe serial://COM3 --baud auto trial 2000000 43 44            # confirmed
link_probe serial://COM3 --baud auto watch 115200 43 44             # left to revert, 30 s
link_probe serial://COM3 --baud auto watch 921600 17 18             # a bad pin: reverts after 120 s
link_probe serial://COM3 --baud auto trial 921600 43 44             # restore
```

- `trial` must end with `OUTCOME Confirmed` and the new `BAUD`; `watch` with
  `OUTCOME Unconfirmed`, then `OUTCOME Reverted` (a bad pin shows only
  `Reverted`).
- Afterwards `state` must show `RUNNING` and `NEXT` as `921600 43 44` and
  `TRIAL 0`, and the CLI must connect without `--baud`.
- If the board does not answer at any rate, reset it once: a trial never
  survives a reset.

## Bench builds

Use `python tools/bench_fw.py bench|normal|debug|ota-image [--image generic|r8-xip|r2-xip]`
(default `r8-xip`, which suits the N16R8 bench board; see
[development.md](development.md#guarded-bench-builds)), never an edited normal
sdkconfig. r2-xip needs a board with quad PSRAM: on the N16R8 it stops at boot.
Always restore `normal` afterwards and check that the board refuses bench
commands.

## Pins for real modules

- Actuator PWM 4 / DIR 5, encoder 6 / 7 (nothing attached; pull-ups keep the
  count at 0).
- `motor_smoke.py`'s pool and frequency checks use 1, 2, 6, 7, 10–18, 21,
  39–42 and 47. The bench's IMU runs used SDA 41 / SCL 42.
- Each module names its unit (MCPWM, PCNT and LEDC from 0; the smokes set
  them).
- Avoid the strapping pins 0, 3, 45, 46, which layout validation refuses as
  outputs (`PinUnsafeAtReset`; an encoder may use them), the example IMU's I2C
  8/9, and 38/48 (RGB LED on some boards).

## Stack rule

Every task keeps more than 1 KB free. Check the marks (`cli task-stats`) after
adding a task or a large buffer. `app_main`'s locals are large, so look at
`main` after adding anything it starts.

- **Stack sizes:** main 5632, core_cfg 6144, others 4096.
- **Deepest known use:** a full pool of actuators and encoders for `main`
  (2544 bytes free with six actuators at six PWM frequencies), an OTA and
  safety hold for `core_cfg` (2064 free) and `diag` (1628 free).
- There is no OTA or time task.

## Aux bench on the S3 main

<a id="auxiliary-controller-phase-7"></a>

The [open check](../plans/hardware-checks/s3-main-aux-pair.md) of this pair
uses two S3 devkits and jumpers: the normal DriveLink image on COM3 and the
[S3 aux image](../aux_controller/targets/esp32s3/README.md) on COM5. Record the
main and aux builds and the wiring. Flashing needs no question; **ask before every
wired case** ([approvals](#wired-runs)).

1. **Bare case.** Disconnect GPIO4–5 and GPIO10–15 on DriveLink and leave the
   driver supply off. Run
   `python host/test/aux_hil_bench.py --cli <cli> --case bare --out build/hil/bare`.
   It checks both bus layouts and captures the COM5 aux console.
   `--confirm-bare-board` allows a run without an interactive terminal, for an
   already confirmed disconnected board.
2. **Wiring.** Power down and verify continuity one line at a time in both
   directions, with no shorts between signals. Join GND, GPIO10 CS, GPIO11
   MOSI, GPIO12 SCLK, GPIO13 MISO, GPIO4 SDA and GPIO5 SCL between the boards.
   Leave the inter-board BOOT0 and reset unconnected. The aux uses GPIO1 PWM,
   GPIO2 DIR, GPIO6/7 encoder, GPIO8 servo PWM and GPIO14 driver enable. Keep
   the outputs unloaded.
3. **SPI.** Flash the COM5 SPI image; cases run at 10 MHz on the 1 kHz
   real-time loop.
4. **I2C on jumpers only.** Use a matched 100 kHz main and aux clock and a
   50 Hz loop. The stock runner and aux build assume 400 kHz on this main, so
   use the matching diagnostic build and runner settings and record both.
   Strap GPIO15/16 low for `0x28`, or GPIO15 high and GPIO16 low for `0x29`,
   sampled at aux boot.

Keep the harness connected when changing images. Use the board reset button
when the runner calls for an aux reset. Run one case at a time from a terminal,
with a new output directory for each case, address and repeat:

```powershell
python host/test/aux_hil_bench.py --cli <cli> --transport spi --case steady --out build/hil/spi-steady
python -m unittest discover -s host/test -p 'test_aux*bench.py'
```

| Cases | Procedure and evidence |
|---|---|
| `steady` | Both buses. Let the counters accumulate 10,000 clean exchanges after START. |
| `hello`, `reset`, `reject` | Both buses. Start with the active bus isolated for `hello` and `reject`. `reset` and `reject` need `--baseline <hello run>`. Retain HELLO's board ID and table hash, the explicit unit assignments, and the diagnostic tick captures and arguments. |
| `servo`, `watchdog` | Both buses. Use a digital pad probe for unloaded 50 Hz outputs. Record command pulses and the fallback after DISARM and watchdog in both servo modes (`--servo-mode hold_park`, `stop_pwm`). On SPI, verify PWM and enable stay off until explicit re-arm and a fresh command. |
| `link-loss`, `request-cut` | Both buses. Hold the stimulus while verifying the fault and interlock. For SPI request interruption, leave CS, SCLK and MISO connected. |
| `sda-held`, `sda-release`, `scl-held`, `i2c-abort` | I2C. Record held-line masks, diagnostic counts and cyclic recovery. For the missing-response trial (`i2c-abort`), hold the aux in reset and save its abort, clear and reopen counts. |
| `peer` | I2C. Poll the other address as absent for each strap. Retain the baseline counts and healthy node state across multiple reply windows. |
| `closed-loop` | [Disarmed closed loop](#disarmed-closed-loop) |
| `reversal`, `motor` | SPI. [Equipment-dependent checks](#equipment-dependent-aux-checks) |
| `agent`, `ros` (unloaded) | [Through the agent](#aux-cases-through-the-agent) |

### Aux cases through the agent

Use [WSL serial lending](#the-board-through-the-agent-wsl) to expose `bench`,
and return COM3 to Windows afterwards.

- **`agent`:** use the CLI through the agent with device `bench`. Write
  `remote.json` with the unwrapped `data` from `info` as `info`, `instances`
  as `instances`, and `diag-entries` with the link cut and after recovery as
  `cut_diagnostics` and `ready_diagnostics`. Do the cut while DriveLink is
  disarmed. The main device identity and the aux instances must agree with the
  serial run.
- **`ros`, unloaded, on SPI:** verify joint-state publication, zero velocity
  command and disarm on teardown.

### Disarmed closed loop

With both devkits bare, the harness verified and the driver supply off, ask before
the [wired run](#wired-runs), which uses the aux PWM/DIR and encoder pins above. Run
`aux_hil_bench.py --case closed-loop` per transport and stack size
(`--stack-bytes 4096`, then `--stack-bytes 3072`) with separate evidence
directories.

- SPI uses 10 MHz at 1 kHz. The I2C repeat uses a matched 100 kHz aux image and
  a 50 Hz loop. The packed full-telemetry reservation exceeds the half-period
  ARM budget at that rate.
- The case stays disarmed. It checks gain acknowledgement, changes the aux
  rate from 500 Hz to 1 kHz and basic telemetry to full, then verifies a clean
  window of at least 10,000 exchanges at zero duty.
- Use a normal DriveLink image. The runner reads main task stacks through
  `cli task-stats` and records COM5 timing while COM3 carries the test
  protocol. The link loop needs more than 1 KiB free. The aux's control ticks
  advance in the clean window with no new misses or timer errors.
- The runner restores the saved layout. Back up and restore the firmware
  images.

### Equipment-dependent aux checks

- **Digital fixture:** follow the
  [fixture check](../plans/hardware-checks/aux-fixture-timing.md)
  for raw capture and controlled faults. Capture cyclic and packed frames and
  the complete I2C HELLO, safe output and watchdog timing, the lost-zero
  reversal, clear clocks and STOP under each I2C fault, and a malformed reply
  before a healthy peer reply. Verify the fixture's timing and clean
  pass-through before fault injection.
- **400 kHz I2C retest**
  ([check](../plans/hardware-checks/s3-main-aux-i2c-400khz.md)):
  use external pull-ups.
- **Powered motor or ROS**
  ([powered check](../plans/hardware-checks/aux-powered-closed-loop.md)):
  use a current-limited supply, a secured unloaded motor and a hardware cutoff.
  Supply `--motor-settings <json>` with measured `counts_per_rev` after 4×
  decoding, `gear_ratio` and commissioned `vel_kp`, `vel_ki` and `pos_kp`. The
  standalone motor check allows zero position gain.
- **Powered ROS:** run the existing `host/test/ros_command_check.py` on WSL
  against `--device bench --joint aux_joint=hil_pid --velocity 1 --duty-cap 0.2
  --report <run>/remote.json`. Use its first-run procedure and record disarm
  during teardown.

### Evidence, review and restore

These hold for both mains.

- Each run writes `report.json` with the settings, verdict and evidence paths.
- For electrical cases the runner writes `wave-template.json`. Save the
  instrument export in the run directory and fill out its measurements in
  `wave.json`, with the export's relative name in `trace`. Until then the
  verdict stays pending. `python host/test/aux_hil_bench.py --review <run>`
  validates the added waveform without opening any serial port.
- For `reset` and `reject`, `transition.baseline.verdict` records the HELLO
  baseline's verdict; a device-complete baseline awaiting waveform evidence has
  verdict `pending`.
- The runner snapshots the original saved layout before editing. If it prints a
  recovery command, keep the driver supply off, return COM3 to Windows and
  recover the recorded device's protocol access with NVS preserved. Then run
  the printed `--restore` command.
- After the matrix, restore COM5 to its SPI image, verify both boards are
  disarmed or driving only their configured disarmed outputs, and record the
  actual runs in the [hardware log](../plans/hardware-log.md).

## STM32H723 bare-board checks

For the WeAct MiniSTM32H723 V1.2
([target README](../firmware/targets/stm32h723/README.md), with its
[LED codes](../firmware/targets/stm32h723/README.md#led-pe3--key-pc13)).

**Before each check:** keep the board unloaded and pinless with the drive
supply off, hold `bench-h723.lock` (`bench_fw.py` and the runner take it), and
record the layout, params and build. **Afterwards:** restore the normal image,
the original layout, params and the disarmed state, confirm `info` reports the
normal build, log the run and update the board's [`note`](#board-state).

### Flashing and ROM DFU

- **Programmer:** set `DRIVELINK_STM32_PROGRAMMER_CLI` (or pass `--programmer`)
  if `stm32.programmer` in the machine config and normal detection do not find
  it.
- **Target selection:** with a configured H723 inventory, plain
  `bench_fw.py h723` selects its matching ROM DFU serial or checks the running
  board's CDC UID before requesting DFU. An explicit `--port` selects the
  manual ROM DFU route. `--dry-run` checks the programmer location and prints
  the route without opening the port.
- **Option bytes:** read them with
  `python tools/bench_fw.py h723 --read-option-bytes`. **Never write
  them** (hw_tests/D-13). Expected defaults: `RDP=0xAA` (Level
  0), `TCM_AXI_SHARED=0x0` (64 KB ITCM / 320 KB AXI), `CPU_FREQ_BOOST=0x0`,
  `IWDG1_SW=0x1`, `BOOT_CM7_ADD0=0x8000000`, `BOOT_CM7_ADD1=0x1FF00000`.
- **Entering ROM DFU:** hold `BOOT0` while pressing `NRST`, or hold K1 (`PC13`)
  for at least 2 s (10 Hz `DfuArming` blink on `PE3`). K1 requests DFU in
  software; the loader jumps to `0x1FF09800` before it starts `IWDG1`, so the
  board stays in DFU past the ~4 s watchdog timeout.
- **Release `BOOT0` before `--start`,** so the loader's non-reset normalization
  reboot enters flash instead of re-entering ROM DFU.

| Command (`python tools/bench_fw.py h723 ...`) | Effect | Expect |
|---|---|---|
| `--erase --start` | From ROM DFU: writes loader and app, starts at `0x08000000` | 1 Hz heartbeat |
| `--app-only --erase --no-start`, then NRST | Erases sectors 1–7 only, keeps the sector-0 loader | 1 Hz heartbeat |
| `--loader-only --erase-all --start` | Wipes the chip, so sector 1 is blank | 2 blinks (`LoaderNoValidApp`) |
| `--via-port COMn` | From the running app: checks the MCU and WeAct identity, sends REBOOT_TO_LOADER, waits for exactly one ROM DFU device whose serial matches the CDC UID, and programs only that one | 1 Hz heartbeat |
| `--app-only --via-port COMn` | Updates the app over OTA | `PASS h723: updated over OTA, running confirmed in slot N`; `ota-status` shows the other logical slot, confirmed |
| `--app-only --via-port COMn --dfu` | Same route through ROM DFU | `ota-status` keeps the slot, no pending confirmation |

- **Loader and app pairing:** an app needs a loader of its boot ABI or a newer
  one
  ([rules](../firmware/targets/stm32h723/README.md#loader-and-app-pairing)).
  Over DFU `--app-only` first reads the loader descriptor at `0x08000400`,
  refuses a loader without one or with a lower ABI, and leaves the board in ROM
  DFU so that `python tools/bench_fw.py h723 --erase` can follow at once. An app
  that reaches an older loader anyway (over OTA, or written by another tool)
  holds on 15 blinks (`LoaderTooOld`) instead of resetting. After an OTA
  install, NRST rolls back to the previous app. Otherwise hold K1 for 2 s to
  enter ROM DFU and flash loader and app with `--erase`. Every loader from
  before boot ABI 1 needs that full flash once.
- **App descriptor format 1 to 2:** also needs one full `--erase` flash from ROM
  DFU ([why](../firmware/targets/stm32h723/README.md#host-link-usb-cdc-or-uart)).

### Startup-test images

`python tools/bench_fw.py h723 --app-only --erase --startup-test <mode>` from
ROM DFU, with the matching loader installed. Each mode builds in
`build/startup-<mode>/`. Flash the normal app afterwards, which clears the
injection marker, and check that it stays up without a USB host for at least
two IWDG windows.

With the fixture on NRST and the LED, the runner flashes and checks every mode
but `crash` itself: `run h723 recovery`
([cases](#h723-recovery-through-the-fixture)). `crash` is its `bench` image. Use
the steps here on a board without the fixture.

| Mode | What it does | Pass |
|---|---|---|
| `fault` | Usage fault at each start | 7 blinks; the loader stops after three attempts and holds |
| `hang` | Hangs at each start | 8 blinks (watchdog); the same hold |
| `selftest` | [NOR, KV and timer self-test](#nor-kv-and-timer-self-test) | 11 blinks |
| `starve` | Withholds one Link RX heartbeat | One IWDG reset, then a repeated 8-blink code naming `link_rx`; no second reset over two watchdog windows. 12 blinks: failed attribution |
| `late-start` | Delays setup by 6 s after its KV checkpoint | The loader holds after the third watchdog reset |
| `tim5-stall` | Pauses TIM5 once while SysTick continues | 8 blinks attributed to `tim5_clock`; no second reset over two watchdog windows. 12 blinks: failed attribution |
| `crash` | Adds BenchCrash and BenchStall | [Core, USB-loss and crash checks](#core-usb-loss-and-crash-checks), or `run h723 safety` |
| `variant` | The normal app with `+b` in its version, so its ELF differs | OTA candidate of the [recovery cases](#h723-recovery-through-the-fixture) |

From a hold: NRST starts another set of attempts, and a long K1 press enters
DFU. Use BOOT0 plus NRST if needed.

### NOR, KV and timer self-test

The LED shows a heartbeat during the run, then groups of blinks. Groups are
about a second apart, with a longer pause between reports. Digits are one group
per decimal digit; ten blinks mean zero.

| First group | Meaning | Following groups |
|---|---|---|
| 11 | Pass | 1 (mounted) or 2 (formatted), then the persisted boot counter's digits |
| 12 | Storage or timer-service failure | The stage, then the error digits |
| 13 | Timing failure | As for 11 |

- **Stages:** 1 init (error 100 and above is a NOR probe error), 2–6 scratch
  sector, 7–10 KV, 11 equal deadlines (error: armed × 100 + fired), 12 mutual
  cancel (error: 10 + calls).
- **Storage:** probes JEDEC and QE, erases and programs the first scratch sector
  and verifies the same pattern through single and quad reads.
- **Timing:** 10,000 1 kHz loop calls, 1,000 100 Hz timer callbacks and 10,000
  callbacks of a 500 µs timer, with no missed periods and lateness below one
  period on each path. Before that, every TIM5 slot Core left free is armed for
  one deadline (each fires once, one more is refused), and two callbacks at one
  deadline cancel each other (exactly one runs). TIM5 rollover is covered by the
  native `test_stm32_timer_service`: a wrap takes 71 minutes.
- **Boot counter:** require an increment of one on each boot, after NRST and
  after cycling USB power, and a format report only when first mounting
  genuinely blank media.
- **More readings:** a short K1 press toggles them, in microseconds. Marker 14
  is loop lateness, 15 timer callback lateness, 18 the 500 µs timer's lateness.
  Marker 16 introduces the three JEDEC bytes, each after a 17 marker and in
  decimal.
- To see the first format on blank NOR, flash the loader with
  `--loader-only --erase --no-start` and stay in DFU until the self-test image
  is on.
- If a prior crash is shown for the current boot, record its code before
  clearing it with NRST and restarting the test.

### Core, USB-loss and crash checks

<a id="m7a-cdc-and-startup-recovery"></a>
<a id="m7c-core-usb-loss-disarm-and-qualification"></a>

Use pinless types only (the mocks and `controller.cascade_pid`).

- **CDC:** run
  `python firmware/test/uart_comm/smoke_h723_cdc.py --port COMn --uid <uid>`
  (100 pings), then with `--reconnect` across a host-side bus reset. DTR stays
  clear. A partial request and any pending reply at the reset must not carry
  across it (`--leave-partial`). Status heartbeats and diag events between
  replies are expected and counted; any other unrequested frame fails the run.
- **Stacks and heap:** `drivelink-cli task-stats` lists `main`, `link_rx`,
  `link_tx`, `diag`, `timer`, `core_cfg`, `usb_service` and `watchdog`, then one
  `core_loop_N` per running loop. Every task keeps more than 1 KiB free. Record
  `heap-stats` (free, minimum, largest block) and check it again after a USB
  restart and after SAVE and REVERT.
- **Pinless conformance:**
  `python tools/hil.py run h723 core --only test_conformance_pinless`. Mock
  layouts must survive SAVE, reboot, REVERT and FACTORY_RESET as documented.
- **USB-loss DISARM (multi_controller/D-114):**
  1. Stage a mock actuator with `watchdog_ms` 1000 and a command group. Close
     any process holding `COMn` open, so Windows PnP does not veto
     `pnputil /disable-device` with a pending reboot.
  2. Ask first (multi_controller/D-73), then run `arm` and `pnputil`
     disable/enable back-to-back, so the detach completes inside the command
     watchdog window.
  3. After re-enumeration, STATUS shows disarmed, `last_disarm_reason`
     Watchdog, one `core.UsbLinkLost` record (code 264) and zero
     `WatchdogTimeout` (code 261), with no reset. A watchdog expiry would show
     `WatchdogTimeout` or a reset instead.
  4. If Windows sends neither a suspend nor a bus reset, stop and ask.
- **Time:** run `python tools/hil.py run h723 clock --long` and keep the
  raw reports. If it misses its criteria, stop and ask (multi_controller/D-77).
- **By the runner:** `run h723 safety` covers the next two checks
  (`test_core.py::test_smoke_safety_bench` and `test_loop_attribution`).
- **Crash identity:** flash `--startup-test crash` and trigger BenchCrash. On
  the next boot `drivelink-cli --json crash-record` gives the fault PC and the
  crashed image's ELF SHA. `python tools/jtag.py decode <file>` finds the
  matching ELF under `firmware/targets/stm32h723/build*` and prints the source
  line. It refuses a record whose ELF is not there.
- **Loop attribution:** on an unloaded, disarmed board with the `crash` image,
  add a priority-1 pinless loop and use `bench-stall` on it for longer than its
  supervision deadline. Expect one IWDG reset naming that loop in
  `crash-record`, then stable uptime.

### OTA install, power cuts and DFU recovery

<a id="m9a-loader-and-ota"></a>

Image A is the normal app in `firmware/targets/stm32h723/build/`, image B the
`crash` app in `build/startup-crash/`. Their ELF hashes differ, so either can be
the candidate; `ota-status` reports capacity `917504`. The loader LED shows
400 ms on and 100 ms off while it installs, and 100 ms on and 400 ms off while
it rolls back.

- **Install:** `drivelink-cli --endpoint COMn ota-upload <app.bin>` installs,
  runs and confirms. With `--no-confirm` the new app runs pending confirmation
  and ARM is refused (OtaPendingConfirm); NRST then rolls back to the earlier
  slot. With `--upload-only` STATUS shows Ready and ARM is refused (OtaActive)
  until `ota-abort`.
- **Power cuts** (unplug USB), one per run, each followed by reconnecting and
  `ota-status`:
  - shortly after the install pattern starts (the backup copy);
  - late in the install pattern (internal programming);
  - during the rollback pattern after a `--no-confirm` upload and NRST.

  Each next boot resumes the same pattern and ends on a verified image: the new
  image pending confirmation after an install, the old one confirmed after a
  rollback. Record which image runs each time.
- **DFU recovery:** with the running app confirmed (a pending one would roll
  back instead), run `drivelink-cli --endpoint COMn reboot-to-loader`, then
  erase only the app sectors:
  `STM32_Programmer_CLI -c port=USB1 sn=<DFU serial> -e [1 7]`. NRST: the loader
  holds at 2 blinks. Hold K1 for two seconds to enter ROM DFU and flash A with
  `--app-only --erase --start`. The loader adopts a DFU-flashed app without a
  rollback.
- **Loader checks still open:** standalone BOOT0
  recovery, `late-start` and `tim5-stall` (now [cases of the
  runner](#h723-recovery-through-the-fixture)), a reset during the NOR scratch
  erase, the NCS, WP# and HOLD# checks and a littlefs compaction run
  ([check](../plans/hardware-checks/h723-loader-hardware.md)).

### Package, reconnect window and recover while pending

<a id="m9b-package-and-bench-tools-over-ota"></a>

- **Package:** on Windows `python tools/validate.py --only fw-h723-package`
  writes `build/firmware-h723/drivelink-h723-firmware-<ver>/` with the loader,
  the app, `memory_map.json`, `flash_args.json`, `README.txt` and `SHA256SUMS`.
  It is a development package: it uses the shared test VID/PID and is not a
  release artifact.
- **Reconnect window:** note how long an install takes against the CLI's 90 s
  reconnect window.
- **Runner over OTA:** when the runner starts from a normal build of another
  commit, the report's image entry for `normal` shows `via: ota` and its slot,
  and `restore.slot` names the slot the board ended on.
- **Recover while pending:** after an upload with `--no-confirm`, the runner and
  `hil.py recover` refuse while the board waits for confirmation. Reset it with
  NRST so the loader rolls back, then recover. An upload that fails partway
  keeps the recovery record's slot; recover restores over OTA in whichever slot
  the board reports confirmed.

### H723 recovery through the fixture

<a id="m9c-fixture-driven-recovery"></a>

The RP2350 fixture resets the WeAct and reads its LED, so the install, rollback
and hold checks run as HIL cases. The board stays unloaded and pinless with the
drive supply off.

**Wiring,** once, with both boards unplugged. K1 and BOOT0 stay manual: both
are active-high and the fixture never drives 3.3 V onto a target pin.

| From | To | Notes |
|---|---|---|
| Pico `GP22` | WeAct NRST | Open-drain: the fixture pulls low or releases. `RESET_TARGET` target 2. |
| WeAct NRST | WeAct 3V3 through 4.7–10 kΩ | Holds NRST high while the Pico reboots, when its pads come up pulled down. |
| WeAct PE3 | Pico `GP26` through 330 Ω | The loader and app LED, active-high, read only. |
| WeAct GND | Pico GND | Common reference. |

**Inventory:** declare the two lines in the harness that holds the WeAct, in `bench.local.toml`. The
shared `[fixture]` table names the Pico as for the S3. Without them the
recovery cases report deferred.

```toml
[harness.fixture]
wired = true

[harness.fixture.h723]
reset_target = 2
led = 26
```

**Run** `python tools/hil.py run h723 recovery`, with the harness [confirmed](#wiring-confirmation). It builds
image B (the `variant` mode) and the [startup-test
images](#startup-test-images) and runs these cases
in order, after those of any other group in the run:

| Case | Check |
|---|---|
| `h723_fixture_qual` | An NRST pulse resets the uptime and a 5 s trace decodes as the heartbeat. Run it alone first with `--only qual`. |
| `install_reset[early, middle, late]` | A calibration install of B times the install pattern, then an NRST at 15, 50 and 85 % of it. The next boot shows the install pattern again, the app reports `OtaLoaderResumed`, and B runs pending confirmation. |
| `unconfirmed_rollback`, `rollback_reset[early, late]` | B uploaded with `--no-confirm`, one NRST starts the rollback, and a second NRST at 20 or 65 % of it. A runs confirmed in its earlier slot. |
| `erased_app_hold` | App sectors erased over ROM DFU, NRST: 2 blinks and no CDC port. Two NRSTs 0.8 s apart, the second after the 0.5 s window, leave the loader holding with no ROM DFU device. A double NRST (two pulses 0.2 s apart) brings the loader into ROM DFU (multi_controller/D-150) and DFU restores A. |
| `startup_hold[fault, hang, late-start]` | The image over DFU; after the third failed start the LED shows 7 blinks (usage fault) or 8 (watchdog). One NRST shows the window and holds again; for `hang` the hold returns at least 8 s after the window, which proves the three watchdog-length starts ran (a `fault` start is too short to see on the LED). `late-start` answers for a few seconds in each start and holds on 8 blinks, again at least 24 s after the window. The double NRST reaches ROM DFU and DFU restores A. |
| `startup_watchdog[starve, tim5-stall]` | The image over DFU: one watchdog reset, a crash record that names `link_rx` or `tim5_clock` and this image, 8 blinks on the LED, and no second reset over two watchdog windows. DFU restores A. |
| `startup_selftest` | The image over DFU: the LED reports a [pass](#nor-kv-and-timer-self-test) with the storage mounted. After one NRST the boot counter is one higher. A failure names its stage and error. DFU restores A. |
| `install_time_capacity` | B padded to about 4 KB under the 896 KiB app capacity. The install time from the LED and the confirm are recorded against the CLI's 90 s reconnect window; a longer time is recorded, not failed. |

- Each case saves its LED traces (`led-NN-*.json`) with its evidence and ends
  with A running confirmed. The harness brings A back from whatever a failed
  check left (a hold, ROM DFU, a startup image, B pending or A in the other slot), so one failure
  does not fail the cases after it.
- If a run stops with the loader holding (a blink code and no CDC port),
  `python tools/hil.py recover h723` sends the double NRST itself when the
  wired harness has the two lines, the LED shows a loader blink code within 45 s and the harness is
  [confirmed](#h723-recovery), then restores A over ROM DFU. A board still installing or rolling back shows
  no blink code and gets no pulse. `late-start` answers now and then until it
  holds, about half a minute after its start: if the recovery meets it there and
  fails, run it again.
- **By hand:** a real USB power cut during an install (the brown-out case),
  standalone BOOT0 recovery, the K1 hold into ROM DFU, and the open loader
  checks ([power cut](../plans/hardware-checks/h723-install-power-cut.md),
  [loader](../plans/hardware-checks/h723-loader-hardware.md)).

## STM32F411 aux Black Pill

The WeAct Black Pill (STM32F411CEU6, 25 MHz crystal) runs the aux controller
over SPI2 or I2C2, one link per image (aux_controller/D-20,
[target README](../aux_controller/targets/stm32f411/README.md#the-images)). On its own it is bare: USB only, no driver supply or motor. As the H723's aux it is
wired to the [aux harness](#h723-main-with-an-aux).

- **Inventory:** a `[boards.<name>]` entry with `kind = "f411"` and
  `flash = "dfu"`, its UID as `device_id`, and optionally `dfu_serial` (12 hex
  characters). Selected as a board, its equipment tags are `["bare"]` only. As
  an aux, a harness names it in the lines of a main, and its CDC port is the aux
  console.
- **Entering ROM DFU:** hold `BOOT0`, press and release `NRST`, then release
  `BOOT0`. The board has no software DFU request. AN2606 lists 25 MHz among the
  crystals its USB DFU accepts, but the bootloader measures the crystal against
  the HSI, so detection can be unreliable at some frequencies. If the DFU
  device does not enumerate, note it in the hardware log.

**Flash** with `python tools/bench_fw.py f411`, over [ST-Link](#st-link). It builds,
writes and verifies each part, then starts the bootloader, which checks the app and
starts it. `--dfu` does the same over ROM DFU, with the board in DFU first:

| Part | Address |
|---|---|
| Bootloader of the image's bus (`drivelink_f411_boot_spi.bin` or `drivelink_f411_boot_i2c.bin`) | `0x08000000` |
| Installed-image record, made from the app (aux_controller/D-25) | `0x08008000` |
| App `drivelink_f411_app.bin` | `0x0800C000` |

| Option | Effect |
|---|---|
| `--image spi` (default), `i2c` (400 kHz), `i2c_100khz` | The link, each built in its own folder (`build/`, `build/i2c/`, `build/i2c-100khz/`). The script refuses a folder whose stamp names another link |
| `--no-record` | Writes an erased record, so the bootloader holds (reason NoRecord) |
| `--app-only` | Writes the app alone. The bootloader then holds BadImage unless the record on the board still matches |
| `--erase-bootloader` | Only erases the bootloader (sectors 0–1), for the [recovery case](#f411-recovery-case). Nothing starts until a recovery or a full flash |
| `--startup-test hang` | The IWDG test image from `build/startup-hang/`, or with `--image i2c` the one with the I2C bootloader from `build/startup-hang-i2c/`. It stops feeding the watchdog after its third heartbeat (about 3 s after boot), so the board resets at least a second later and the CDC port drops and comes back, over and over. It starts no aux link. Restore the normal image afterwards |
| `--dfu` | The ROM DFU route. `--serial` and `--port` belong to it |
| `--dry-run` | Prints the route |

- **Device check with `--dfu`:** it selects the DFU device by serial (`--serial`, else the
  inventory entry's `dfu_serial` or the serial its UID gives) and refuses one
  that belongs to an H723 entry. Before writing it reads the chip's device ID
  and refuses anything but `0x431` (STM32F411), with or without an inventory.
- **In a run of `aux_hil_bench.py`** its prompts name `--dfu`: the script holds the
  H723's lock, which the search for a probe needs too (hw_tests/D-62).
- **Flashing on the harness:** while the F411 is wired to the H723, flash it
  only with the H723 on a layout without `link.aux`, so SPI2 (PB12–PB15), I2C1
  (PB8/PB9) and PD10 are idle. In ROM DFU the bootloader also listens as a
  target on SPI2 (PB12–PB15) and on I2C2 (PB10/PB3, address 0x39), as well as
  on USART1, USART2, I2C1, I2C3, SPI1 and SPI3 (AN2606 Rev 71, Table 84), so
  traffic on the harness could reach it. PD10 idle leaves NRST to the board's
  pull-up.
- **Console:** after the start the board enumerates as a CDC port,
  `0x1209:0x000F`. Opening it prints the identity line (version, build ID, UID
  and `dfu_serial`) and the boot line (board, transport, node id, straps, on an
  I2C image the clock `i2c_hz`, session id, link state, then the bootloader's
  handoff: the reset flags it read, `window`, `requested`, `installed`,
  `sha_us` and its version). A heartbeat follows each second and the aux stats
  lines every 5 s
  ([target README](../aux_controller/targets/stm32f411/README.md#console)); the
  PC13 LED blinks once a second. With no main clocking SPI2 the `aux link:` line
  shows no good cycles. An F411 reset drops the port; it comes back under the
  same serial.

## RP2350 HIL fixture and harness v1

A Raspberry Pi Pico 2 (`RP2350A`, [fixture/README.md](../fixture/README.md))
speaking [Fixture Protocol v4](../fixture/docs/protocol.md) over USB CDC
(`1209:0011`, unique 16-hex serial). It is never used as an SWD `debugprobe`
(multi_controller/D-39).

- **Flash:** `python tools/bench_fw.py fixture --serial <16-hex serial>` builds
  and flashes `fixture/build/drivelink_fixture.uf2` with `picotool` over
  PICOBOOT USB (`2E8A:000F`, bound automatically to `WINUSB` on Windows), under
  its own `fixture.lock`. `--via-port COMx` reboots a running v4 fixture into
  BOOTSEL first and verifies that the CDC board matches the serial. A v3 or v2
  fixture, which the host refuses, needs BOOTSEL entered on the Pico.
- **Reset lines:** `GP18`/`GP19` (S3 main `EN`/`GPIO0`) and `GP20`/`GP21` (aux
  `EN`/`GPIO0`) initialize Hi-Z with pulls disabled and only toggle low ↔ Hi-Z;
  they never drive 3.3 V. **Ask before toggling a board's reset or boot
  line** (`EN`, `GPIO0`, the H723's NRST) outside an approved run
  ([approvals](#approvals)). For a fixture-driven reset, acquire the target's `bench.lock` before
  `fixture.lock` and use the reset line that the wired harness declares: the S3 main
  or the WeAct H723 (NRST on `GP22`, target 2, LED read on `GP26`).
- **Harness v1:** every signal and reset line carries a 330 Ω series resistor
  and there is a common GND. The resistors limit current if a GPIO is
  accidentally configured as an output and drives against the other board.

| Role | Board pin | Pico 2 GPIO |
|---|---|---|
| Self-qual (`loop_tx0/1` → `loop_rx0/1`) | — | `GP0/1` → `GP2/3` |
| `en`, `boot` (main S3) | `EN`, `GPIO0` | `GP18`, `GP19` (open-drain) |
| `en`, `boot` (aux S3) | Aux `EN`, `GPIO0` | `GP20`, `GP21` (open-drain) |
| `pwm`, `dir`, `servo` (S3) | `39`, `40`, `16` | `GP6`, `GP7`, `GP8` (capture 0–2) |
| `enc_a`, `enc_b` (S3) | `17`, `18` | `GP9`, `GP10` (quadrature out) |
| `imu_sda`, `imu_scl` (S3), reserved | `8`, `9` | `GP12`, `GP13` (I2C target) |
| `uart_tx`, `uart_rx` (S3), reserved | `47`, `21` | `GP17`, `GP16` (`UART0`) |
| `h723_nrst`, `h723_led` | WeAct NRST, PE3 | `GP22` (open-drain), `GP26` (read) |
| H723 `pwm`, `dir`, `servo`, `pwm_b` | `PD14`, `PC2`, `PA3`, `PD15` | `GP4`, `GP5`, `GP11`, `GP27` (`pio2` capture 4–7) |
| H723 `enc_a`, `enc_b` | `PE9`, `PA9` | `GP14`, `GP15` (`pio1` quad out, `target_id=2`) |

**Planned lines** (F411 NRST, the aux bus and others) and their levels are in
[fixture/README.md](../fixture/README.md#planned-lines), with what the firmware does on each pin until then.

## H723 main with an aux

The WeAct H723 runs `bus.spi`, `bus.i2c` and `link.aux` with the S3 aux devkit
or the F411 Black Pill (aux_controller/D-12).

**Rules for a wired harness ([approvals](#approvals)):**

- The board stays unloaded with the motor and driver supply off. The script holds
  the locks of the H723 and of the aux ([locks](#setup-and-locks)).
- Ask before every rewiring and every wired case. Flashing needs no question. Never
  write option bytes.
- Rewire with the power off, and check each line for continuity, with no shorts
  between signals.
- Keep the S3 aux powered whenever it is wired: an unpowered S3 clamps the
  lines.

### Running a case

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --aux <f411|s3-aux> --transport <spi|i2c> --case <case> --out build/hil/<new directory>
```

- The script takes the H723's port, device id, aux console, bus units and reset
  line from the inventory; `--endpoint`, `--device-id` and `--aux-console` are
  refused with `--main h723`.
- **SPI** runs at 10 MHz on the 1 kHz loop. **I2C** runs at 400 kHz on the
  100 Hz loop, or with `--i2c-hz 100000` on the 50 Hz loop and the `i2c_100khz`
  aux image.
- `link.aux` drives PD10 open-drain and only holds it released. When a case asks
  for an aux reset, press the aux's button (S3 EN, F411 NRST). For `i2c-abort`,
  hold it across a few transfers.
- [Evidence, review and restore](#evidence-review-and-restore) work as on the S3
  main. The printed recovery command names the H723 by its inventory entry. The I2C
  recovery report also records `bus_errors` and `unit_resets`; SPI
  reports include `dma_errors`.

| Case | Bus | Extra options and needs |
|---|---|---|
| `bare` | both, no `--transport` | Run before wiring, with PB8, PB9, PB12–PB15 and PD10 checked unconnected. Checks both bus layouts |
| `steady`, `hello`, `link-loss`, `request-cut`, `watchdog` | both | |
| `reset`, `reject` | both | `--baseline <hello run>` |
| `sda-held`, `sda-release`, `scl-held`, `i2c-abort` | I2C | |
| `peer` | I2C | `--node <strap address>`; the F411 needs `--skip-malformed` |
| `closed-loop` | SPI, or I2C with `--i2c-hz 100000` | `--stack-bytes 4096` (default) or `3072`; [motor roles](#motor-roles) wired. Follows the [disarmed procedure](#disarmed-closed-loop) and its pass criteria |
| `motor` | SPI | `--motor-settings <settings.json>`; motor roles wired |
| `boot`, `hold` | both | F411 aux: [bootloader cases](#f411-bootloader-cases) |
| `update` | both | F411 aux: `--image <app .bin>`; see the [update case](#f411-update-case) |
| `recover` | both | F411 aux: `--boot-image <bootloader .bin> --image <app .bin>`; see the [recovery case](#f411-recovery-case) |
| `pair` | I2C at 400 kHz | F411 and S3 aux: [two aux on one bus](#two-aux-on-one-i2c-bus) |

### With the S3 aux

<a id="m11-h723-main-with-the-s3-aux"></a>

1. Build the H723 app, the CLI and three aux images, each in its own directory;
   run the `idf.py` lines from `aux_controller/targets/esp32s3`:

   ```powershell
   python tools/validate.py --only fw-h723
   idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.defaults build
   idf.py -B build/i2c -D SDKCONFIG=build/i2c/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c" build
   idf.py -B build/i2c_100khz -D SDKCONFIG=build/i2c_100khz/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz" build
   ```

2. Run `bare` before any wiring.
3. With power off, wire the harness and check it. Fit the two 2 kΩ pull-ups and
   strap aux GPIO15 and GPIO16 low (address 0x28).

   | WeAct H723 | S3 aux devkit | Signal |
   |---|---|---|
   | PB12 | GPIO10 | SPI CS0 (GPIO) |
   | PB15 | GPIO11 | SPI MOSI |
   | PB13 | GPIO12 | SPI SCLK |
   | PB14 | GPIO13 | SPI MISO |
   | PB9 | GPIO4 | I2C SDA, 2 kΩ to 3V3 |
   | PB8 | GPIO5 | I2C SCL, 2 kΩ to 3V3 |
   | PD10 | EN | Aux reset, open-drain |
   | GND | GND | Reference |

4. In `bench.local.toml`, set `wired = true` for the harness with these lines (`[harness.b]` in
   [bench.example.toml](bench.example.toml)) and `wired = false` for every other one that holds the
   H723. The scripts need that too, and it ends the [confirmation](#wiring-confirmation) of the harness that
   you took off. `[boards.s3-aux]` names the aux console and its I2C address, and
   `[harness.b.h723.aux.s3-aux.roles]` the H723's pins.
5. Run the cases with `--aux s3-aux`, starting with `steady` on each bus.

### Motor roles

`closed-loop` and `motor` (aux_controller/D-10) need four more lines. Ask before
wiring them, with power off, and check each for continuity. The H723 never
drives them.

| WeAct H723 (input) | S3 aux | F411 aux | Signal |
|---|---|---|---|
| PD0 | GPIO1 | PA6 (TIM3 CH1) | Aux motor PWM |
| PD1 | GPIO2 | PA5 | Aux motor DIR |
| PE7 | GPIO6 | PB6 (TIM4 CH1) | Aux encoder A |
| PE8 | GPIO7 | PB7 (TIM4 CH2) | Aux encoder B |

- With the F411, fit a 10 kΩ pull-down to GND on each of the four lines: the
  Black Pill has none.
- Declare the H723 pins as `motor_roles` of the aux they go to (`[harness.a.h723.aux.f411.motor_roles]` in
  [bench.example.toml](bench.example.toml)), on pins of no other line. Both
  cases are refused until all four are declared, and the report records them as
  `motor_roles`.
- After the run, with the layout restored and the aux channels closed, the
  script asks you to confirm with a meter that the four pins read low.

### With the F411 aux on SPI

<a id="m11-h723-main-with-the-f411-aux"></a>

The F411 takes the S3 aux's place on the H723's SPI2 lines and its reset line;
the S3 aux keeps its I2C wires (PB8/PB9).

1. With the H723's aux buses idle
   ([why](#stm32f411-aux-black-pill)), build and flash the F411:
   `python tools/validate.py --only aux-f411`, then
   `python tools/bench_fw.py f411`.
2. Run `bare` before rewiring.
3. With power off, move these lines from the S3 aux to the F411 and check them:

   | WeAct H723 | F411 Black Pill | Signal |
   |---|---|---|
   | PB12 | PB12 | SPI NSS |
   | PB13 | PB13 | SPI SCK |
   | PB14 | PB14 | SPI MISO (F411 output) |
   | PB15 | PB15 | SPI MOSI |
   | PD10 | NRST | Aux reset, open-drain |
   | GND | GND | Reference |

4. In `bench.local.toml`, wire the harness that gives these lines to the F411: `[harness.a.h723.aux.f411.roles]`
   in [bench.example.toml](bench.example.toml).
5. With `--aux f411`, run `steady`, `hello`, `reset`, `watchdog`, `link-loss` and `closed-loop`
   (4096 B).

With `--aux f411`, `aux_hil_bench.py --main h723`:

- reads the aux console on the F411's CDC port, found from its UID serial, and
  finds it again after each aux reset;
- sends the F411's pins and timers in CONFIGURE (motor PA6/PA5 on TIM3, encoder
  PB6/PB7 on TIM4, servo PA8 on TIM1, unwired) and expects the F411 in HELLO;
- names the F411 pins in its wiring prompts and records them in the report
  (`aux_board`);
- reads the `aux link:`, `aux control:` and `aux driver:` lines. On SPI the
  driver line counts `transfers`, `nss_falls`, `not_armed`, `rx_overrun`,
  `dma_err`, `spi_err`, `no_edge` and `reply_busy`. It has no `stale_reply`: the
  F411 swaps the newest reply in between exchanges (aux_controller/D-17).

`reject`, `request-cut` ([check](../plans/hardware-checks/f411-aux-timing.md)) and
`motor` ([check](../plans/hardware-checks/aux-powered-closed-loop.md)) on the F411
are deferred.

### With the F411 aux on I2C

<a id="m11-f411-aux-on-i2c"></a>

The F411 runs the link on I2C2 (PB10 SCL, PB3 SDA; aux_controller/D-18 to
aux_controller/D-22) on the H723's I2C1 lines, beside the S3 aux.

1. With the H723 on a layout without `link.aux`, build and flash the 400 kHz
   image: `python tools/validate.py --only aux-f411`, then
   `python tools/bench_fw.py f411 --image i2c`. The console's boot line reads
   `transport=i2c node_id=0x30 straps=0x0 i2c_hz=400000`.
2. With power off, add these lines beside the S3 aux, keeping the F411's SPI
   wires and its reset line:

   | WeAct H723 | F411 Black Pill | Signal |
   |---|---|---|
   | PB8 | PB10 | I2C SCL (2 kΩ to 3V3, shared with S3 GPIO5) |
   | PB9 | PB3 | I2C SDA (2 kΩ to 3V3, shared with S3 GPIO4) |
   | PD10 | NRST | Aux reset, open-drain |
   | GND | GND | Reference |

3. Run the cases: `bare` before that wiring, then `steady`, `sda-held`, `sda-release`,
   `scl-held` and `i2c-abort`.
4. At 100 kHz, flash `bench_fw.py f411 --image i2c_100khz` (aux buses idle) and
   run `steady` and the four recovery cases with `--i2c-hz 100000`. Then flash
   the 400 kHz image again.
5. For each strap setting, run `peer --node <address> --skip-malformed`
   (aux_controller/D-21). Its absent address is the next strap address.

- **Straps:** the F411 answers at 0x30 plus PB0 (+1) and PB1 (+2): 0x30 with
  both open, a jumper to 3V3 for each, set with the power off. The ROM
  bootloader's 0x39 and the S3's 0x28/0x29 are clear of them.
- The script takes the F411 at 0x30 by default (`--node` 0x30–0x33) and checks
  the boot line against the node and `--i2c-hz` before the run. The S3 stays on
  the bus, not configured on the main.
- **Driver line on I2C:** `requests`, `partial`, `rx_overflow`, `rx_overrun`,
  `bus_release`, `berr`, `arlo`, `ovr`, `resets`, `start_fallback` and
  `reply_busy`. On a clean bus `resets` grows by one per exchange (the target
  resets I2C2 after each of its transfers, aux_controller/D-18) and only
  `requests` with it. `steady` fails if `partial`, `rx_overflow`, `rx_overrun`,
  `bus_release`, `berr`, `arlo`, `ovr` or `start_fallback` grow. `bus_release`
  counts the 20 ms stuck-bus release (aux_controller/D-19).

### F411 bootloader cases

<a id="m11-f411-bootloader"></a>

The F411 starts from its own
[bootloader](../aux_controller/targets/stm32f411/README.md#the-bootloader)
(sectors 0–1), one per bus. Wiring and rules are those of the SPI and I2C
sections above; flash with the aux buses idle. A board that holds in its
bootloader blinks its LED but enumerates no CDC port; ST-Link and ROM DFU (BOOT0)
still reach it, and a full `bench_fw.py f411` restores it.

Run both cases on each bus, with its image:

- **`boot`** asks for a power cycle and then an NRST press. After each it reads
  the app's boot line, checks the handoff (power-up: PORRSTF and no window; NRST
  alone: PINRSTF and the 200 ms window), and waits for `link.aux` to reach
  cyclic again. It does not trigger a software reset or an IWDG reset: the
  `--startup-test hang` image shows the IWDG one by hand.
- **`hold`** asks for `bench_fw.py f411 --dfu --no-record`, waits for `link.aux` to
  report `program = 1` with `AuxInBootloader` raised, checks the link stays down
  and ARM is refused, then asks for a full flash and checks the app's HELLO
  clears it. The events must carry a `BootloaderHold` record with the NoRecord
  reason (3).

### F411 update case

`update` (aux_controller 10b1) has the host update the F411 through the H723
([aux updates](protocol/aux-update.md)). Wiring and rules are those of the SPI
and I2C sections above. On I2C the S3 aux must sit on the bus as for
[`pair`](#two-aux-on-one-i2c-bus); it must lose no cycle.

Flash the F411 with the bootloader and app of the run's bus first, then:

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --aux f411 --transport spi --case update --image <spi app .bin> --refused-image <i2c app .bin> --out <new dir>
```

- **It checks** that `--refused-image` (another bus or clock) is refused with the
  app left alone; a full update to the new app's cyclic link, with its time and
  rate, no loop overrun and over 1 KB of free stack; the CLI killed at 30%, ARM
  refused, and the same command going on from there; an NRST pulse during the
  erase, after which the same command starts over and finishes; and one during
  the transfer, which ends in `link_lost` with the aux held in its bootloader
  until a new update recovers it.
- **Both NRST pulses** are yours: press the F411's NRST as soon as
  `PRESS NRST NOW` appears. Too late, and the run is pending: repeat it. The
  proof of the first is one more aux restart than a full update has.
- **`--hung`** asks for the `hang` image of the run's bus first (`bench_fw.py f411
  --dfu --image spi|i2c --startup-test hang`) and only updates that hung app, through
  the NRST line.

### F411 recovery case

`recover` (aux_controller Phase 11) erases the F411's bootloader and has the host
write it back [through the ROM bootloader](protocol/aux-update.md#recovery).
Wiring and rules are those of the SPI and I2C sections above, plus:

- **`boot0`:** the case sets the bus's `boot0` to the role `aux_boot0`, a free
  pin that stays unconnected and is checked with a meter. You hold the F411's
  BOOT0 button in its place (aux_controller/D-48).
- **I2C:** the S3 aux sits on the bus as for [`pair`](#two-aux-on-one-i2c-bus),
  with one more wire, from its own role `aux_nrst` to its EN. It is held in
  reset during a recovery. Without its `nrst` the main refuses one.
- **The erase** over DFU is asked for before the test layout is set up: on an
  active aux bus the F411's ROM may answer there instead of on USB.
- **USB:** once the bootloader is erased, power the F411 through a cable without
  data wires. With a USB host connected its ROM answers there and not on the bus.
  A charger on a data cable isn't safe either: a fast charger signals on D+ and
  D−, and with one the ROM often didn't answer on SPI. The last prompt asks for
  the data cable back.

| WeAct H723 | Goes to | Role |
|---|---|---|
| PD5 | nothing | `aux_boot0` of the F411 |
| PE15 | S3 aux EN | `aux_nrst` of the S3 aux |

Declare both in the `roles` of their aux ([bench.example.toml](bench.example.toml)), and flash the F411 in full with the run's bus first. Then:

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --aux f411 --transport spi --case recover --boot-image <drivelink_f411_boot_spi.bin> --image <spi app .bin> --out <new dir>
```

- **It checks**, in order: an update can't reach the erased F411; a recovery with
  BOOT0 not held ends in the error `rom`; one cut off after the erase keeps ARM
  refused, `boot0` high and the S3 aux in reset until it is aborted; a whole
  recovery brings the bootloader back and the untouched app starts, with its time
  and rate, no loop overrun and over 1 KB of free stack; an update then installs
  `--image`. After each failure the S3 aux is cyclic again.
- **The button:** hold BOOT0 before Enter and release it as soon as
  `RELEASE BOOT0 NOW` appears. Held to the end, the F411 starts its ROM again and
  the run is pending: repeat it.
- **If a run stops halfway** the F411 has no bootloader: a full
  `bench_fw.py f411` restores it.

### Two aux on one I2C bus

<a id="m11-two-aux-on-one-i2c-bus"></a>

The `pair` case (aux_controller/D-22) runs the F411 and the S3 aux on the H723's
one `bus.i2c` at 400 kHz on the 100 Hz loop: the F411 at its node with PD10 as
its reset, the S3 at the `node` of its entry with none, each with a servo on its own unwired
pin (F411 PA8, S3 GPIO8). The wiring is the I2C table above, with the S3 on its
I2C image at 0x28 and the F411 at 0x30. It is harness A of
[bench.example.toml](bench.example.toml), which has a table of lines for each
aux, and the case runs with `--aux f411`.

In order, it checks:

1. **Both cyclic:** 10,000 exchanges on each node with no lost cycles, no
   `BusOverloaded`, no H723 overrun, and both consoles' driver counters clean
   (the F411's as in `steady`; the S3's `start_fallback`, `timeout_reloads`,
   `busy_timeouts`, `leftover`, `tx_empty` and `rx_overflow`).
2. **The bus budget:** the report records each node's automatic timeout and the
   packed estimate it allows; the waveform gives each node's measured exchange
   time (`f411_exchange_us`, `peer_exchange_us`), and their sum must fit half
   the loop period.
3. **Exchange starts:** `start_fallback` stays put on both aux, and each node's
   reply age stays within one loop period.
4. **Stuck bus with both on it:** the `sda-held` then the `scl-held` prompts;
   `BusRecovered` and a reopen each time, both nodes back to cyclic, no
   `BusFault` left.
5. **Partial read:** hold the F411's NRST across a few transfers (the S3 node
   loses no cycles), then the S3's EN (the F411 node loses none), then tap SDA
   to GND a few times during traffic. A tap counts only in the F411's read
   phase, so the script asks for more taps, up to three rounds, until the F411's
   `partial` has grown; if it never does, the run is left pending. Both return
   to cyclic with no malformed reply over the next 500 exchanges each.

A captured mid-reply cut needs the
[digital fixture](../plans/hardware-checks/f411-aux-timing.md).

## H723 UART host link

<a id="m14-h723-uart-host-link"></a>

The WeAct H723's UART host link (multi_controller/D-169) runs on PD8 TX / PD9 RX
(USART3) through the main S3 devkit's CH343 port (COM3) while the fixture holds
the S3's EN low, so the S3 stays off the line.

**Rules:** the H723 stays unloaded with the motor and driver supply off; hold
the shared lock. The H723 drives PD8 and the fixture drives the S3's EN: **ask
before every run** ([approvals](#wired-runs)). Flashing needs no question. The fixture releases EN whenever the
script exits, so never run it where nobody can answer.

1. Build the H723 app, the CLI and `link_probe`:
   `python tools/validate.py --only fw-h723 host-win`.
2. Flash the normal image (`bench_fw.py h723`) and check it on USB (COM10 on
   this PC).
3. With power off, fit three jumpers and check each for continuity:

   | WeAct H723 | S3 devkit header | Signal |
   |---|---|---|
   | PD8 | GPIO43 | H723 TX → CH343 RXD |
   | PD9 | GPIO44 | CH343 TXD → H723 RX |
   | GND | GND | Reference |

4. Declare `[boards.h723.uart_link]` in `bench.local.toml` (the commented block
   in [bench.example.toml](bench.example.toml)) with the CH343's port.
5. Run the steps:

   ```powershell
   python host/test/h723_uart_bench.py --confirm-pins --steps b2,b3,b4,b7 --out C:\hil\state\m14-bench-<date>
   python host/test/h723_uart_bench.py --confirm-pins --steps b5 --baseline <normal app .bin> --candidate <candidate .bin>
   python host/test/h723_uart_bench.py --confirm-pins --steps b6,b8
   ```

6. Remove the jumpers, take `[boards.h723.uart_link]` out of the inventory and
   leave the H723 on the confirmed USB link with its saved layout, disarmed. The
   report is `h723-uart-bench.json` in `--out`.

**How it keeps the line safe:** `h723_uart_bench.py` holds the H723 and S3 board
locks and the fixture lock, and holds the S3's EN low for the whole run. The
S3's own UART0 pins are high-impedance while EN is low, so only the H723 drives
the CH343's RXD. The S3's GPIO43 (U0TXD) and the H723's PD8 share one net, so
each run starts and ends on the H723's confirmed USB link: the UART steps first
switch it to the UART, and at the end, pass or fail, the script returns it to
USB before EN is released. If that fails, the script stops and asks you to
remove the PD8/PD9 jumpers first.

| Step | Check |
|---|---|
| `b2` | An unconfirmed USB→UART switch reverts to USB with `LinkReverted`; a confirmed one (`link_probe --transport uart --follow serial://COM3`) sticks |
| `b3` | GET_INFO says `uart`; `time_smoke.py` passes idle and with traffic |
| `b4` | Every link rate confirms and survives a reboot; an unconfirmed one reverts in 30 s |
| `b5` | `ota_smoke.py` over the UART |
| `b6` | The K1 recovery gesture. The script asks you to hold K1, press and release RESET, and release K1 within 1.5 s (the LED blinks at 2 Hz). Unconfirmed, the board returns to the UART after 120 s; confirmed on USB, USB becomes the confirmed link |
| `b7` | Every task keeps more than 1 KiB of stack; the heap is recorded |
| `b8` | USB is the confirmed link; after EN is released (the locks still held), the S3 answers on COM3 again |
