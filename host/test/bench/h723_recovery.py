"""The H723 recovery cases (M9c, multi_controller/D-153): the fixture resets the WeAct and reads its LED.

Each case drives a running board through an interrupted install, an interrupted rollback, an
unconfirmed image, an erased app, a startup fault or a startup-test image, and ends with the normal image A running
confirmed in the slot it started in. The pytest wrappers in `host/test/hil/test_h723_recovery.py`
build a `Rig` and call these functions; `tools/tests/hil/test_h723_recovery.py` runs them against a
fake board, fixture and DFU writer.

Every LED trace is saved as evidence. A case returns its metrics; a failed check raises
`RecoveryFailed` with the decoded LED segments in its message.
"""
from __future__ import annotations

from bisect import bisect_left
from dataclasses import dataclass, field
import json
from pathlib import Path
import time
from typing import Callable

from . import h723_led, watchdog
from .h723_led import BLINKS, DFU_ARMING, HEARTBEAT, INSTALL, ROLLBACK

CORE_SOURCE = 4
OTA_LOADER_RESUMED = 265  # diag core code (multi_controller/D-154)
DOUBLE_GAP_S = 0.2  # second NRST inside the loader's 0.5 s window (multi_controller/D-150)
LATE_GAP_S = 0.8  # second NRST after the window has closed: the loader only retries (multi_controller/D-150)
APP_TIMEOUT_S = 30.0
DFU_TIMEOUT_S = 10.0
PATIENT_APP_TIMEOUT_S = 120.0  # a near-capacity install and its restore of A
RECONNECT_WINDOW_S = 90.0  # the CLI's reconnect window after an H723's OTA reboot (otaInstallAllowance)
# LED blinks of the 3-failure hold: usage fault, watchdog.
HOLD_FAULTS = {'fault': 7, 'hang': 8, 'late-start': 8}
# The task that each image makes late once, on its first start.
WATCHDOG_TASKS = {'starve': 'link_rx', 'tim5-stall': 'tim5_clock'}
WATCHDOG_BLINKS = 8
CODE_WAIT_S = 15.0  # a cut 8-blink burst and two whole ones take 10.5 s
SELFTEST_PASS, SELFTEST_FAIL, SELFTEST_TIMING = 11, 12, 13  # the first group of the self-test's report
SELFTEST_MOUNTED = 1  # its second group; 2 after it formatted a blank NOR
# About 11 s of tests, then up to two reports of about 20 s before a whole one has passed.
SELFTEST_WAIT_S = 90.0
INSTALL_FRACTIONS = {'early': 0.15, 'middle': 0.5, 'late': 0.85}
ROLLBACK_FRACTIONS = {'early': 0.2, 'late': 0.65}  # the whole pattern is about 3 s: 0.8 left 0.2 s of slack
CAPACITY_MARGIN = 4096  # padded image size below the app slot
TAIL_US = 12_000_000  # the trace callbacks decode only this much: an 8-blink hold repeats in 3.5 s
HOLD_WAIT_S = 45.0  # three failed starts of the fault or hang image, then the hold
# The hang image's three starts end on the loader's ~4 s IWDG each (about 12 s), and a hold that skipped
# them shows its blink code within one 3.5 s cycle of the DFU window. The fault image fails within
# microseconds of each start, so its retry is too short for the LED to tell apart.
# late-start: the supervisor stops at 5 s and the IWDG resets about 4 s later, three times. Its two times
# are computed, not measured on the bench yet.
RETRY_MIN_S = {'fault': 0.0, 'hang': 8.0, 'late-start': 24.0}
HOLD_WAITS_S = {'late-start': 60.0}  # HOLD_WAIT_S for the others


class RecoveryFailed(AssertionError):
    """A recovery case saw the board do something other than the plan says."""


