# SIM5 — A clock that waits

[Roadmap](roadmap.md#sim5--a-clock-that-waits) · Design [§9](design.md#a-clock-that-waits) · Decisions D-35, D-80 to D-86

**Two parts, no board** (D-86). Part 1 is the code, checked by CI. Part 2 is the rounds under load, on the user's Windows PC with `/bench-run`. **Built on SIM7's branch and merged after it** (D-82): this plan names SIM7's files. No firmware source changes (D-4): below
`firmware/components/` only `backend/native/`, native branches of CMake files and READMEs. If a step seems to need more, stop and ask the user.

**Size:** about 1,500 changed lines (*estimate*), one PR. D 8, I 8.

## What is there (2026-12-29, `61570a80`)

| Piece | Today |
|---|---|
| `os_base/backend/native/src/clock_native.cpp` | `nowUs()` is the PC's steady clock minus an offset that `skipTime()` and `resetBootClock()` move |
| `core_os/backend/native/src/` | `PeriodicTask`, `PeriodicTimer` and `OneShotTimer` wait for deadlines on the PC's clock; a late task gets the count of the periods that went by |
| `rtos_util/backend/native/src/rtos_native.cpp` | Ticks, queue and task waits on the PC's clock, through `std::condition_variable` |
| `Loop::runTick()` | An injected stall is `while (nowUs() < until) {}` inside the body |
| vdev's motor plant, `sensorClock()` and `sleepMs()` | On the PC's clock. SIM7 moves the plant to `host/vdev/src/motor_plant.cpp` |
| HIL cases on vdev | Loops at 10 Hz (`VDEV_LOOP_HZ`), capture at 200 Hz, test generator at 50 Hz |

## The rule

- **Device time follows the PC's time and stops at the earliest limit of its holders.** Holders are the loops, the safety monitor and vdev's motor plant.
- **Limit of a holder:** its next deadline until its body has started, and one period more from then on. So a body sees time pass, and one that the PC pauses in the middle
  loses no period.
- **After a pause:** lateness up to a fixed amount, about 20 ms, is caught up, so that the usual delay of a wake-up doesn't slow a 1 kHz loop. What is beyond it is dropped, and device
  time stays behind the PC's for good. Catching up all of it would run the command watchdog out before the host's next command.
- **A timed wait inside a holder's body** moves its limit to the end of that wait. The periods that go by meanwhile count, as on a device.
- **A body that keeps reading the held clock is released** until it ends (D-80). It waits for the clock, so the clock can't wait for it. That covers `loop-stall` and BenchStall. The threshold
  is thousands of reads in a row at the same held value, far above what a tick does.
- **Not holders:** `core_cfg`, the link's threads, the reporter and one-shot timers. Their deadlines and timeouts are in device time. `core_cfg` runs long passes (SAVE, `slow`), so it can't hold.
- **Stays on the PC's time:** sockets, `slow` and the test trace.
- **Time never goes backwards,** also not when a holder starts, stops or changes its period. A stopped holder has no limit.
- **Off by default.** With it off, the native backends behave as today. vdev turns it on before its first boot, unless it runs with `--pc-clock`.

## Steps

### 1. Measure today's vdev

- The five `host-hil-vdev` parts and `host-integration`, side by side, idle and with 14 busy processes, on this PC. The parts of one round run at the same time, and the busy processes are ended by the script that started them.
- The PR gets the time of each part, the failures with their disarm reason and command gap, and the overruns. It is the baseline for the exit criteria.

### 2. The clock

- `DeviceClock` in the native backend of `rtos_util`, the lowest layer that needs it; `drivelink_os_base` links `drivelink_rtos_util`, as on the targets. The rule is a class without
  threads that takes the PC's time as an argument; a thin part around it holds the lock and wakes waiters.
- A waiter is woken when a limit moves, and also looks again after at most about 1 ms, so a lost wake-up delays it and never hangs it.
- **Tests** (native, on a simulated PC time): follows the PC; stops at the earliest limit; a body's extra period; catch-up below and drop above the limit; a wait in a body; release of
  a spinning body, and no release below the threshold; start, stop and period change of a holder; `skipTime()` and `resetBootClock()`; never backwards.

### 3. The native backends

- `nowUs()`, `PeriodicTask`, `PeriodicTimer`, `OneShotTimer`, `Event::wait()`, `ticksNow()`, `delayTicks()`, and the timed waits of `Queue`, `TimedMutex` and `StoppableTask` use it.
- `Queue::receive()` with a timeout of 0 returns at once (SIM4a's note).
- `PeriodicTask` holds only if its task is a loop: `core_cfg` must not. The backend gets this without a change to a shared header, by the name of the task as `wrapPeriodicTask` does.
- **Tests:** the native suite unchanged with the clock off. With it on, with real threads: a holder that is kept from starting stops the time and counts no overrun; a stalled body lets the monitor's
  timer go on; stopping a task during a hold doesn't hang. No assertion on a real-time latency (`firmware/test/CLAUDE.md`).

### 4. vdev

- Turned on in `main.cpp`, with `--pc-clock` to leave it off, and the option in `--help` and the README.
- The motor plant becomes a holder at 1 kHz and steps by device time. `sensorClock()`, `sleepMs()` and the transfer times of the SPI model follow device time, but keep running over a REBOOT.
- `Vdev.pause(seconds)` in `host/test/bench/vdev.py` halts the process: `SIGSTOP` and `SIGCONT`, or suspend and resume on Windows.
- **Tests** (`host/test/hil/test_vdev_clock.py`, vdev only): armed at the factory loop rates, halted for 300 ms, still armed, with no new overrun and with a watchdog shorter than the halt; `loop-stall` and `bench-stall`
  each disarm with LoopStalled while the loop is still stalled; with `--pc-clock` the same halt disarms, which shows that the test can fail.

### 5. Rates of the boards

| Case on vdev | Today | Then | As on the bench |
|---|---|---|---|
| Motor mock, also with stall | 10 Hz | 50 Hz | `motor_smoke.py`'s default on a board |
| Servo | 10 Hz | 1000 Hz | `test_servo_real_no_servo` |
| Capture | 200 Hz | 1000 Hz | `test_capture_mock` |
| Test generator | 50 Hz | 1000 Hz | `test_testgen_mock` |
| Aux | 10 Hz | 1000 Hz | SPI in `aux_hil_bench.py` |
| Cases that SIM7 adds at `VDEV_LOOP_HZ` | 10 Hz | Their bench rate | Their bench case |

- The other loops keep their factory rate, as on a board. `VDEV_LOOP_HZ` goes once nothing uses it.
- `integration.py` and the GUI, agent and ROS tests keep their rates: they stand for no bench case.
- No assertion or limit gets looser. If a rate makes the suite slower than step 1's, or a case fails at it, show the user the times before lowering it.

### 6. Documents

vdev README (options, "Desktop timing", limits), READMEs of `os_base`, `core_os` and `rtos_util`, `host/test/README.md`, design §9 where it came out differently, duplication baseline.

## SIM4b

[PR 573](https://github.com/drivelinkorg/drivelink_v2/pull/573) builds the device's reporter on a small FreeRTOS header. Its `vTaskDelay()` and `ulTaskNotifyTake()` are timed waits and belong on the
device's clock. If SIM4b merges first, step 3 converts them. If SIM5 merges first, its PR adds a note to SIM4b's roadmap section.

## Gate

Affected CI jobs, no `ci:full`, no board. The PR names what the new tests add to the CI time ([design §13](design.md#13-targets-and-limits)). Windows is checked on this PC, since CI runs the native tests only on Linux.

## Part 2 (Windows PC, no board, no lock)

With `/bench-run 575`, on the PR's head, after CI has passed there. No other heavy program runs meanwhile, and no other
session builds or tests. The rounds of Part 1 don't count here: the review changed the clock rule after them (D-85).

- **B0.** `python tools/dev.py host build`. Pass: exit code 0. Note the commit.
- **B1.** Save the script below outside the repository as `rounds.py`, and run one idle round from the repository's root:
  `python <folder>/rounds.py <evidence folder>/idle 1 0`, about 2 minutes. Pass: the round passes in 217 s or less, the time
  before SIM5.
- **B2.** Ten rounds in a row under load: `python <folder>/rounds.py <evidence folder>/loaded 10 14`, about 32 minutes. Pass:
  its last line is `PASSED 10`.
  - A `repeat` round failed only by a watchdog disarm after a gap of the host of at least 1 s (D-81). The script runs another one;
    list the round with its gap in the PR.
  - Every other failure ends the run. Find the cause first (`round<n>.log`), and after a fix start the ten again. A `SAVE`
    that times out, as `test_testgen_mock` had once in Part 1, counts as well: keep the log and vdev's trace in it.

```python
"""rounds.py OUTDIR PASSES BUSY: rounds of the vdev HIL parts and host-integration beside BUSY busy processes."""
import pathlib, re, subprocess, sys, time, xml.etree.ElementTree as ET
sys.path.insert(0, 'tools')
import dev

out, need, busy = pathlib.Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
out.mkdir(parents=True, exist_ok=True)
host, passed, verdict = dev.Host(), 0, ''
gap = re.compile(r'Watchdog; longest time without a command ([\d.]+) s')
spin = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(busy)]
try:
    for n in range(1, 2 * need + 1):
        xml, start, row, verdict = out / f'round{n}.xml', time.monotonic(), [], 'pass'
        with open(out / f'round{n}.log', 'wb') as log:
            subprocess.run(['ctest', '--test-dir', str(host.build_dir), '-R', '^(host-hil-vdev-.*|host-integration)$',
                            '-j', '16', '--output-on-failure', '--test-output-size-failed', '400000',
                            '--output-junit', str(xml.resolve())], env=host.env, stdout=log, stderr=log)
        cases = list(ET.parse(xml).getroot().iter('testcase'))
        assert len(cases) == 7, 'six vdev parts and host-integration'
        for case in cases:
            row.append(f"{case.get('name')} {float(case.get('time')):.0f} s")
            if case.get('status') != 'run':
                text = case.findtext('system-out') or ''
                gaps = [float(g) for g in gap.findall(text)]
                late = len(gaps) >= max(1, len(re.findall(r'^FAILED ', text, re.M))) and min(gaps) >= 1
                row[-1] += f' HOST GAP {max(gaps)} s' if late else ' FAIL'
                verdict = 'repeat' if late and verdict != 'FAIL' else 'FAIL'
        passed += verdict == 'pass'
        print(f'round {n} {verdict}, {time.monotonic() - start:.0f} s:', ', '.join(sorted(row)), flush=True)
        if verdict == 'FAIL' or passed == need:
            break
finally:
    for process in spin:
        process.kill()
print('PASSED' if passed == need else 'NOT PASSED', passed)
sys.exit(passed != need)
```

## Exit criteria

- The six `host-hil-vdev` parts and `host-integration` pass 10 times in a row with 14 busy processes beside them. A watchdog disarm after a command gap of at least 1 s is the host's delay: it is listed in the PR
  with its gap and the round repeated. Every other failure counts (D-81).
- vdev, armed and halted for 300 ms, stays armed. An injected stall disarms in the time that the core sets.
- The HIL suite on vdev takes no longer than in step 1.
- The native suite passes unchanged with the clock off.
- No file that a device image builds has changed.
