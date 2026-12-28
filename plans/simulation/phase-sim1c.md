# SIM1c — External tools and trials

[Roadmap](roadmap.md#sim1c--external-tools-and-trials) · Design [§6](design.md#6-audit-method) and
[§7](design.md#7-deliverables) · Decisions D-7 to D-14, D-20 to D-22. Images come from `main` at
`b1fb0781`, the commit of SIM1a and SIM1b.

The phase writes `audit-external-tools.md`, the evidence document. Trial code, models, scripts and
logs are never committed (D-7).

## Steps

1. **Survey.** Licence, activity, supported parts and peripherals, CI use, speed and the effort to
   add a missing peripheral, for: QEMU, Espressif's QEMU, Renode (stock and ArduPilot's build), SDK
   builds for the PC (ESP-IDF's Linux target, Zephyr `native_sim`, the FreeRTOS POSIX port), bus,
   plant and sensor models, deterministic scheduling, fault injection, and what the search finds.
2. **Trial S3, Espressif's QEMU.** Does the unmodified release image answer our CLI over UART0? If
   so: saved settings, OTA with rollback, watchdog reset.
3. **Trial H723, Renode.** Do the unmodified loader and app reach the host over USB or UART?
   OCTOSPI isn't modelled, so a throwaway model is expected. If it boots: saved settings, OTA,
   watchdog.
4. **Trial F411, then H723 with F411, Renode.** Does the aux boot, and does the link come up? SPI
   slave mode isn't modelled, so a throwaway model is expected.
5. **Fault probes.** Two or three per platform, as local edits to production code, never committed.
   They show what emulation notices. They aren't the fault proof of D-5.
6. **Comparable projects.** How they reduce hardware testing, from primary sources only.
7. **Verdicts.** Adopt, consider or reject for each candidate (D-22), and a rating for each family
   of D-12, on the examples of SIM1b: STM32G474, ESP32-C6, RP2350.

Each trial has one written question and ends when it is answered or after about two hours. It
records tool version, checksum, commands, outcome, speed against real time, and whether two runs
agree. Trials run in containers in WSL without network or devices.

## Gate

`validate.py quick` and the affected CI jobs; no `ci:full`.

## Bench

None. No board is touched.

## Exit criteria

- Every candidate has a verdict with its reason and a rating for each family.
- Every trial has its question, commands and outcome.
- Nothing breaks D-9, and the only exception to D-8 is D-20.
- If the trials don't fit, the survey merges and the trials left become a phase of their own, on
  which SIM1d then depends.
