"""Golden files for tools/dup.py's reports (data/basic/golden), on the canned jscpd reports.

The scenario has one copy of each state a change can cause: known, changed, grown, new and
stale, plus a near-miss group and a semantic one. To refresh the golden files after a deliberate
change, run this file with DUP_REGENERATE=1 and review the diff.
"""
import dataclasses
import os
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import dup
from test_dup import P, Folder, canned_pairs

GOLDEN = Path(__file__).resolve().parent / 'data' / 'basic' / 'golden'
LINES = {'fw/core/a.cpp': 120, 'fw/core/b.cpp': 80, 'fw/core/c.cpp': 40, 'fw/drv/d.cpp': 50, 'fw/drv/g.cpp': 60,
         'fw/drv/h.cpp': 30, 'host/gui/e.qml': 90, 'tools/p.py': 20, 'tools/q.py': 20, 'tools/w.py': 70,
         'tools/x.py': 15, 'tools/self.py': 30}


class ReportsTest(Folder):
    def result(self, level):
        entries = self.init()
        base = dup.Base(dup.groups_from_pairs([pair for pair in canned_pairs() if pair.kind in dup.GATE_KINDS]), entries)
        pairs = []
        for pair in canned_pairs():
            if pair.key == '4444dddd4444dddd':                       # removed: stale
                continue
            if pair.key == '2222bbbb2222bbbb':                       # grown
                pair = dataclasses.replace(pair, tokens=95)
            if pair.a.file == 'fw/drv/g.cpp' and pair.kind == 'exact':   # edited: changed
                pair = dataclasses.replace(pair, a=P('fw/drv/g.cpp', 5, 11), b=P('fw/drv/h.cpp', 5, 11), key='5555')
            pairs.append(pair)
        pairs.append(dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777'))   # new
        entries[0] = dataclasses.replace(entries[0], category='coincidental', reason='two drivers')
        result = dup.evaluate(self.paths, level, pairs, entries, self.components, self.dir / 'out', base)
        result.out.mkdir(parents=True, exist_ok=True)
        dup.write_reports(result, LINES)
        return result

    def check(self, result, name, golden):
        text = (result.out / name).read_text(encoding='utf-8')
        path = GOLDEN / golden
        if os.environ.get('DUP_REGENERATE'):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8', newline='\n')
        self.assertEqual(text, path.read_text(encoding='utf-8'), f'{name} differs from {path}')

    def test_gate_reports(self):
        result = self.result('gate')
        self.assertEqual(result.counts(), {'new': 1, 'grown': 1, 'changed': 1, 'stale': 1, 'out of date': 0,
                                           'known': 1, 'reported': 2})
        for name in (dup.TEXT_REPORT, dup.JSON_OUT, dup.SUMMARY):
            self.check(result, name, name)

    def test_nightly_summary_lists_expired_entries(self):
        entries = self.init()
        entries[0] = dataclasses.replace(entries[0], category='temporary', reason='r',
                                         extra={'issue': 'https://x.test/1', 'expires': '2020-01-01'})
        result = dup.evaluate(self.paths, 'nightly', canned_pairs(), entries, self.components, self.dir / 'out')
        result.out.mkdir(parents=True, exist_ok=True)
        dup.write_reports(result, LINES)
        self.check(result, dup.SUMMARY, 'nightly-summary.md')


if __name__ == '__main__':
    unittest.main()
