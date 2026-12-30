"""Which time samples the checks leave out: only on vdev, only those longer on the device than the round trip."""
import unittest

import time_smoke

VDEV, BOARD = {'firmware_version': '1.0.0-vdev'}, {'firmware_version': '1.0.0'}


def sample(device_us, rtt_us=None, accepted=False):
    return {'accepted': accepted, 'rtt_us': rtt_us, 'host_tx_us': 1000, 'host_rx_us': 1100,
            'esp_rx_us': 5000, 'esp_tx_us': 5000 + device_us}


GOOD, JUMP, BACK = sample(10, 90.0, True), sample(20000), sample(-3)
LATE = sample(10, 90.0)  # refused for another reason


class TimeSamplesTest(unittest.TestCase):
    def test_only_vdev_may_have_a_jump_inside_a_sample(self):
        samples = [GOOD, JUMP, LATE, BACK, GOOD]
        self.assertEqual(time_smoke.usable(samples, VDEV), [GOOD, LATE, BACK, GOOD])
        self.assertEqual(time_smoke.usable(samples, BOARD), samples)

    def test_only_a_few_samples_may_have_one(self):
        self.assertEqual(len(time_smoke.usable([GOOD] * 8 + [JUMP] * 2, VDEV)), 8)
        with self.assertRaisesRegex(AssertionError, 'too many jumps'):
            time_smoke.usable([GOOD] * 7 + [JUMP] * 3, VDEV)

    def test_a_ping_is_repeated_only_for_a_jump(self):
        for info, answers, asked in ((VDEV, [JUMP, GOOD], 2), (VDEV, [LATE, GOOD], None), (VDEV, [BACK, GOOD], None), (BOARD, [JUMP, GOOD], None),
                                     (VDEV, [JUMP] * 3, None)):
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
