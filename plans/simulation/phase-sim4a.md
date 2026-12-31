# SIM4a — The device's command link in vdev

[Roadmap](roadmap.md#sim4a) · Design [§9](design.md#the-devices-own-link-and-reporter) · Decisions D-34, D-59 to D-61 ·
[Fault probes](audit-simulation.md#fault-probes) PR-4 and PR-5.

One part, no board. No file that a device image builds changes: the only edits below `firmware/components/` are in
`core_os/backend/native/`. **Size:** about 3,400 lines (*estimate*), moved code included, one PR.

## Files

| File | Holds |
|---|---|
| `host/vdev/src/link_port.*` | `ByteTransport` over TCP and PTY. A TCP client gets a connection token of its own; a PTY is a permanent link |
| `host/vdev/src/frame_faults.*` | The `drop-*`, `stall` and `stats` scenarios, on frames between socket and `Link`. Pure logic |
| `host/vdev/src/core_link_platform_*` | Settings and hooks of `CoreLink`: identity, `--allow-crash`, crash, ROM loader |
| `host/vdev/src/reporter.*` | vdev's present diagnostics reporter, moved. SIM4b deletes it |
| `host/vdev/src/main.cpp` | Options, scenarios and the restart |

## Steps

### 1. Native hooks and tests of `CoreLink`

- `core_os/backend/native`: a wrapper around the body of a periodic task chosen by name, and a handler for `reboot()`. Without them
  nothing changes.
- The test transport of `test_core_safety.cpp` moves to a shared header.
- **Tests:** a full queue is answered and counted; a reply and an event are retried while the TX pool is full, and counted once given up; every
  status flag, the loops and the disarm reason; capture and test generator events; a DISARM that overtakes an ARM, fast and as an ordinary command;
  a command of a closed connection; a reboot only after its reply was delivered; the end of a link trial.

### 2. Transport and frame faults

- Socket I/O stays on vdev's main thread. The link's workers read and write bounded buffers; a full one gives `WouldBlock`.
- A new client becomes the connection once the link has taken in what the old one sent and `core_cfg` has finished its command.
- The frame faults pass every byte on unchanged, noise included, except the frames that a scenario loses.
- **Tests** in `host_tests`: each action's count, frames split at every byte, noise, a stale partial frame.

### 3. vdev on `Link` and `CoreLink`

- Dispatch, status, events and time answers of `Server` and `Peer` go.
- **Reboot:** the handler throws, the wrapper around `core_cfg` catches it, and the main thread rebuilds link and core.
- **`slow N`:** the wrapper holds `core_cfg` until the oldest waiting command is N ms old.
- Scenarios that read state of the config task (`stats`) run on that task, between two passes.
- `reboot-to-loader` is accepted, and vdev exits with a code of its own (D-59).

### 4. USB loss of the H723

When the running link is USB over TCP, a lost client disarms at once and reports `core.UsbLinkLost` (D-60). **Test:** HIL suite on vdev or
`host-integration`, armed, with a watchdog longer than the test waits.

### 5. Proofs

`host/test/hil/test_core_link.py`, for vdev only: a full queue is refused with `Busy/StagingBusy`, and status carries the flag for unsaved
changes. Catalog entries for PR-4 and PR-5 name a native and a vdev test each (D-61).

### 6. Documents

vdev README, `host/CLAUDE.md`, native backend README, duplication baseline, notes for SIM4b, SIM5 and SIM9.

## What changes in vdev's behavior

- `slow`: status, events and streams wait with the commands, diagnostic queries don't. The ninth waiting command gets `Busy/StagingBusy`; before,
  the fifth closed the connection.
- Commands behind a REBOOT are lost. Before, they got `Busy/StagingBusy`.
- Queued commands of a closed connection don't run.
- Capture and test generator events are lost without a client. Before, they waited for one.
- A REBOOT whose reply nobody reads on a PTY is cancelled after about 1 s instead of 2 s.
- `reboot-to-loader` is accepted.

## Gate

Affected CI jobs. No bench run. The PTY parts run on Linux only, so in CI.

## Exit criteria

- PR-4 and PR-5 each fail a native and a vdev test, repeated by the catalog.
- Every option and scenario works as before, or its change is in the vdev README.
- All host, GUI, agent, ROS and HIL tests pass without a looser assertion. The one that changes on purpose is the refusal of
  `reboot-to-loader` (D-59). The PR lists the eight tests that use `slow` with what changed for each.
- A search finds no second status or time encoder.
