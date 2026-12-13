# M7c handoff: validation, bench and PR

Temporary instructions for the session that finishes M7c. Delete this file
in the commit that opens the PR.

Branch `multi_controller-phase-m7c`. The plan is [phase-m7c.md](phase-m7c.md),
with decisions D-114 to D-123 in [decisions.md](decisions.md). Steps 1–7 are
coded and committed. What is left: local checks, the bench run, docs
touch-ups from the bench, and the PR (step 8). Follow the
[multi-phase skill](../../.claude/skills/multi-phase/SKILL.md) stages 4–5
and the root `CLAUDE.md`.

## User decisions already given

- Every planning answer took the recommendation; D-123 (heap figures on
  GET_TASK_STATS) too.
- **pnputil is approved** for the armed USB-detach check on the H723
  (disable and re-enable its USB device once, D-73). The approval was given
  on 2026-12-13 for that one check. Ask again for anything else.
- Still ask before: writing option bytes, driving output pins, the
  debugprobe escalation (D-39), changing the wire protocol or a safety rule.
  Never merge the PR or push to `main`. No bare `git stash`.

## 1. Local checks (CI is the gate; these iterate)

Last results:
- Pass: `native`, `gen`, `host-win`, `fw-s3`, `fw-s3-hil-app` (on the
  shared code); `fw-h723` in all eight modes (off, fault, hang, selftest,
  starve, late-start, tim5-stall, crash) with zero warnings.
- On the final code (2026-12-13 10:13): `gen`, `hil-unit`, `native` and
  `agent` (WSL, with the new H723 port tests) all pass.
- Not rerun since the last firmware edits: `fw-s3`, `fw-s3-hil-app`,
  `host-win` (they passed on the shared code before the H723 commit) and
  `fw-h723` after the self-test change (only the selftest mode was
  rebuilt, clean).

Run these and fix anything that fails:

```powershell
python tools/validate.py --only native gen hil-unit agent
```

```powershell
python tools/validate.py --only fw-h723 fw-s3 fw-s3-hil-app host-win
```

```powershell
python tools/validate.py quick
```

- Known flake: "Testgen terminal event cannot be replaced by a concurrent
  restart" (`test_core_testgen.cpp:241`) failed once under load and passed
  five times alone. Mention it in the PR if it shows up.
- `aux-native` only if `protocol/` changes reach it (the D-123 heap block
  in `protocol/include/drivelink/protocol/system_diagnostics.hpp` may).

## 2. Bench (unloaded WeAct H723 on COM10, UID `13003B000251353036343835`)

Full procedure: [docs/bench.md, M7c](../../docs/bench.md#m7c-core-usb-loss-disarm-and-qualification).
Pass criteria: [hardware checklist, M7c](../hardware-checklist.md#m7c-h723-core-usb-loss-disarm-and-qualification).
Hold `bench-h723.lock` throughout (bench_fw does). Only mock modules run,
so no pin is driven.

1. **First flash needs the user.** The board runs the M7b image, which has
   no REBOOT_TO_LOADER. Ask the user to hold K1 for at least 2 s (10 Hz
   blink, then ROM DFU), then:
   `python tools/bench_fw.py h723 --erase --start` (loader + app; the
   loader changed: handoff v5). Afterwards
   `python tools/bench_fw.py h723 --via-port COM10` reflashes with no
   touch. The ROM DFU serial derivation already gives this board's logged
   DFU SN `357334493035` from its UID (a unit test pins it); the first
   `--via-port` run confirms it live.
2. `drivelink-cli --endpoint COM10 info`, `task-stats`, `heap-stats`
   (CLI in `host/superbuild/build/windows-mingw/cli/`). More than 1 KiB free
   on every task, including `watchdog`, `timer_service`, `core_cfg` (the M7b
   SWD deferral).
3. Mock layout: add a mock pipeline, set params, SAVE, reboot, REVERT,
   FACTORY_RESET. Then
   `python host/test/hil/h723_conformance.py --port COM10 --out build/h723_conformance.json`.
4. USB-loss DISARM: ARM the mock pipeline. Then run `pnputil` disable and
   enable on the board's USB device (approved). Expect: disarmed,
   `last_disarm_reason` Watchdog, one `core.UsbLinkLost` (diag code 264)
   and higher USB loss counters, no reset, and re-arm OK. If Windows sends
   neither a suspend nor a bus reset (so no loss is seen), stop and ask.
5. `host/test/time_smoke.py` idle and under traffic, keeping the raw
   reports (stop and ask on a miss, D-77). Then
   `python firmware/test/uart_comm/smoke_h723_cdc.py --port COM10 --uid 13003b000251353036343835`
   and the same with `--reconnect --leave-partial`.
6. `--startup-test crash`: BenchCrash, then `drivelink-cli --json crash-record > crash.json`
   and `python tools/jtag.py decode crash.json` (it needs the Arm toolchain
   from `tools/setup_windows.py arm`). Check the source line, and that a
   record whose ELF is missing is refused.
7. `--startup-test selftest` (LED readout in docs/bench.md: stages 11/12 are
   the new timer-service checks, marker 18 the 500 µs timer's lateness) and
   `--startup-test starve` (8 blinks, `link_rx`).
8. Restore: normal image, original layout and params, disarmed. Log every
   run in [hardware-log.md](../hardware-log.md), set the board state, and
   tick or defer items in the M7c checklist section. Also re-run the S3
   bare-bench suite on the shared CoreLink/diag build (COM3), or record the
   deferral with its reason.

## 3. Close (skill stage 5)

- `phase-m7c.md`: tick step 7 (done in code) and step 8, set `Next:` to
  done, and add deviations: the selftest scope (natively covered items) and
  starve staying on `link_rx`. The status handoff is drafted in
  [status.md](status.md) under Handoffs: add the bench results and set the
  M7c row to `in review` with the PR link.
- Delete this file. Commit, `git push -u origin multi_controller-phase-m7c`,
  then `gh pr create --base main`. The body holds: summary, plan link, what
  ran locally (from `build/validate/summary.txt`), what is left to CI,
  bench results and deferrals. End it with the attribution line
  "🤖 Generated with [Claude Code](https://claude.com/claude-code)". Commit
  messages end with "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>".
- Put the PR link in the status row, push, then stop.
