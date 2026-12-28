"""link_loss.py finds the slow call and what the board's link counters say about it."""
import unittest

from bench import CliError
import link_loss


class Link:
    """Two CLIs on one board and clock: `slow` calls take 1.9 s, and `damaged` ones raise CrcError."""

    def __init__(self, slow=(), damaged=(), failed=()):
        self.now, self.calls, self.crc = 0., 0, 3
        self.slow, self.damaged, self.failed = slow, damaged, failed

    def device(self, name):
        def cli(command):
            if command == 'diag-entries':
                return [{'source': 2, 'code': 1, 'count': self.crc}, {'source': 4, 'code': 1, 'count': 9}]
            call, self.calls = self.calls, self.calls + 1
            self.crc += call in self.damaged
            self.now += 1.9 if call in self.slow else .1
            if call in self.failed:
                raise CliError((command,), 4, None, '', 'timeout')
            return {}

        cli.cli_path = name
        return cli


class MeasureTest(unittest.TestCase):
    def measure(self, seconds, **kw):
        link = Link(**kw)
        return link_loss.measure([link.device('old'), link.device('new')], seconds, clock=lambda: link.now)

    def test_slow_calls_carry_their_cause(self):
        old, new = self.measure(5.95, slow=(4, 7), damaged=(4,))
        self.assertEqual([len(old['durations']), len(new['durations'])], [12, 12])
        self.assertEqual([(row['call'], row['seconds'], row['counters']) for row in old['slow']], [(2, 1.9, {'CrcError': 1})])
        # The next slow call damaged no frame at the board: nothing is counted again.
        self.assertEqual([(row['call'], row['counters']) for row in new['slow']], [(3, {})])
        self.assertIn('old: 12 calls, median 0.100 s, longest 1.900 s, 1 failed or took over 1 s', link_loss.summary(old))

    def test_a_failed_call_is_kept_and_the_count_goes_on(self):
        old, new = self.measure(1.95, failed=(3,))
        self.assertEqual(len(old['durations']), 10)
        self.assertEqual(old['slow'], [])
        self.assertIn('timeout', new['slow'][0]['error'])


if __name__ == '__main__':
    unittest.main()