@dataclass
class Rig:
    """What a case needs. Times are the fixture's clock unless named host."""

    device: object  # bench.cli.CdcDevice: device(cmd, ...), device.connect(timeout)
    fixture: object  # FixtureClient bound to the H723 reset target by open_fixture_for_reset()
    target: int
    led_pin: int
    images: dict  # 'normal' and the adapter's recovery_images: bench_fw.AppImage
    slot: int  # the logical slot A runs confirmed in at the start
    dfu: Callable  # dfu(name) -> writer with write(slot, image) and erase_app(slot); allow_existing_dfu
    wait_dfu: Callable[[float], object]  # wait_dfu(timeout) -> DFU port or None
    ota_update: Callable  # h723_ota.ota_update(device, path, elf_sha, log=..., check=...)
    evidence: object  # path(name) -> Path, metric(key, value)
    capacity: int = 0  # app slot bytes (memory map)
    calibration: dict = field(default_factory=dict)  # 'install_s', 'rollback_s', shared by a session
    sleep: Callable[[float], None] = time.sleep
    monotonic: Callable[[], float] = time.monotonic
    traces: int = 0

    # -- primitives ---------------------------------------------------------------------------------

    def trace(self, name, seconds, until=None):
        samples = self.fixture.led_trace(self.led_pin, seconds, until=until)
        self.traces += 1
        path = self.evidence.path(f'led-{self.traces:02d}-{name}.json')
        segments = h723_led.decode(samples)
        path.write_text(json.dumps({'samples': samples, 'segments': h723_led.summary(segments)}),
                        encoding='utf-8')
        return samples, segments

    def pulse(self):
        return self.fixture.timed_reset_pulse(self.target)

    def double_pulse(self):
        first = self.pulse()
        self.sleep(DOUBLE_GAP_S)
        return first, self.pulse()

    def app(self, timeout=APP_TIMEOUT_S):
        return self.device.connect(timeout=timeout)

    def ota(self):
        return self.device('ota-status')

    def resumed(self):
        """How many OtaLoaderResumed records this boot's diagnostic table holds."""
        return sum(entry.get('count', 0) for entry in self.device('diag-entries')
                   if entry.get('source') == CORE_SOURCE and entry.get('code') == OTA_LOADER_RESUMED)

    def require_a(self, what):
        """A runs confirmed in the starting slot, with no upload left behind."""
        ota = self.ota()
        if (ota['elf_sha256'].lower() != self.images['normal'].elf_sha.lower() or ota['pending_confirm']
                or ota['running_slot'] != self.slot or ota['boot_slot'] != self.slot or ota['state'] != 0):
            raise RecoveryFailed(f'{what}: expected A confirmed in slot {self.slot}, got {describe(ota)}')
        return ota

    def flash_a(self):
        """A over ROM DFU, which keeps the slot (multi_controller/D-140): over the running app's
        reboot-to-loader, or on a board that is already in ROM DFU. Returns once the app answers."""
        writer = self.dfu('normal')
        writer.allow_existing_dfu = True
        writer.write(self.slot, self.images['normal'])
        self.app()

    def write_a(self, what):
        """`flash_a`, and A must then run in the starting slot."""
        self.flash_a()
        return self.require_a(what)

    def back_to_a(self, log, patient=False):
        """From B (pending or confirmed) back to A over OTA, which flips the slot back.

        `patient` stages A, reboots and waits for the app itself, longer than the CLI's reconnect
        window, for the install after a near-capacity image."""
        ota = self.ota()
        if ota['pending_confirm']:
            self.device('ota-confirm')
        if patient:
            self.upload('normal', '--upload-only')
            self.device('reboot')
            self.app(timeout=PATIENT_APP_TIMEOUT_S)
            self.device('ota-confirm')
            return self.require_a('after reinstalling A (patient)')
        self.ota_update(self.device, self.images['normal'].path, self.images['normal'].elf_sha, log=log)
        return self.require_a('after reinstalling A')

    def upload(self, name, *options, path=None):
        image = self.images[name]
        return self.device('ota-upload', str(path or image.path), *options, timeout=600)


def describe(ota):
    keys = ('state', 'running_slot', 'boot_slot', 'pending_confirm', 'elf_sha256')
    return ', '.join(f'{key}={ota.get(key)}' for key in keys)


def require(condition, message, segments=()):
    if not condition:
        if segments:
            message += '; LED: ' + h723_led.summary(segments)
        raise RecoveryFailed(message)


def span(segments, kind, after_us=0):
    """(first start, last end) of the run of `kind` segments after `after_us`, stopping at another
    pattern that lasts (the install's backup and program phases can split the pattern)."""
    start = end = None
    for segment in segments:
        if segment.end_us <= after_us:
            continue
        if segment.kind == kind:
            start = segment.start_us if start is None else start
            end = segment.end_us
        elif start is not None and segment.kind in (HEARTBEAT, BLINKS, ROLLBACK, INSTALL, DFU_ARMING):
            break
    return (start, end) if start is not None else None


