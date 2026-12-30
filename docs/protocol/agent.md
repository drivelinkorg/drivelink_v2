# Agent protocol v4

`drivelink-agent` owns the serial ports of one or more devices on a Linux host
(the robot's Pi, or WSL on the PC) and lets several clients share each device
over TCP. This file is the contract between the agent and its clients
(`libdrivelink`'s agent client, and through it the CLI, the GUI and the ROS
plugin). For service configuration and ownership, see the
[agent README](../../host/agent/README.md).

The version covers the TCP protocol. mDNS/DNS-SD discovery ("Discovery" below)
is outside it: a change to discovery alone doesn't bump the version.

## Connection

- TCP, one connection per device. The agent listens on `127.0.0.1:47620` by
  default; listening on another address is opt-in in its config.
- Every frame uses the device framing ([framing.md](framing.md)), with the
  agent's own `MAX_PAYLOAD` of 1024.
- The client's first frame must be an `agent_command` Hello (below).
  - An `agent_command` with a version byte other than 4 is answered with the
    version refusal and closed; any other first frame closes the connection
    without a reply.
  - Bytes that never form a valid frame are discarded, so a client that sends
    no Hello within the hello timeout (5 s) is closed.
  - Nothing from a device reaches a client before its Hello is accepted.
- After an accepted Hello the connection is one of:
  - a **lobby** (the Hello named no device): only `agent_command` is allowed,
    any other frame closes it;
  - a **device connection**: it carries that device's frames, rewritten as
    "Routing on a device connection" says.
- On a device connection the agent sends, right after the Hello answer and
  before any device frame: the History event chunks (at least one), then one
  ClockModel event.
- The agent closes a device connection when the device goes offline or the
  agent shuts down, after sending a Closing event when it can (it waits at
  most 1 s for the event to drain).

| Limit | Value | Beyond it |
|---|---|---|
| Accepted connections | 64 | Hello answers `NoMemory/Capacity` |
| Connections including those before their Hello | 128 | the new connection is closed at once |
| Connections per device | 16 | Hello answers `NoMemory/Capacity` |
| Forwarded requests in flight per connection | 32, DISARM excepted | answered `Busy/None` (a diag query: result Busy) |
| Core requests at a device at a time | 4, DISARM excepted | the next ones wait in the agent ("Requests to the device") |
| Diag queries in flight per device | 96 | answered with result Busy |
| Replies a connection is behind on | 4 MiB | the connection is closed |
| Stream frames queued for a connection | 256 KiB | further stream frames are dropped |

## Agent messages

All three MSG_TYPEs are agent-only ([registry.md](registry.md)); the agent
never forwards them to a device. Version byte `4` is the agent protocol
version, independent of core (15), time (1) and diag (4). Strings are
`length u8 | bytes` (no terminator); integers are little-endian; `f64` is an
IEEE 754 binary64, little-endian.

| MSG_TYPE | Name | Payload |
|---|---|---|
| 0x30 | `agent_command` | `version u8 \| seq u8 \| op u8 \| body` |
| 0x70 | `agent_response` | `version u8 \| seq u8 \| op u8 \| result u8 \| detail u8 \| body` |
| 0xF0 | `agent_event` | `version u8 \| event u8 \| body` |

`result` and `detail` use the core `Result` and `Detail` enums. A response
echoes the command's `seq` and `op`. Refused responses have an empty body,
except the version refusal below. An unknown op is answered
`InvalidArgument/Unsupported`; a body of the wrong length
`InvalidArgument/None`.

| Op (`AgentOp`) | Allowed on | Request body | Answer body |
|---|---|---|---|
| Hello 1 | first frame only | below | below |
| ListDevices 2 | lobby, device | empty | `count u8 \| count * record` |
| LeaseTake 3 | device | empty | empty |
| LeaseRelease 4 | device | empty | empty |
| ClientList 5 | device | empty | `count u8 \| count * client` |
| TimePing 6 | lobby, device | empty | `agent_us u64` |

An op on a connection it is not allowed on is answered
`InvalidArgument/WrongState`.

| Event (`AgentEvent`) | Body |
|---|---|
| Closing 1 | `reason u8` (`AgentCloseReason`: DeviceOffline 1, Shutdown 2) |
| Lease 2 | `holder_id u16 \| holder_name str8 \| holder_kind u8 \| previous_id u16 \| reason u8` |
| ClockModel 3 | the device's clock model (below), 69 bytes |
| History 4 | `last u8 \| count u8 \| count * entry` |

### Hello (op 1)

Request body: `core_version u8 | token str8 | device str8 | client_name str8 |
client_kind u8`.

- `core_version` is the core protocol version the client speaks.
- `token` is 1..128 bytes, compared in constant time with the agent's token.
- `device` is empty (lobby), a device alias, or a device ID as 2–32 lowercase hex
  digits (the GET_INFO id). An alias never looks like a device id. An ID names
  the one online port whose device has it; the port a moved device left keeps
  its ID while offline, and is chosen only when no online port has it.
- `client_name` is 0..32 bytes chosen by the client (for example
  `drivelink-cli`), shown to other clients in ClientList and as the lease
  holder's name.
- `client_kind` is what the client is (`AgentClientKind`: Other 0, Gui 1,
  Cli 2, Ros 3), shown with its name. The CLI sends Cli, the GUI Gui and
  `drivelink_hardware` Ros; the GUI shows a Ros holder as "ROS is driving".
  It is a label for people, not an authorisation: the lease rules are the
  same for every kind. A larger value is answered `InvalidArgument/None`.

The agent checks, in this order, and answers the first failure:

| Check | Result / detail | Body |
|---|---|---|
| The command's `version` byte is 4 and `core_version` is the agent's core version | `InvalidArgument/AgentVersion` | `agent_version u8 \| core_version u8` (what the agent speaks) |
| The token matches | `InvalidArgument/BadToken` | empty |
| The agent has room for another client (64) | `NoMemory/Capacity` | empty |
| The device names a configured alias or a known device id | `NotFound/UnknownDevice` | empty |
| No two online ports have the device id named (use an alias then) | `InvalidArgument/DuplicateRef` | empty |
| That device is online | `Busy/DeviceOffline` | empty |
| That device has fewer than 16 connections | `NoMemory/Capacity` | empty |

On a version refusal the response's own version byte is still 4. The refusal
body's layout is the same in every agent version, so a client of any version
can read what the agent speaks. After any refusal the agent closes the
connection once the response is sent. A second Hello on an accepted
connection is answered `InvalidArgument/WrongState` and changes nothing.

Accepted body: `client_id u16 | kind u8 | record`, where `kind` is 0 for a
lobby and 1 for a device connection; `record` is present only for a device
connection and is a device record (below). `client_id` identifies the
connection: it is never 0 and never the id of another open connection (ids
are reused after 65535 connections).

### ListDevices (op 2)

Answer: `count u8 | count * record`, in config order.

Device record: `alias str8 | online u8 | id_len u8 | device_id bytes | name str8 |
endpoint str8 | clients u8 | holder_id u16 | holder_name str8 | holder_kind u8`.

- `online` is 1 once the agent has opened the port and read GET_INFO, until the
  link fails.
- `device_id` and `name` are the last ones read from the device. Zero ID
  length means the agent has never read the ID. A known ID has 1–16 bytes,
  including when the device is offline. The agent rereads them on connect, on a
  device Boot, and after an accepted SET_NAME, REVERT or FACTORY_RESET.
- `endpoint` is the device's configured endpoint (`serial:///dev/...`, or
  `tcp://...` for vdev).
