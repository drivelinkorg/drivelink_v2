# libdrivelink rules

See the [README](README.md) for the callers' contract.

## Boundaries

- `libdrivelink` is C++23 without Qt/ROS/firmware dependencies. The public
  namespace is `drivelink`; protocol code is `drivelink::protocol`. Asio is
  private.
- Dependencies stay version/SHA256-pinned; never edit vendored source.
- Discover module types, values and actions from the device, never a compiled
  module table. Generated constants are for core/system IDs only.
- Share framing, Scanner and Reader/Writer; keep descriptor/scalar parsing
  pure and tested. Validate complete lengths/pages/counts and payload limits;
  mismatches are explicit.

## Threads and execution

- One Asio I/O thread owns sockets/serial/TX and periodic time.
- Sync callers serialize except emergency DISARM; never call sync on I/O.
  `Client` sync is single-caller.
- Typed async callables own their inputs and run on the serial service
  executor with a temporary Client.
- Callbacks are dispatched FIFO, exactly once and in reply order, never inline
  or on I/O. Bound admission through callback consumption; never drop an
  accepted completion.
- A `thread_local` must be trivially destructible: MinGW frees a thread's
  storage before it runs the destructors.
- DISARM reserves TX space as well as admission and bypasses the ordinary
  service and TX queues.

## Failure and close

- Transport failure completes pending work but retains the I/O work guard
  until explicit close.
- Serialize close with submission: a checked-but-not-yet-posted request must
  never land on a stopped context.
- Close must not depend on peer or application dispatcher progress.
- Release operation-owner locks before cancelling transport request handles:
  close joins I/O under its closing lock, and I/O completion needs the owner
  lock.
- Bound event queues and expose drop counters.

## DeviceModel

- It retains the Session, not a temporary service Client.
- Observe before the first load and replay what arrived meanwhile.
- Publish immutable shared snapshots, tag generations, invalidate readiness on
  Boot and reload complete metadata.
- Reload publication preserves the current link/runtime/loss state; a delayed
  result cannot resurrect a disconnected model.
- Group data is pulled, not dispatched. Seqlock payload words must be atomic
  C++ objects.

## Managed commands

- They use a bounded producer queue and prefix-only I/O keepalives. A consumer
  that must feed the watchdog from its own loop (the ROS plugin) turns the
  keepalives off.
- Consumers supply finite holds; no module-specific semantics.
- Flush both queued values and pending TX generations before mode changes.
- Boot, clear and close invalidate traffic; never replay values or arm
  automatically.

## Requests

- Correlate type, sequence, family and op, and only once the current attempt's
  frame has started sending. The exception is the refusal of a device with
  another core version (`refusesCoreVersion()`): it names no request, so it fails
  every core request that was sent. In update mode it makes the session speak that
  version, and GET_INFO and DISARM go out again in it: the device applied nothing.
- Update mode's allowlist is `updateModeAllows()`, checked in one place before a
  request is sent. Never add a request that changes the configuration or the arm
  state, except DISARM.
- Classify a request (mutation, automatic retry) in `requestPolicy()` only.
- Retry only known-idempotent reads; a mutation timeout has an uncertain
  outcome. Read classification and automatic retry eligibility are separate.
- The rate search with `detect_with_disarm` repeats DISARM, a mutation sent
  again without a reply (user decision 2026-12-24): repeating it only disarms.
  Once one is sent, a failed search has an uncertain outcome.
- Retire timed-out IDs until reconnect, or an opt-in `retire_quarantine` for
  the agent's links that never reconnect. Fail explicitly on exhaustion,
  except DISARM, which may reuse a retired ID: one not retired by a DISARM
  first. If none is left, send it and report the outcome as unknown.
- Preserve the request family/op and `outcome_unknown` through service parsing
  and OTA cleanup. Malformed mutation replies are uncertain; local preflight
  errors are not, nor is a complete reply of another core version (a refusal:
  the device applied nothing) unless several requests were out.

## Time

- Time ping IDs, boot/session clock generations and timeout retirement stay
  separate from core sequence IDs.
- Stamp on I/O. ClockEstimator stays single-caller, bounded and monotonic. See
  [time.md](../../docs/protocol/time.md).

## OTA

See [ota.md](../../docs/protocol/ota.md).

- The WRITE retry exception permits only identical offset and data.
- Batch calls hold ownership, retire missing IDs and respect the device's
  window/chunk/payload limits (at most four outstanding).
- Reconcile uncertain BEGIN/FINISH/CONFIRM (a lost or malformed reply) through
  STATUS; never automatically repeat REBOOT.
- Abort after a failure only when STATUS shows this upload's size and SHA-256;
  never when STATUS can't be read.
- What differs between core versions is in `core_version.cpp` only
  ([rule for a raised version](../../protocol/CLAUDE.md)).
- Hold back the automatic CONFIRM for everything in `otaHolds()`. Only the user lifts it.
- A reboot reply is acceptance only: verify the full running ELF identity,
  slot and core version before CONFIRM, then recheck the identity.
- Cancellation never confirms.
