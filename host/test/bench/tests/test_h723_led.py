"""Tests for bench.h723_led on synthetic traces built from the firmware's LED timing."""
import random
import unittest

from bench.h723_led import (BLINKS, DFU_ARMING, HEARTBEAT, INSTALL, OFF, ON, ROLLBACK, LedSegment, decode,
                            decode_groups, find, number, summary)


def group_state(groups, ms):
    """Python copy of `stm32_boot::ledGroupStateAt()`, in the same file."""
    phase = ms % (2200 + sum(count * 300 + 1100 for count in groups))
    for count in groups:
        if phase < count * 300 + 1100:
            return phase < count * 300 and phase % 300 < 150
        phase -= count * 300 + 1100
    return False


def led_state(code, ms):
    """Python copy of `stm32_boot::ledStateAt()` (firmware/platforms/stm32/boot/src/led_code.cpp)."""
    if isinstance(code, tuple):
        return group_state(code, ms)
    if code == HEARTBEAT:
        return ms % 1000 < 120
    if code == DFU_ARMING:
        return ms % 100 < 50
    if code == INSTALL:
        return ms % 500 < 400
    if code == ROLLBACK:
        return ms % 500 < 100
    if code == OFF:
        return False
    if code == ON:
        return True
    burst = code * 300
    phase = ms % (burst + 1100)
    return phase < burst and phase % 300 < 150


def trace(plan, *, start_us=5_000_000, period_ms=5.0, jitter_ms=0.0, drop=0.0, seed=1):
    """Sample `plan`, a list of (code, duration_ms, phase_ms), the way `led_trace()` does."""
    rng = random.Random(seed)
    samples, t = [], 0.0
    total = sum(duration for _, duration, _ in plan)
    while t < total:
        elapsed, index = t, 0
        while elapsed >= plan[index][1]:
            elapsed -= plan[index][1]
            index += 1
        code, _, phase = plan[index]
        if rng.random() >= drop:
            samples.append((start_us + int(t * 1000), int(led_state(code, int(elapsed + phase)))))
        t += period_ms + (rng.uniform(-jitter_ms, jitter_ms) if jitter_ms else 0.0)
    return samples