def first_after(segments, kind, after_us, **filters):
    return h723_led.find(segments, kind, after_us=after_us, **filters)


def shown_after(segments, kind, after_us, min_us=100_000):
    """The first `kind` segment that runs on at least `min_us` past `after_us`: a whole pulse after a
    reset. A pattern that restarts right after the reset can merge with the run before it, so the
    segment may start earlier."""
    for segment in segments:
        if segment.kind == kind and segment.end_us >= after_us + min_us:
            return segment
    return None


def tail(samples, span_us=TAIL_US):
    """The samples of the last `span_us`, so a callback's decode costs the same late in a long trace."""
    return samples[bisect_left(samples, (samples[-1][0] - span_us,)):]


class PulseAt:
    """`until` callback for a trace: pulse NRST `offset_s` into the first `kind` pattern, then stop at
    the heartbeat or a hold that follows. With `first`, it pulses once on its first call, so the trace
    sees the pattern the reset starts from its beginning, and looks for `kind` only after that pulse."""

    def __init__(self, rig, kind, offset_s, *, then=HEARTBEAT, first=False, decode_every=20):
        self.rig, self.kind, self.offset_us, self.then = rig, kind, int(offset_s * 1e6), then
        self.decode_every = decode_every
        self.first = first
        self.start_us = None
        self.pulse = None
        self.count = 0

    def __call__(self, samples):
        self.count += 1
        if self.first is True:
            self.first = self.rig.pulse()
            return False
        now = samples[-1][0]
        if self.pulse is None and self.start_us is not None and now >= self.start_us + self.offset_us:
            self.pulse = self.rig.pulse()
            return False
        if self.count % self.decode_every:
            return False
        segments = h723_led.decode(tail(samples))
        if self.start_us is None:
            found = first_after(segments, self.kind, self.first[1] if self.first else 0)
            if found:
                self.start_us = found.start_us
            return False
        return self.pulse is not None and any(
            first_after(segments, kind, self.pulse[1], min_repeats=2) is not None
            for kind in (self.then, BLINKS))


class StopAt:
    """`until` callback: stop once `kind` (two repeats) shows after `after_us`. With `pulse`, it first
    sends an NRST on its first call and then looks only after that pulse."""

    def __init__(self, kind, after_us=0, decode_every=20, rig=None, **filters):
        self.kind, self.after_us, self.decode_every, self.filters = kind, after_us, decode_every, filters
        self.rig = rig
        self.pulse = None
        self.count = 0
        self.found = False  # the trace ended on `kind`, not on its time limit

    def __call__(self, samples):
        self.count += 1
        if self.rig is not None and self.pulse is None:
            self.pulse = self.rig.pulse()
            self.after_us = self.pulse[1]
            return False
        if self.count % self.decode_every:
            return False
        self.found = first_after(h723_led.decode(tail(samples)), self.kind, self.after_us, min_repeats=2,
                                 **self.filters) is not None
        return self.found


class StopAtReport:
    """`until` callback: stop once the trace holds a whole report of digit groups."""

    def __init__(self, decode_every=200):
        self.decode_every = decode_every
        self.count = 0

    def __call__(self, samples):
        self.count += 1
        return self.count % self.decode_every == 0 and bool(h723_led.decode_groups(samples))


# -- cases ------------------------------------------------------------------------------------------


def fixture_qual(rig):
    """An NRST pulse restarts the app; a 5 s LED trace decodes as the heartbeat; the line is released."""
    before = rig.device('diag-info')['uptime_us']
    _, released = rig.pulse()
    host_start = rig.monotonic()
    rig.app()
    uptime = rig.device('diag-info')['uptime_us']
    elapsed_us = int((rig.monotonic() - host_start) * 1e6)
    require(uptime < before and uptime <= elapsed_us + 2_000_000,
            f'NRST did not restart the H723 (uptime {before} us before, {uptime} us after)')
    samples, segments = rig.trace('qual', 5.0)
    if h723_led.find(segments, HEARTBEAT, min_repeats=3) is None:
        inverted = h723_led.decode([(t, 1 - level) for t, level in samples])
        require(h723_led.find(inverted, HEARTBEAT, min_repeats=3) is None,
                'the LED reads inverted on the fixture input (PE3 wiring or polarity)', segments)
        require(False, 'no heartbeat on the LED trace after the NRST pulse', segments)
    # timed_reset_pulse already requires lines_state 0 (released) in the pulse's own reply.
    return {'uptime_after_us': uptime, 'samples': len(samples), 'released_at_us': released}


