# Agent rules

See the [README](README.md) and the
[wire contract](../../docs/protocol/agent.md).

## Threads and routing

- Nothing from a device reaches a connection before its Hello is accepted;
  refuse, then close.
- One agent thread owns sockets, routing and group maps. Session completions
  and frames come to it through the dispatcher, guarded by the device's link
  and map generations.
- Never close a connection inline while iterating clients.
- Never wait for a device's reply on the agent thread, shutdown included.
- Keep routing, the group map, LIST, the lease, request pacing, device lookup and
  history pure (`groups.cpp`, `lease.cpp`, `pacer.hpp`, `lookup.cpp`, `history.cpp`)
  with unit tests.
- Send core requests through `Device::submit`, never straight to the Session: the
  device's command queue is short. Only DISARM and the Session's own services go past it.
  Withdraw what waits when a lease end, a Boot or a closed connection makes it stale.
- Agent clients ping the agent, never the device, and compose its ClockModel.

## Safety and the lease

- **DISARM** from any client goes out at once on the fast path. It waits,
  bounded, only when the Session cannot admit it.
- **ARM, CMD_CONFIG/CMD_CLEAR and command frames** reach a device only from
  the lease holder.
- **Exclusive operations** reach it only from the holder, or while nobody
  holds the lease and the device is not armed.
- **A lease end**, in this order: stops the old holder at once, DISARMs,
  clears its command groups (an ARM still in flight gets another DISARM
  first), then grants a waiting Take once no DISARM is pending. ARM waits
  while an earlier holder's command slot remains.
- **Shutdown** DISARMs every online device at once and waits for them within a
  fixed budget below the service's `TimeoutStopSec`.
- **On every device open:** GET_INFO, DISARM, clear all groups, then accept
  clients.

## Discovery

The mDNS responder (`mdns.cpp`, own thread):

- answers only from fixed settings and never touches a device, a client or
  the lease;
- advertises only on LAN binds;
- never throws while parsing a received packet.
