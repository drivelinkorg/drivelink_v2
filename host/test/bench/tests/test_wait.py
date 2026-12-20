import unittest
from unittest.mock import Mock, patch

from bench import sustained, wait_until


class WaitTest(unittest.TestCase):
    def test_returns_the_value(self):
        predicate = Mock(side_effect=[None, {'ready': True}])
        self.assertEqual(wait_until(predicate, 'ready', interval=0), {'ready': True})
        self.assertEqual(predicate.call_count, 2)

    def test_timeout_reports_label(self):
        with self.assertRaises(AssertionError) as raised:
            wait_until(lambda: False, 'link ready', timeout=0)
        self.assertEqual(raised.exception.args[0], ('timed out waiting for', 'link ready'))

    def test_sustained_restarts_after_a_false_result(self):
        results = [True, True, False, True, True, True]
        check = sustained(Mock(side_effect=results), 1)
        with patch('bench.wait.time.monotonic', side_effect=[0, .9, 1.2, 1.9, 2.2]):
            self.assertEqual([check() for _ in results], [False, False, False, False, False, True])
