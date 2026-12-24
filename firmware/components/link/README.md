# Firmware link

`drivelink::link::Link` owns framing, RX and TX workers, callback registration,
the command buffer pool and stream slots. A [byte transport](include/drivelink/link.hpp)
supplies RX wake and error events, reads available bytes, writes one frame, and
drains queued output: the [ESP-IDF UART](../../platforms/esp_idf/uart_comm/README.md),
or the STM32's [USB CDC](../../platforms/stm32/usb/README.md) and
[USART](../../platforms/stm32/usart/README.md). The
[wire format](../../../docs/protocol/framing.md) comes from the protocol library.

## Operations

| Operation | Contract |
|---|---|
| `registerCallback` | Routes one message type on the RX worker. Reset the registration before destroying its captured state. Reset from a different task waits for any active callback. A callback may unregister itself. Callbacks must hand work off without blocking or allocating, and without floating-point operations, which would pin the RX worker to one core under ESP-IDF. |
| `receive` | Takes the next frame without a callback from a bounded FIFO. When the FIFO is full, RX drops the new frame. Supply a `FrameBuffer` that fits the configured payload capacity. A callback that hands off the whole frame can copy `FrameBuffer::storage_bytes` from `RxFrame::storage` when the capacities match. |
| `sendCommand` / `sendResponse` / `sendEvent` | Takes one preallocated buffer without waiting. Commands, responses and events have priority over streams. A full pool returns `NoMemory`. `sendResponse` enforces an originating `Connection` / `RxFrame` / `FrameHeader` and a response message type; `sendEvent` enforces an event message type. A stamped time reply owns its timestamp metadata until the TX worker patches its timestamp and CRC at transport handoff. |
| `openStream` and `sendData` | Open each slot during setup. It has two buffers, so a writer can replace pending data while TX sends another value. `sendData` makes one nonblocking attempt. A busy slot returns `Timeout` and increments `stream_skipped`. |
| `waitForDelivery` and `waitTxIdle` | `waitForDelivery` waits for a specific `TxReceipt` to succeed or fail (timeout, cancellation, or I/O error) and drains the transport for that connection. `waitTxIdle` waits for every command buffer to return, propagates any failed command delivery on the current connection instead of falsely succeeding when queues empty, and drains the transport. |

`registerTimeResponder` installs the shared time protocol handler and reports
errors through an optional caller-supplied function.

## Transport and backpressure

- `ByteTransport::writeFor` returns `WriteStatus` (`Accepted`, `WouldBlock`,
  `Invalidated`, `Failed`). On `WouldBlock`, the TX worker retains the command
  buffer and retries until `tx_retry_timeout_ms` expires or a TX-ready
  notification (`setTxReadyCallback`) wakes it, preserving FIFO ordering.
- `ErrorCounters` tracks `tx_backpressure`, `tx_timeouts`, `tx_cancelled`, and
  `tx_io_errors` separately from command-pool exhaustion (`NoMemory`).
- RX retains buffered bytes after frame rejection and rescans after a partial
  frame goes stale.
- The link joins both workers before releasing the transport.

## Connections

For a session-aware transport, `connection()` identifies the current
connection. Permanent transports such as UART use token zero.

- RX discards its scanner window on a change, and queued frames and TX slots
  carry the token captured when they were received or queued.
- A handler that replies to a request uses `sendResponse` with the request
  frame/token.
- The transport checks the token at I/O handoff, so a reconnect between
  enqueue and write cannot send data to the new connection.
- Command, response and event sends refuse closed connections before queuing
  TX work.
- `connectionOpen(token)` (through `ByteTransport::isOpen`, by default "the
  token is the current connection") tells a consumer whether a queued frame's
  connection still exists: CoreLink runs no command, and Core commits no ARM,
  for a closed one (multi_controller/D-114). A transport whose loss is
  detected before the next connection opens, such as the H723's USB CDC,
  overrides `isOpen` so a lost connection reads closed at once.

## Worker progress

`workerProgress()` snapshots independent wrapping RX and TX counters for
supervisors.

- Workers advance them during bounded idle waits, sustained traffic and
  bounded TX backpressure retries.
- RX counts completed processing and bounded idle passes. TX counts completed
  commands, bounded retry waits and completed stream sweeps. Repeated failed
  stream-lock attempts alone do not advance the counter.

The native suite exercises these contracts with a fake transport.