def _require_b_pending(rig, when, *evidence):
    """B runs in the other slot and awaits CONFIRM."""
    ota = rig.ota()
    require(ota['elf_sha256'].lower() == rig.images['variant'].elf_sha.lower() and ota['pending_confirm']
            and ota['running_slot'] == 1 - rig.slot,
            f'{when} B should run pending in slot {1 - rig.slot}: {describe(ota)}', *evidence)


def calibrate_install(rig, log):
    """Install B start to finish with the LED traced; record the install pattern's length; back to A."""
    if 'install_s' in rig.calibration:
        return rig.calibration['install_s']
    rig.upload('variant', '--upload-only')
    rig.device('reboot')
    _, segments = rig.trace('install-calibration', 180.0, until=StopAt(HEARTBEAT, after_us=0))
    found = span(segments, INSTALL)
    require(found is not None, 'no install pattern during the calibration install', segments)
    rig.app()
    _require_b_pending(rig, 'after the calibration install')
    # The decoder drops a pulse cut by a pattern change, so this reads up to one pulse short at each end.
    rig.calibration['install_s'] = (found[1] - found[0]) / 1e6
    rig.back_to_a(log)
    return rig.calibration['install_s']


def install_reset(rig, where, log):
    """NRST `where` (early, middle, late) into B's install: the next boot resumes it, B runs pending."""
    install_s = calibrate_install(rig, log)
    offset_s = INSTALL_FRACTIONS[where] * install_s
    rig.upload('variant', '--upload-only')
    rig.device('reboot')
    watch = PulseAt(rig, INSTALL, offset_s)
    _, segments = rig.trace(f'install-{where}', 3 * install_s + 60.0, until=watch)
    require(watch.pulse is not None, 'the install pattern never showed, so no NRST was sent', segments)
    resumed = shown_after(segments, INSTALL, watch.pulse[1])
    require(resumed is not None, 'the install pattern did not resume after the NRST', segments)
    rig.app()
    _require_b_pending(rig, 'after the resumed install', segments)
    count = rig.resumed()
    require(count >= 1, 'no OtaLoaderResumed diagnostic after the resumed install')
    hit_s = (watch.pulse[0] - watch.start_us) / 1e6
    rig.back_to_a(log)
    return {'install_s': install_s, 'offset_s': round(hit_s, 3), 'fraction': round(hit_s / install_s, 3),
            'resumed_records': count}


def _b_pending(rig):
    """Install B without confirming it: B runs pending in the other slot."""
    rig.upload('variant', '--no-confirm')
    rig.app()
    _require_b_pending(rig, 'after an upload without CONFIRM')


def unconfirmed_rollback(rig, log):
    """B unconfirmed, one NRST: the loader rolls back and A runs confirmed in its slot."""
    _b_pending(rig)
    # The NRST goes out from inside the trace, so the whole first rollback pulse is on it.
    watch = StopAt(HEARTBEAT, rig=rig)
    _, segments = rig.trace('unconfirmed-rollback', 180.0, until=watch)
    pulse = watch.pulse
    found = span(segments, ROLLBACK, pulse[1])
    require(found is not None, 'no rollback pattern after the NRST', segments)
    rig.app()
    rig.require_a('after the rollback')
    count = rig.resumed()
    require(count == 0, f'an uninterrupted rollback reported OtaLoaderResumed ({count})')
    rig.calibration['rollback_s'] = (found[1] - found[0]) / 1e6
    return {'rollback_s': rig.calibration['rollback_s']}


