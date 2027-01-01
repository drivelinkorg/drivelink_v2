"""Tests for bench.ledger."""
from pathlib import Path
import tempfile
import unittest

from bench.ledger import count, load_ledger, parity, problems, update

KINDS = ('esp32s3', 'h723')
TEXT = '''# Head.

[cases]
A = { vdev = 1, esp32s3 = 2 }
B = { h723 = 1 }

# Why.
[gaps.h723]
A = "T8, until then B"

[retired]
'''


def case(name, checklist, boards=(), targets=('bench',), capabilities=(), **more):
    return dict(nodeid=f'test_x.py::{name}', checklist=checklist, boards=boards, targets=targets,
                **dict(dict(capabilities=capabilities, auxes=()), **more))


CASES = [case('a1', ('A',), ('esp32s3',), ('vdev', 'bench')), case('a2', ('A',), ('esp32s3',)),
         case('b', ('B',), ('h723',), capabilities=('loader',))]


class LedgerTest(unittest.TestCase):
    def ledger(self, text=TEXT):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / 'coverage.toml'
        path.write_text(text, encoding='utf-8')
        return path

    def problems(self, cases, text=TEXT):
        return problems(load_ledger(self.ledger(text)), cases, KINDS)

    def test_counts_match(self):
        self.assertEqual(count(CASES), {'A': {'vdev': 1, 'esp32s3': 2}, 'B': {'h723': 1}})
        self.assertEqual(self.problems(CASES), [])

    def test_a_lost_id_target_or_case_is_a_problem(self):
        for left, text in ((CASES[:2], 'B is proved by no case'),
                           ([dict(CASES[0], targets=('bench',)), *CASES[1:]], 'A@vdev is proved by no case'),
                           ([CASES[0], CASES[2]], "A: the ledger has {'vdev': 1, 'esp32s3': 2}, the cases give"),
                           ([*CASES, case('c', (), ('h723',))], 'test_x.py::c names no checklist ID'),
                           ([*CASES, case('c', ('C',), ('h723',))], 'C: the ledger has no row')):
            with self.subTest(text=text):
                self.assertIn(text, '\n'.join(self.problems(left)))

    def test_a_retired_id_or_target_needs_a_reason(self):
        path = self.ledger(TEXT + 'B = "the loader is gone"\n"A@vdev" = "not simulated any more"\n')
        cases = [dict(CASES[0], targets=('bench',)), CASES[1]]
        self.assertTrue(update(cases, path))
        self.assertEqual(problems(load_ledger(path), cases, KINDS), [])
        self.assertIn('[retired] names B, which a case still proves', '\n'.join(
            problems(load_ledger(path), [*cases, CASES[2]], KINDS)))
        with self.assertRaisesRegex(ValueError, 'retired.B needs a reason'):
            load_ledger(self.ledger(TEXT + 'B = " "\n'))

    def test_update_refuses_a_loss_and_keeps_everything_but_the_counts(self):
        path = self.ledger()
        for cases, gone in ((CASES[:2], 'B'), ([dict(CASES[0], targets=('bench',)), *CASES[1:]], 'A@vdev')):
            with self.assertRaisesRegex(ValueError, f'reason in .*: {gone}'):
                update(cases, path)
        self.assertEqual(path.read_text(encoding='utf-8'), TEXT)
        self.assertFalse(update(CASES, path))
        self.assertTrue(update([*CASES, case('c', ('C',), ('h723',))], path))
        self.assertEqual(path.read_text(encoding='utf-8'), TEXT.replace('B = { h723 = 1 }\n',
                                                                        'B = { h723 = 1 }\nC = { h723 = 1 }\n'))

    def test_a_case_with_an_aux_counts_for_its_pairs_and_needs_no_gap(self):
        path, pair = self.ledger(), case('boot', ('P',), ('h723+f411:spi',), auxes=('f411',))
        self.assertTrue(update([*CASES, pair], path))
        self.assertIn('P = { "h723+f411:spi" = 1 }\n', path.read_text(encoding='utf-8'))
        self.assertEqual(problems(load_ledger(path), [*CASES, pair], KINDS), [])
        self.assertIn('P is proved by no case', '\n'.join(problems(load_ledger(path), CASES, KINDS)))

    def test_a_gap_must_name_a_known_board_and_a_case_it_does_not_run(self):
        ran = [*CASES, case('a3', ('A',), ('h723',))]
        self.assertIn('[gaps.h723] names A, which h723 runs', self.problems(ran))
        text = TEXT.replace('[retired]', '[gaps.f411]\nB = "T8"\nC = "T8"\n\n[retired]')
        found = self.problems(CASES, text)
        self.assertIn('[gaps.f411] is no main board of bench.boards', found)
        self.assertIn('[gaps.f411] names C, which no case proves', found)
        with self.assertRaisesRegex(ValueError, 'unknown table'):
            load_ledger(self.ledger(TEXT + '[gap]\n'))

    def test_every_id_a_gap_leaves_out_needs_its_own_gap(self):
        both = case('both', ('A', 'C'), ('esp32s3',))
        message = 'test_x.py::both does not run on h723, but C has no line in [gaps.h723]'
        self.assertIn(message, self.problems([*CASES, both]))
        gapped = TEXT.replace('[retired]', 'C = "T8"\n\n[retired]')
        self.assertNotIn(message, self.problems([*CASES, both], gapped))
        # Another case proves C there.
        self.assertNotIn(message, self.problems([*CASES, both, case('c', ('C',), ('h723',))]))
        # A shared case that a board leaves out without any gap, for example for its image.
        self.assertIn('test_x.py::c does not run on h723, but C has no line in [gaps.h723]',
                      self.problems([*CASES, case('c', ('C',), ('esp32s3',))]))
        # A capability that the board lacks needs none.
        self.assertFalse([line for line in self.problems([*CASES, case('c', ('C',), ('esp32s3',),
                                                                       capabilities=('two-cores',))])
                          if 'does not run on' in line])

    def test_a_skipped_case_proves_nothing(self):
        self.assertIn('B is proved by no case and has no line in [retired]',
                      self.problems([*CASES[:2], dict(CASES[2], skipped=True)]))

    def test_parity_lists_the_gaps_of_each_board(self):
        self.assertEqual(parity(load_ledger(self.ledger()), KINDS),
                         'esp32s3: 0 shared IDs not run yet\nh723: 1 shared IDs not run yet\n  A: T8, until then B')
