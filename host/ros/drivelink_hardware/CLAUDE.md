# ROS hardware plugin rules

See the [README](README.md).

- **Access.** Only through the agent (Hello `client_kind` Ros), never a
  serial port. Use only the ros2_control API Jazzy and Lyrical share.
- **Mapping** stays pure (`mapping.cpp`, unit-tested).

## Threads

- Lifecycle callbacks and a claiming `prepare_command_mode_switch` may block
  (bounded) and share one device mutex with the plugin's DISARM worker.
- `read()`, `write()` and `perform_command_mode_switch` are real-time: no
  allocation, blocking lock or device call. They learn of agent events, the
  status stream, link loss and a Boot only through atomics set by the session
  observer.

## Errors

- Any of these returns `ERROR`:
  - a lost lease or Closing;
  - link loss, a Boot or dropped observer events;
  - a stale group (`stale_timeout_ms`);
  - a disarm seen in the status stream while armed, or a status stream gone
    quiet while armed;
  - a prepared claim not performed in `timeout_ms`.
- `on_error` only disconnects: it makes no device call in the
  controller_manager loop, and the agent clears the groups and lease and
  DISARMs. Nothing re-arms or reconnects by itself.

## Activation

- Activation refuses another holder unless `take_lease: preempt`.
- Any failure after the Take, or an unconfirmed release, disconnects.

## Commands

- Command groups are configured at activation without keepalives, so only
  `write()` feeds the watchdog.
- A claim writes the mode and arms in prepare, never from the real-time
  thread, after its holds are measured and, while armed, older queued frames
  are discarded.
- Stops are applied by perform from its own list.
- The last release DISARMs from the worker.
- NaN, infinite and unclaimed inputs send holds.