def rollback_reset(rig, where, log):
    """B unconfirmed; NRST starts the rollback; a second NRST `where` into it; the next boot resumes it."""
    if 'rollback_s' not in rig.calibration:
        unconfirmed_rollback(rig, log)
    rollback_s = rig.calibration['rollback_s']
    offset_s = ROLLBACK_FRACTIONS[where] * rollback_s
    _b_pending(rig)
    watch = PulseAt(rig, ROLLBACK, offset_s, first=True)
    _, segments = rig.trace(f'rollback-{where}', 3 * rollback_s + 60.0, until=watch)
    require(watch.pulse is not None, 'the rollback pattern never showed, so no second NRST was sent', segments)
    first = watch.first
    require(not any(segment.kind == HEARTBEAT and first[1] <= segment.start_us < watch.start_us
                    for segment in segments),
            'B ran again between the first NRST and the rollback', segments)
    resumed = shown_after(segments, ROLLBACK, watch.pulse[1])
    require(resumed is not None, 'the rollback pattern did not resume after the second NRST', segments)
    rig.app()
    rig.require_a('after the resumed rollback')
    count = rig.resumed()
    require(count >= 1, 'no OtaLoaderResumed diagnostic after the resumed rollback')
    hit_s = (watch.pulse[0] - watch.start_us) / 1e6
    return {'rollback_s': rollback_s, 'offset_s': round(hit_s, 3), 'fraction': round(hit_s / rollback_s, 3),
            'resumed_records': count}


def _cdc_absent(rig, seconds=3.0):
    try:
        rig.app(timeout=seconds)
    except AssertionError:
        return True
    return False


def _double_to_dfu_and_restore(rig, what):
    """Double NRST from a hold: the window shows, ROM DFU enumerates, DFU writes A back."""
    first, second = rig.double_pulse()
    _, segments = rig.trace(f'{what}-double', 1.5)
    port = rig.wait_dfu(DFU_TIMEOUT_S)
    require(port is not None, 'no ROM DFU device after the double NRST', segments)
    require(first_after(segments, HEARTBEAT, second[1]) is None
            and first_after(segments, BLINKS, second[1] + 500_000) is None,
            'the loader kept running after the double NRST', segments)
    rig.write_a(f'after restoring A over DFU ({what})')
    return {'double_gap_s': round((second[0] - first[1]) / 1e6, 3)}


def erased_app_hold(rig, log):
    """App erased over DFU, NRST: 2 blinks and no CDC; two NRSTs 0.8 s apart (after the 0.5 s window)
    leave it holding, not in ROM DFU; a double NRST 0.2 s apart reaches ROM DFU; DFU restores A."""
    rig.dfu('normal').erase_app(rig.slot)
    pulse = rig.pulse()
    _, segments = rig.trace('erased-hold', 6.0)
    require(first_after(segments, BLINKS, pulse[1], blinks=2) is not None,
            'the loader did not hold on 2 blinks (no valid app)', segments)
    require(_cdc_absent(rig), 'a CDC port answered with the app erased')
    late = _late_double_holds(rig, 'erased', 2)
    return {'hold_blinks': 2, **late, **_double_to_dfu_and_restore(rig, 'erased')}


def _late_double_holds(rig, what, blinks):
    """Two NRSTs LATE_GAP_S apart: the second lands after the window closed, so the loader retries and
    holds again on `blinks` instead of entering ROM DFU (the window's upper edge, multi_controller/D-150)."""
    first = rig.pulse()
    rig.sleep(LATE_GAP_S)
    second = rig.pulse()
    hold = StopAt(BLINKS, after_us=second[1], blinks=blinks)
    _, segments = rig.trace(f'{what}-late-double', HOLD_WAIT_S, until=hold)
    require(rig.wait_dfu(0) is None, f'two NRSTs {LATE_GAP_S} s apart reached ROM DFU (the window is too long)',
            segments)
    require(hold.found, f'after two NRSTs {LATE_GAP_S} s apart the loader did not hold on {blinks} blinks again',
            segments)
    return {'late_gap_s': round((second[0] - first[1]) / 1e6, 3)}


def startup_hold(rig, mode, log):
    """The `fault`, `hang` or `late-start` image: after three failures the loader holds on its blink code;
    one NRST shows the window and holds again on the same code, for `hang` and `late-start` only after
    three more watchdog-length starts (RETRY_MIN_S; a `fault` start is too short to see); a double NRST
    reaches ROM DFU; DFU restores A. The `late-start` app answers for a few seconds in each start, which
    is no failure."""
    blinks, wait_s = HOLD_FAULTS[mode], HOLD_WAITS_S.get(mode, HOLD_WAIT_S)
    rig.dfu(mode).write(rig.slot, rig.images[mode])
    _, segments = rig.trace(f'{mode}-hold', wait_s, until=StopAt(BLINKS, blinks=blinks))
    require(h723_led.find(segments, BLINKS, blinks=blinks) is not None,
            f'the loader did not hold on {blinks} blinks', segments)
    watch = StopAt(BLINKS, rig=rig, blinks=blinks)  # the NRST goes out inside the trace: the window is on it
    _, retry = rig.trace(f'{mode}-retry', wait_s, until=watch)
    pulse = watch.pulse
    window = first_after(retry, DFU_ARMING, pulse[1])
    require(window is not None, 'no DFU window after one NRST', retry)
    again = first_after(retry, BLINKS, window.end_us, blinks=blinks)
    require(again is not None, f'one NRST did not hold again on {blinks} blinks', retry)
    retry_s = (again.start_us - window.end_us) / 1e6
    require(retry_s >= RETRY_MIN_S[mode],
            f'the loader held again {retry_s:.1f} s after the window, too soon for three {mode} starts '
            f'(at least {RETRY_MIN_S[mode]} s): one NRST did not retry the app', retry)
    result = {'hold_blinks': blinks, 'retry_s': round(retry_s, 1)}
    result.update(_double_to_dfu_and_restore(rig, mode))
    return result