class H723LedDecoderTests(unittest.TestCase):
    def kinds(self, segments):
        return [(s.kind, s.blinks) for s in segments]

    def test_each_pattern_alone(self):
        for code in (HEARTBEAT, INSTALL, ROLLBACK, DFU_ARMING):
            with self.subTest(code=code):
                segments = decode(trace([(code, 5000, 0)]))
                self.assertEqual(len(segments), 1, summary(segments))
                self.assertEqual(segments[0].kind, code)
                self.assertGreaterEqual(segments[0].repeats, 3)
        for blinks in (2, 7, 8, 10, 14):
            with self.subTest(blinks=blinks):
                # Start inside the pause so the first burst is whole.
                cycle = blinks * 300 + 1100
                segments = decode(trace([(blinks, 3 * cycle + 200, blinks * 300 + 100)]))
                self.assertEqual(self.kinds(segments), [(BLINKS, blinks)], summary(segments))
                self.assertGreaterEqual(segments[0].repeats, 2)

    def test_burst_cut_by_the_trace_start_is_not_miscounted(self):
        # Start in the middle of a 7-blink burst: the partial burst is dropped, the next ones count 7.
        segments = decode(trace([(7, 6000, 600)]))
        self.assertEqual(self.kinds(segments), [(BLINKS, 7)], summary(segments))

    def test_jitter_and_missed_samples(self):
        for seed in range(5):
            with self.subTest(seed=seed):
                plan = [(INSTALL, 3000, 0), (HEARTBEAT, 4000, 0)]
                segments = decode(trace(plan, jitter_ms=2.0, drop=0.15, seed=seed))
                self.assertIsNotNone(find(segments, INSTALL, min_repeats=3), summary(segments))
                self.assertIsNotNone(find(segments, HEARTBEAT, min_repeats=2), summary(segments))
                self.assertNotIn(ROLLBACK, [s.kind for s in segments])

    def test_slow_polling_still_reads_codes(self):
        segments = decode(trace([(8, 8000, 2500)], period_ms=12.0, jitter_ms=3.0, drop=0.05))
        self.assertEqual({(s.kind, s.blinks) for s in segments}, {(BLINKS, 8)}, summary(segments))

    def test_pattern_changes_are_timed(self):
        # Install, a reset (LED off), the loader resuming the install, then the app's heartbeat.
        plan = [(INSTALL, 2000, 0), (OFF, 300, 0), (INSTALL, 2500, 0), (OFF, 1600, 0), (HEARTBEAT, 3000, 0)]
        segments = decode(trace(plan, start_us=0))
        installs = [s for s in segments if s.kind == INSTALL]
        self.assertEqual(len(installs), 2, summary(segments))
        self.assertAlmostEqual(installs[1].start_us / 1000, 2300, delta=15)
        self.assertEqual([s.kind for s in segments][-2:], [OFF, HEARTBEAT])
        heartbeat = find(segments, HEARTBEAT, after_us=installs[1].end_us)
        self.assertAlmostEqual(heartbeat.start_us / 1000, 6400, delta=15)
        self.assertIsNone(find(segments, ROLLBACK))

    def test_dfu_window_then_rom_dfu_is_steady_off(self):
        segments = decode(trace([(10, 5200, 3000 + 100), (DFU_ARMING, 500, 0), (OFF, 3000, 0)], start_us=0))
        self.assertEqual([s.kind for s in segments], [BLINKS, DFU_ARMING, OFF], summary(segments))
        self.assertEqual(segments[0].blinks, 10)

    def test_glitch_and_steady_levels(self):
        samples = trace([(OFF, 2000, 0), (ON, 1500, 0), (OFF, 2000, 0)], start_us=0)
        samples[100] = (samples[100][0], 1)  # one stray sample in the first off run
        segments = decode(samples)
        self.assertEqual([s.kind for s in segments], [OFF, ON, OFF], summary(segments))
        self.assertEqual(decode([]), [])
        self.assertEqual(summary([]), 'no pattern')

    def test_find_filters(self):
        segments = [LedSegment(BLINKS, 0, 10, 2, 7), LedSegment(BLINKS, 20, 30, 1, 8), LedSegment(INSTALL, 40, 50, 4)]
        self.assertEqual(find(segments, BLINKS, blinks=8).start_us, 20)
        self.assertIsNone(find(segments, BLINKS, blinks=8, min_repeats=2))
        self.assertEqual(find(segments, INSTALL, after_us=40).repeats, 4)
        self.assertIsNone(find(segments, INSTALL, after_us=41))
        self.assertIn('7 blinks x2', segments[0].describe())

    def test_digit_groups(self):
        # A pass with the counter 120, equal neighbours, a failure with stage and error, all digits.
        for groups in ((11, 1, 1, 2, 10), (11, 1, 1, 1), (12, 11, 2, 9, 10, 7), (13, 2, 4), tuple(range(1, 11))):
            cycle = 2200 + sum(count * 300 + 1100 for count in groups)
            with self.subTest(groups=groups):
                reports = decode_groups(trace([(HEARTBEAT, 3000, 0), (groups, 3 * cycle + 300, 700)],
                                              jitter_ms=2, drop=0.03))
                self.assertEqual([report.groups for report in reports], [groups] * 2)  # the first is cut
                self.assertGreater(reports[1].start_us, reports[0].end_us)

    def test_a_report_counts_only_when_it_is_whole(self):
        groups = (11, 1, 5)
        cycle = 2200 + sum(count * 300 + 1100 for count in groups)
        blinks = cycle - 3450  # from the first blink on to the last blink off
        late = cycle - 3500  # just before the last blink of the report before
        for name, plan, found in (
                ('whole', [(groups, 3500 + blinks + 2000, late)], 1),
                ('ended by the trace too early to tell', [(groups, 3500 + blinks + 1300, late)], 0),
                ('cut at its end', [(groups, 3500 + blinks - 1000, late), (HEARTBEAT, 3000, 0)], 0),
                ('cut at its start', [(groups, cycle - 700, 700)], 0),
                ('after a pause of unknown length', [(groups, 2500 + blinks + 2000, cycle - 2500)], 0),
                ('blink codes', [(8, 20_000, 0)], 0), ('heartbeat', [(HEARTBEAT, 20_000, 0)], 0),
                ('off', [(OFF, 20_000, 0)], 0)):
            with self.subTest(name):
                self.assertEqual(len(decode_groups(trace(plan))), found)

    def test_a_number_from_digit_groups(self):
        self.assertEqual([number(groups) for groups in ((7,), (1, 2, 10), (10,), (), (11,), (1, 0))],
                         [7, 120, 0, None, None, None])


if __name__ == '__main__':
    unittest.main()
