"""Which time samples the checks leave out: only on vdev, only those longer on the device than the round trip."""
import unittest

import time_smoke

VDEV, BOARD = {'firmware_version': '1.0.0-vdev'}, {'firmware_version': '1.0.0'}
GOOD, JUMP = {'accepted': True, 'rtt_us': 90.0}, {'accepted': False, 'rtt_us': None}
LATE = {'accepted': False, 'rtt_us': 90.0}  # refused for another reason


class TimeSamplesTest(unittest.TestCase):
    def test_only_vdev_may_have_a_jump_inside_a_sample(self):
        samples = [GOOD, JUMP, LATE]
        self.assertEqual(time_smoke.usable(samples, VDEV), [GOOD, LATE])
        self.assertEqual(time_smoke.usable(samples, BOARD), samples)

    def test_a_ping_is_repeated_only_for_a_jump(self):
        for info, answers, asked in ((VDEV, [JUMP, GOOD], 2), (VDEV, [LATE, GOOD], None), (BOARD, [JUMP, GOOD], None),
                                     (VDEV, [JUMP] * 5, None)):
            with self.subTest(info=info, answers=answers):
                left = list(answers)
                cli = lambda command, left=left: {'samples': [left.pop(0)]}
                if asked is None:
                    with self.assertRaises(AssertionError):
                        time_smoke.ping(cli, info)
                else:
                    self.assertEqual(time_smoke.ping(cli, info), GOOD)
                    self.assertEqual(len(answers) - len(left), asked)


if __name__ == '__main__':
    unittest.main()