def startup_watchdog(rig, mode, log):
    """The `starve` or `tim5-stall` image makes one task late on its first start: one watchdog reset, whose
    crash record names that task and this image, and the app shows the watchdog's blinks. It stays up for two
    watchdog windows. ROM DFU writes the image, not OTA: a trial would roll back at the reset."""
    rig.dfu(mode).write(rig.slot, rig.images[mode])
    try:
        record = watchdog.wait_record(rig.device, clock=rig)
        watchdog.require_record(record, WATCHDOG_TASKS[mode], rig.images[mode].elf_sha)
        uptime = watchdog.Uptime(rig.device, clock=rig)
        steady = uptime.require_steady(uptime.read()[1])
    except AssertionError as error:
        raise RecoveryFailed(f'{mode}: {error}') from error
    hold = StopAt(BLINKS, blinks=WATCHDOG_BLINKS)
    _, segments = rig.trace(f'{mode}-code', CODE_WAIT_S, until=hold)
    require(hold.found, f'{mode}: the app does not show {WATCHDOG_BLINKS} blinks', segments)
    rig.write_a(f'after restoring A over DFU ({mode})')
    return {'task': record['task'], 'steady_s': round(steady, 1), 'blinks': WATCHDOG_BLINKS}


def _selftest_counter(rig, when):
    """The boot counter from the self-test's LED report; anything but a pass fails with its digits."""
    samples, segments = rig.trace(f'selftest-{when}', SELFTEST_WAIT_S, until=StopAtReport())
    reports = h723_led.decode_groups(samples)
    require(reports, f'selftest, {when}: no report of digit groups on the LED', segments)
    first, *rest = groups = reports[-1].groups
    what = f'selftest, {when}: LED groups {" ".join(map(str, groups))}'
    if first == SELFTEST_FAIL and len(rest) >= 2:
        raise RecoveryFailed(f'{what}: failed in stage {rest[0]} with error {h723_led.number(rest[1:])}')
    if first == SELFTEST_TIMING and len(rest) >= 2:
        raise RecoveryFailed(f'{what}: the timing failed (mount {rest[0]}, boot counter {h723_led.number(rest[1:])})')
    counter = h723_led.number(rest[1:])
    require(first == SELFTEST_PASS and counter is not None, f'{what}: not a report of the self-test')
    require(rest[0] == SELFTEST_MOUNTED, f'{what}: it formatted the storage instead of mounting it')
    return counter


def startup_selftest(rig, log):
    """The `selftest` image passes and reports its boot counter on the LED; one NRST later the counter is one
    higher. ROM DFU writes it and then A."""
    rig.dfu('selftest').write(rig.slot, rig.images['selftest'])
    before = _selftest_counter(rig, 'first')
    rig.pulse()
    after = _selftest_counter(rig, 'after an NRST')
    require(after == before + 1, f'selftest: the boot counter went from {before} to {after} over one NRST')
    rig.write_a('after restoring A over DFU (selftest)')
    return {'boot_counter': [before, after]}


def padded_image(rig, directory: Path):
    """B padded with erased bytes to the slot size less a margin: the largest install the app takes."""
    image = rig.images['variant']
    data = image.path.read_bytes()
    limit = min(rig.capacity, rig.ota()['capacity']) - CAPACITY_MARGIN
    require(len(data) < limit, f'image B ({len(data)} bytes) leaves no room to pad below {limit}')
    path = directory / 'variant-padded.bin'
    path.write_bytes(data + b'\xff' * (limit - len(data)))
    return path