- `clients` counts the device connections to it (at most 16).
- `holder_id` is the lease holder's `client_id`, 0 when nobody holds it, and
  `holder_name` its `client_name` (empty when nobody holds it), `holder_kind`
  its `client_kind` (0 when nobody holds it).

### ClientList (op 5)

Answer: `count u8 | count * client`, the device connections of this
connection's device in `client_id` order. Client: `client_id u16 | name str8 |
kind u8 | holder u8` (`kind` its `client_kind`; `holder` 1 for the lease
holder).

### TimePing (op 6)

Answer: `agent_us u64`, the agent's monotonic clock in microseconds when it
read the ping. A client fits its own clock to the agent's from these answers
(see "Time").

### Lease (op 3, op 4 and event 2)

One client of a device at a time holds its lease. Rules are under "The
lease".

- **LeaseTake (3)** preempts: if another client holds the lease, it is
  revoked and the agent disarms the device and clears the old holder's command
  groups first. The answer comes once the caller holds the lease: Ok.
  - The holder taking again is answered Ok at once and changes nothing.
  - A Take while a lease is ending (after a release or a disconnect) waits for
    that end and is then granted.
  - A Take while another client's Take is already waiting is answered
    `Busy/None`.
  - A handoff takes up to about four of the agent's request timeouts (DISARM,
    a repeated DISARM, the CLEARs with their wait for a place at the device, a
    DISARM repeated during them; 12 s by default) when the device does not
    answer; libdrivelink waits 15 s.
  - A client that gave up waiting may still be granted the lease later (the
    Lease event says so); closing the connection ends it.
- **LeaseRelease (4)** gives the lease up: Ok at once, then the agent disarms
  and clears as on a revocation. A client that does not hold it is answered
  `InvalidArgument/WrongState`.
- **Lease event (2)** goes to every connection of the device whenever the
  holder changes: `holder_id`, `holder_name` and `holder_kind` (0, empty
  and 0: nobody), `previous_id` (0: nobody) and `reason` (`LeaseChange`:
  Taken 1, Released 2, Disconnected 3).
  - A client whose own id is `previous_id` has lost the lease. With reason
    Released it gave the lease up itself: only the holder can release it.
  - During a Take two events are sent when there was a holder: first the
    revocation (holder 0, reason Taken), then the grant (the new holder,
    previous 0, reason Taken).

### ClockModel (event 3)

The agent's fit of the device's clock to the agent's monotonic clock:
`flags u8 | device_reference_us u64 | host_reference_us u64 | span_us u64 |
age_us u64 | samples u32 | slope f64 | residual_us f64 | min_rtt_us f64 |
max_rtt_us f64` (69 bytes). Flags: bit 0 `offset_valid`, bit 1 `drift_valid`,
the others 0. Fields are those of libdrivelink's `ClockModel`
([time.md](time.md)); `host_reference_us` is in the agent's monotonic clock and
`age_us` is the model's age when the agent sent it. Sent after the History on
connect, and to every connection of the device when the agent's model has
changed (its time pings change it, and a device Boot makes it invalid); the
agent checks for a change every 500 ms.

With `offset_valid` set, `slope` is finite and above 0, and the residual and
round-trip times are finite and not negative. A client refuses any other model.

### History (event 4)

The agent keeps, per device, the most recent entries (256 by default, the
config's `history_size`, 16..4096) for the agent's lifetime, across device
reconnects. A new device connection receives them all, oldest first, in
History events of at most the frame limit, `last` = 1 on the final one; an
empty history is one event with `count` 0.

Entry: `kind u8 | unix_ms u64 | len u8 | body[len]`, with `unix_ms` the
agent's system clock when it recorded the entry.

| Kind (`HistoryKind`) | Body |
|---|---|
| DiagEvent 1 | the `diag_event` payload as the device sent it |
| Arm 2 | `state u8 \| last_disarm_reason u8`, a change of the status stream's arm state |
| Lease 3 | a Lease event body |
| Online 4 | `id_len u8 \| device_id bytes`, length 1–16 |
| Offline 5 | empty |

## The lease

- **Holder only:** `ARM` (system op 2), `CMD_CONFIG`, `CMD_CLEAR` and
  command-group frames. Anyone else is answered `Busy/LeaseRequired`; their
  command frames are dropped and counted.
- **DISARM** (fast path 0x03 or system op 3) is forwarded from every client at
  once, always on the fast path. Only if the agent's link cannot take another
  DISARM (ordinary requests fill its queue and a DISARM is already in flight)
  does one wait, at most one per connection, and those waiting go out as one
  DISARM when the one in flight completes.
- **Exclusive operations** need either the lease, or a device
  - whose lease nobody holds,
  - with no handoff running, and
  - that its last status frame showed not armed. Before the first status frame
    after an open or a Boot the device counts as disarmed: the agent disarmed
    it on open, and a Boot leaves it disarmed.

  Otherwise they are answered `Busy/LeaseRequired`.

  | Family | Ops |
  |---|---|
  | System | SAVE, REVERT, FACTORY_RESET, REBOOT, REBOOT_TO_LOADER, EXIT_SAFE_MODE, SET_NAME, LINK_CONFIRM, BenchStall and BenchCrash (test builds only) |
  | Layout | ADD_INSTANCE, REMOVE_INSTANCE, SET_LABEL, DISCARD_PENDING |
  | Capture | CONFIG, ARM, ABORT, TRIGGER |
  | Testgen | START, STOP |
  | Action | RUN |
  | OTA | BEGIN, WRITE, FINISH, ABORT, CONFIRM |
  | AuxUpdate | BEGIN, RECOVER, WRITE, FINISH, ABORT |

  Any op of the layout, capture, testgen, action, OTA and AuxUpdate families
  that neither this table nor the next bullet names needs the lease too.

- **Open to every client:** every read (GET_INFO, describe, param GET and
  GET_PENDING, LIST, capture STATUS and READ, testgen STATUS, OTA STATUS,
  AuxUpdate STATUS, diag queries), param SET (live or staged), ACK_FAULT, diag CLEAR and the
  subscription-group ops.
- **The end of a lease** (LeaseRelease, a LeaseTake by another client, or the
  holder's connection closing): the agent stops forwarding the old holder's
  holder-only frames at once, sends DISARM on the fast path, and when that
  completes (answered or not) clears the old holder's command groups. A CLEAR
  that fails leaves the slot reserved; the agent retries it every 2 s. A Take
  is granted only after that DISARM and the CLEARs have completed.
- **ARM after a handoff:** while a command slot of an earlier holder is still
  configured on the device, the holder's ARM is answered `Busy/None` without
  reaching the device (that group would count towards ARM).
- **An ARM in flight** when a lease ends is followed, once it completes, by
  another DISARM, and the CLEARs wait for it. Whenever the status stream shows
  the device armed while nobody holds the lease, the agent sends DISARM again
  (one at a time). A Take waiting for a handoff is granted only once that
  DISARM has completed too.
- A Take when nobody holds the lease sends no DISARM. The lease survives a
  device Boot (the device is disarmed and has lost its groups); it ends when
  the device goes offline, because every connection is closed.

## Routing on a device connection

Frames from the client:

| Frame | What the agent does |
|---|---|
| `core_command` 0x01 | Checks the core header (a wrong version is answered as a device would: seq 0, family and op 0xFF, `InvalidArgument/None`). Then the lease rules, then the group rules below; everything else is forwarded on the device's link with a new `seq`, and the reply is sent back with the client's `seq`. |
| `disarm` 0x03 | Always forwarded at once on the fast path; the reply goes back with the client's `seq`. |
| `diag_query` 0x23 | Forwarded with a new `seq`, the reply sent back with the client's. |
| `time_request` 0x02 | Dropped and counted. The agent alone pings the device; clients ping the agent (TimePing). |
| command group 0xA0–0xBF | From the holder, for one of its command groups: sent with the device slot's channel (payload unchanged). Otherwise dropped and counted. |
| `agent_command` 0x30 | The ops above; Hello is refused as above. |
| anything else | Dropped and counted. |

When the device does not answer, the client gets no reply either and its own
timeout applies; a mutation stays uncertain, as on a direct link.

**Requests to the device.** A device queues few core commands and refuses the
next one with `Busy/StagingBusy`, whoever sent it. So the agent keeps at most 4 at
a device and lets the others wait. The waiting clients take turns, one request
each; one client's requests keep their order, and the agent's own (such as the
CLEARs of a client that left) go first. DISARM never waits here, and diag queries
don't use the device's command queue. The agent doesn't repeat a client's read whose
reply is lost: the client does.

A waiting request that has become stale is withdrawn: the device never sees it, so
its outcome is certain.

| Withdrawn when | Which | Answer |
|---|---|---|
| a DISARM passes it, from any client or the agent's own (such as at the end of a lease) | ARM | `Busy/DisarmRaced`, as the device answers an ARM that a DISARM overtook ([core.md](core.md#arm)); like there, a client never repeats it by itself |
| the client's lease ends | `CMD_CONFIG`, `CMD_CLEAR` | `Busy/LeaseRequired` |
| its turn comes and the lease rules no longer allow it | ARM, `CMD_CONFIG`, `CMD_CLEAR`, exclusive operations | `Busy/LeaseRequired`; an ARM while an earlier holder's command group remains: `Busy/None` |
| the device reboots | all | `Busy/None` |
| it has waited for the agent's request timeout | all | `Busy/None` |
| its connection closes | all | none |

The agent logs its counts of dropped frames, by cause and only when there are
any: a client's when its connection closes, a device's when it goes offline or
the agent stops.

Frames from the device:

| Frame | Goes to |
|---|---|
| `status_stream` 0x80, `diag_event` 0xC0, `core_event` 0xC1 | every device connection |
| subscription groups 0x81–0x9F | the client that owns the group, on its own channel (below), if the epoch is current |
| replies 0x41, 0x63 | the client whose request it answers |
| `time_response` 0x42 | nobody |

### Groups

Group ids are device resources; the agent gives each client its own view.

- A client sees subscription ids 0..S-1 and command ids 0..C-1, where S and C
  are the device's pool sizes (`limits.sub_groups`, `limits.cmd_groups`).
- A CONFIG (`SUB_CONFIG`, or the holder's `CMD_CONFIG`) on a client id with no
  device slot takes the lowest device slot of that kind no client owns; with
  none left it is answered `InvalidArgument/Capacity` (the same answer as an
  id out of range). A refused CONFIG on a newly taken slot gives the slot
  back. The agent rewrites the group id in requests and the channel in
  replies, so the client sees `channel = 0x81 + its id` (subscriptions) or
  `0xA0 + its id` (commands).
- `SUB_ENABLE` on a client id with no slot is answered
  `InvalidArgument/UnknownRef`, as for an unconfigured slot. A CLEAR on one is
  answered Ok with the last epoch that client saw for that id (0 if none), as
  clearing an empty slot is on a device. An accepted CLEAR frees the slot.
- `LIST` answers with the client's own view: its slots of both kinds with
  their device configuration (group id rewritten), every other id empty
  (flags 0, loop 0xFF, divider 1, n 0, the last epoch the client saw). Pages
  follow the device rule in [core.md](core.md), "Group".
- A stream frame from a device subscription slot goes only to its owner, and
  only when its epoch equals the epoch of the owner's last accepted mutation
  of that slot. Other frames are dropped and counted. A command frame keeps
  the epoch the client put in it; the device refuses a stale one.
- When a client disconnects or loses the lease, the agent clears its slots of
  that kind on the device (subscriptions on disconnect, command groups when
  the lease ends). A slot whose CLEAR fails is not handed out again until a
  later CLEAR succeeds.
- On a device Boot every slot is free again (the device lost its groups) and
  the agent reads the pool sizes again, which are settings that a boot applies;
  clients learn of the Boot from the diag Boot event, as on a direct link.

## Time

- The agent alone pings the device (time protocol, [time.md](time.md)) and
  fits its clock: the ClockModel event.
- A client fits its own monotonic clock to the agent's from TimePing answers,
  as it would fit a device: each answer is one sample with the agent's time as
  both device receive and transmit time.
- The client composes the two fits into device time to its own clock: valid
  only while both are, slopes multiplied, residuals and round trips added.
  Mapped timestamps therefore keep working for clients on the agent's host and
  on another one.

## Device lifecycle

- The agent opens each configured device and retries a failed or lost one every
  2 s, without affecting the others. Serial devices default to `"baud": "auto"`,
  trying the last known rate first and then the firmware rates; once open, the
  agent remembers the detected rate as its next hint.
- On every open, before it accepts clients for that device, the agent:
  1. reads GET_INFO (a core version other than its own keeps the device
     offline, with a log line);
  2. sends DISARM;
  3. clears every configured subscription and command group, so nothing left by
     an earlier owner keeps streaming or commanding.
- If this device was already online before and reconnects with the same
  `device_id` and `link_trial_ms > 0`, the agent confirms the trial
  (`LINK_CONFIRM`) after the DISARM, before re-exposing the device; a first connect does not
  auto-confirm (clients may confirm it through the exclusive `LINK_CONFIRM` op).
- When a device boots on a link that stays open, the agent reads GET_INFO again.
  Another core version takes the device offline, with a log line.
- When a device has sent nothing for 3 s, the agent sends it a time ping. No
  answer within the request timeout counts as a failed link.
- When the link fails, the device goes offline: its connections get a Closing
  event (DeviceOffline) and are closed; the lobby shows it offline. History
  records Online and Offline.
- When the agent shuts down it closes every connection (Closing, Shutdown) and
  sends DISARM to every online device at once, so a device that does not answer
  delays neither the others nor the Closing events. It waits at most 10 s.

## Discovery

An agent that listens on a LAN address advertises itself over mDNS/DNS-SD
(RFC 6762, RFC 6763) so the GUI's Agent tab can list it. IPv4 only. The
records are built and parsed in `libdrivelink`
([discovery.hpp](../../host/libdrivelink/include/drivelink/discovery.hpp));
the agent's responder is `host/agent/src/mdns.cpp`.

- **When.** Only when the bind address is not loopback and the config's
  `advertise` is on (the default). Bound to a specific address, the agent
  advertises that address on the interface holding it; bound to `0.0.0.0` or
  `::`, on every up, multicast-capable, non-loopback IPv4 interface, each
  answering with its own address. Interfaces are scanned again every 10 s, so
  an agent started before DHCP finishes advertises once it has an address.
  If UDP port 5353 cannot be opened, the agent says so on stderr and serves
  TCP as usual.
- **Names.** Service type `_drivelink._tcp.local.`. Instance: the config's
  `name` (1..63 bytes of UTF-8, no `.` and no control characters), by default
  the host name's first label. Target host `drivelink-<hostname>.local.`, the
  agent's own name, so it never clashes with records another responder (such
  as avahi) publishes for the host.
- **Records.** PTR `_drivelink._tcp.local.` → the instance; SRV (priority 0,
  weight 0, the agent's TCP port, the target host); TXT; A (the interface's
  address). TTLs: 120 s for SRV and A, 4500 s for PTR and TXT. SRV, TXT and A
  carry the cache-flush bit.
- **TXT.** `txtvers=1`, `proto=<agent protocol version>` (4), `version=<the
  DriveLink version>`. Nothing about the devices: listing them needs the token
  (ListDevices). A client shows an agent whose `proto` differs as incompatible.
- **Answers.** A PTR question for the service (or for
  `_services._dns-sd._udp.local.`) is answered with the PTR and, as additional
  records, SRV, TXT and A; SRV, TXT and A questions are answered directly. A
  question with the unicast-response bit gets a unicast answer; a query from a
  port other than 5353 gets a legacy unicast answer that echoes its id and
  question with TTLs capped at 10 s; anything else is answered by multicast,
  at most once a second per record set and interface. The agent announces
  twice, 1 s apart, when it starts advertising on an interface, and sends
  goodbyes (TTL 0) when it stops or shuts down. Name-conflict probing is not
  done.
- **Browsing.** A client sends a PTR question for the service with the
  unicast-response bit from an ephemeral port on every interface and collects
  answers for a window (the CLI: `agent-browse --timeout-ms`, 1500 ms by
  default; the GUI: 1 s rounds while the Agent tab is shown, backing off from
  1 s to 60 s). The address to connect to is the answer's source address when
  it is one of the A records, else the first A record.
