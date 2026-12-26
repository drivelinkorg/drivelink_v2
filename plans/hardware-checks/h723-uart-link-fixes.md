---
title: H723 UART link changes made after its bench run
boards: h723, esp32s3
needs: fixture
---

## Run

On the [UART host link](../../docs/bench.md#h723-uart-host-link), with the approvals
it names:

1. Repeat the rate trials with `h723_uart_bench.py` (the USART transmit-complete
   change).
2. Start a K1 recovery trial and let it lapse (the recovery-boot change).
3. While the board runs on USB, SAVE with USB already the saved transport (the
   USB-to-USB save change).

## Pass

1. Every rate confirms and survives a reboot, with no lost or truncated reply.
2. The board returns to UART after 120 s with no trial left (`TRIAL 0`).
3. The save starts no link trial, and the link stays up.