def install_time_capacity(rig, directory, log):
    """A near-capacity install: the install time from the LED plus the confirm, against the CLI's
    90 s reconnect window. A longer time is recorded for a follow-up, not failed."""
    path = padded_image(rig, directory)
    rig.upload('variant', '--upload-only', path=path)
    host_reboot = rig.monotonic()
    rig.device('reboot')
    _, segments = rig.trace('capacity', 300.0, until=StopAt(HEARTBEAT, after_us=0))
    found = span(segments, INSTALL)
    require(found is not None, 'no install pattern for the padded image', segments)
    rig.app(timeout=60.0)
    rig.device('ota-confirm')
    confirmed_s = rig.monotonic() - host_reboot
    ota = rig.ota()
    require(ota['elf_sha256'].lower() == rig.images['variant'].elf_sha.lower() and not ota['pending_confirm'],
            f'the padded image was not confirmed: {describe(ota)}')
    rig.back_to_a(log, patient=True)
    install_s = (found[1] - found[0]) / 1e6
    return {'bytes': path.stat().st_size, 'install_s': round(install_s, 1),
            'reboot_to_confirm_s': round(confirmed_s, 1),
            'fits_reconnect_window': confirmed_s <= RECONNECT_WINDOW_S}


def _answering_image(rig, timeout=10.0):
    """The name of the image that answers, or None: no app answers, or not for long."""
    try:
        rig.app(timeout=timeout)
        sha = rig.ota()['elf_sha256'].lower()
    except AssertionError:
        return None
    return next((name for name, image in rig.images.items() if image.elf_sha.lower() == sha), 'unknown')


def restore_a(rig, log):
    """Bring the board back to A, confirmed in the starting slot, from whatever a failed case left:
    a hold or ROM DFU (the double NRST and DFU), a startup-test image in A's place (DFU, which keeps the
    slot), B pending or confirmed, an upload left staged.
    Returns at once when A already runs as expected. The double NRST goes out only when the LED shows
    a loader hold: on a board still installing it would only resume the install, and on B pending it
    would start a rollback."""
    running = _answering_image(rig)
    # `late-start` answers for a few seconds in each start, too short for a DFU request: wait for its hold.
    if running is None or running in HOLD_FAULTS:
        port = rig.wait_dfu(0)
        if port is None:
            # A fault or hang image may still be restarting, or an install or rollback still running:
            # wait for a hold, and pulse only if one shows.
            hold = StopAt(BLINKS)
            _, segments = rig.trace('restore-hold', HOLD_WAIT_S, until=hold)
            if hold.found:
                # starve and tim5-stall blink 8 times from the running app (which answers CDC) rather
                # than a loader hold, so only send a double NRST when no app answers CDC.
                if _answering_image(rig, timeout=2.0) is None:
                    rig.double_pulse()
                    port = rig.wait_dfu(DFU_TIMEOUT_S)
                    require(port is not None, 'restore: the loader held, but no ROM DFU device after a double NRST',
                            segments)
            else:
                try:
                    rig.app(timeout=PATIENT_APP_TIMEOUT_S)
                except AssertionError:
                    require(False, 'restore: no CDC port, no ROM DFU device and no loader hold on the LED',
                            segments)
        if port is not None:
            rig.flash_a()
            return _restore_running(rig, log)
        running = _answering_image(rig)
    if rig.ota()['state'] != 0:
        rig.device('ota-abort')
    if running not in ('normal', 'variant'):
        rig.flash_a()
    return _restore_running(rig, log)


def _restore_running(rig, log):
    """From A or B, answering and with no upload staged, to A confirmed in the starting slot."""
    ota = rig.ota()
    a = rig.images['normal'].elf_sha.lower()
    if ota['elf_sha256'].lower() == a and not ota['pending_confirm'] and ota['running_slot'] == rig.slot:
        return rig.require_a('restore')
    if ota['elf_sha256'].lower() == a and ota['running_slot'] != rig.slot:
        # A in the other slot: B over OTA flips the slot, then DFU writes A and keeps it (multi_controller/D-140).
        if ota['pending_confirm']:
            rig.device('ota-confirm')
        rig.ota_update(rig.device, rig.images['variant'].path, rig.images['variant'].elf_sha, log=log)
        return rig.write_a('restore')
    return rig.back_to_a(log)
