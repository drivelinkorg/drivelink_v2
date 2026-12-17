"""tools/phases.py: status tables, derived phase state, the next phase and sync, with a fake gh."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import phases

ROOT = Path(__file__).resolve().parents[2]

WORKFLOW = """---
name: Demo work
prefix: X
branch_prefix: demo_work
base: main
roadmap: roadmap.md
state: active
---

# Demo work — Workflow
"""

STATUS = """# Demo — Status

| Other | Table |
|---|---|
| not | phases |

| Phase | Scope | Depends on | D | I | State | PR |
|---|---|---|---|---|---|---|
| X0 | Plans | | 2 | 6 | merged | [#10](https://github.com/o/r/pull/10) |
| X1 | First | X0 | 5 | 8 | in progress | |
| X2 | Second, `a \\| b` | X1 | 4 | 5 | planned | |
| X3 | Third | X0, other:Y1 | 3 | 3 | planned | |
| X4 | Fourth | X0 | 3 | 3 | paused (no board) | |

Notes after the table.
"""


def pr(number, state='OPEN', draft=False):
    return {'number': number, 'state': state, 'isDraft': draft,
            'url': f'https://github.com/o/r/pull/{number}', 'mergedAt': None, 'baseRefName': 'main'}


class FakeGh:
    def __init__(self, branches=None, numbers=None):
        self.branches = branches or {}
        self.numbers = numbers or {}
        self.calls = []

    def __call__(self, *args):
        self.calls.append(args)
        if args[:2] == ('pr', 'list'):
            return self.branches.get(args[args.index('--head') + 1], [])
        if args[:2] == ('pr', 'view'):
            return self.numbers[int(args[2])]
        raise AssertionError(args)


class PhasesTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.plans = self.root / 'plans' / 'demo_work'
        self.plans.mkdir(parents=True)
        (self.plans / 'workflow.md').write_text(WORKFLOW, encoding='utf-8')
        (self.plans / 'status.md').write_text(STATUS, encoding='utf-8')
        self.initiative = phases.find('demo_work', self.root)

    def run_main(self, *argv, run=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = phases.main(list(argv), root=self.root, run=run or FakeGh())
        return code, out.getvalue()

    def test_front_matter(self):
        settings = phases.front_matter(WORKFLOW)
        self.assertEqual(settings['branch_prefix'], 'demo_work')
        self.assertEqual(settings['prefix'], 'X')
        self.assertEqual(phases.front_matter('# no front matter'), {})
        with self.assertRaises(ValueError):
            phases.front_matter('---\nname: open\n')

    def test_parses_the_phase_table_only(self):
        _, rows = phases.parse_status(STATUS)
        self.assertEqual([row.phase for row in rows], ['X0', 'X1', 'X2', 'X3', 'X4'])
        self.assertEqual(rows[0].prs, [(10, 'https://github.com/o/r/pull/10')])
        self.assertEqual(rows[3].depends, ['X0', 'other:Y1'])
        self.assertEqual(rows[2].get('scope'), 'Second, `a \\| b`')
        with self.assertRaises(ValueError):
            phases.parse_status('| A | B |\n|---|---|\n')

    def test_offline_uses_the_row_text(self):
        _, _, _, rows = phases.load(self.initiative, offline=True, run=None)
        self.assertEqual([row.derived for row in rows], ['merged', 'in progress', 'planned', 'planned', 'paused'])
        ready, unknown = phases.next_phases(rows)
        self.assertEqual([row.phase for row in ready], ['X1', 'X3'])
        self.assertEqual(unknown, ['other:Y1'])

    def test_dependencies_in_another_initiative(self):
        other = self.root / 'plans' / 'other'
        other.mkdir()
        table = '| Phase | Scope | State | PR |\n|---|---|---|---|\n| Y1 | Done | {} | |\n'
        (other / 'status.md').write_text(table.format('planned'), encoding='utf-8')
        _, _, _, rows = phases.load(self.initiative, offline=True, run=None)
        resolve = phases.other_state(self.root)
        ready, unknown = phases.next_phases(rows, resolve)
        self.assertEqual(([row.phase for row in ready], unknown), (['X1'], []))
        (other / 'status.md').write_text(table.format('merged'), encoding='utf-8')
        ready, unknown = phases.next_phases(rows, resolve)
        self.assertEqual(([row.phase for row in ready], unknown), (['X1', 'X3'], []))
        self.assertIsNone(resolve('other:Y9'))
        self.assertIsNone(resolve('missing:Y1'))

    def test_derives_state_from_prs_and_skips_done_rows(self):
        gh = FakeGh(branches={'demo_work-phase-x1': [pr(11, 'MERGED')], 'demo_work-phase-x2': [pr(12, draft=True)]})
        _, _, _, rows = phases.load(self.initiative, run=gh)
        self.assertEqual([row.derived for row in rows], ['merged', 'merged', 'draft', 'planned', 'paused'])
        looked_up = {call[call.index('--head') + 1] for call in gh.calls}
        self.assertEqual(looked_up, {'demo_work-phase-x1', 'demo_work-phase-x2', 'demo_work-phase-x3'})
        ready, _ = phases.next_phases(rows)
        self.assertEqual([row.phase for row in ready], ['X2', 'X3'])

    def test_linked_prs_win_over_the_branch(self):
        text = STATUS.replace('| in progress | |', '| in progress | [#20](https://github.com/o/r/pull/20), [#21](https://github.com/o/r/pull/21) |')
        (self.plans / 'status.md').write_text(text, encoding='utf-8')
        gh = FakeGh(numbers={20: pr(20, 'MERGED'), 21: pr(21, draft=False)})
        _, _, _, rows = phases.load(self.initiative, run=gh)
        self.assertEqual(rows[1].derived, 'ready')
        gh.numbers[21] = pr(21, 'MERGED')
        _, _, _, rows = phases.load(self.initiative, run=gh)
        self.assertEqual(rows[1].derived, 'merged')

    def test_a_closed_pr_does_not_count_as_merged(self):
        gh = FakeGh(branches={'demo_work-phase-x2': [pr(12, 'CLOSED')]})
        _, _, _, rows = phases.load(self.initiative, run=gh)
        self.assertEqual(rows[2].derived, 'closed')
        ready, _ = phases.next_phases(rows)
        self.assertNotIn('X2', [row.phase for row in ready])

    def test_sync_dry_run_then_write(self):
        gh = FakeGh(branches={'demo_work-phase-x1': [pr(11, 'MERGED')]})
        code, out = self.run_main('sync', 'demo_work', run=gh)
        self.assertEqual(code, 0)
        self.assertIn('X1: merged [#11](https://github.com/o/r/pull/11)', out)
        self.assertIn('dry run', out)
        self.assertEqual((self.plans / 'status.md').read_text(encoding='utf-8'), STATUS)

        code, out = self.run_main('sync', 'demo_work', '--write', run=gh)
        text = (self.plans / 'status.md').read_text(encoding='utf-8')
        self.assertIn('| X1 | First | X0 | 5 | 8 | merged | [#11](https://github.com/o/r/pull/11) |', text)
        self.assertIn('| X2 | Second, `a \\| b` | X1 | 4 | 5 | planned | |', text)
        self.assertTrue(text.endswith('Notes after the table.\n'))
        self.assertEqual(text.count('\n'), STATUS.count('\n'))

        code, out = self.run_main('sync', 'demo_work', run=gh)
        self.assertIn('up to date', out)

    def test_status_and_list_output(self):
        code, out = self.run_main('status', 'demo_work', '--offline')
        self.assertIn('Started: X1 (in progress)', out)
        self.assertIn('Next: X3', out)
        self.assertIn('check by hand): other:Y1', out)
        code, out = self.run_main('list')
        self.assertIn('demo_work', out)
        self.assertIn('1/5 rows merged', out)
        with self.assertRaises(SystemExit):
            phases.find('nothing', self.root)

    def test_the_repository_initiatives_parse(self):
        for initiative in phases.discover(ROOT):
            with self.subTest(initiative=initiative.folder):
                self.assertIn(initiative.state, ('active', 'paused', 'finished'))
                self.assertTrue(initiative.settings.get('branch_prefix'))
                _, rows = phases.parse_status((initiative.path / 'status.md').read_text(encoding='utf-8'))
                self.assertTrue(rows)
                ids = {row.phase.lower() for row in rows}
                resolve = phases.other_state(ROOT)
                for row in rows:
                    for dep in row.depends:
                        known = dep.lower() in ids or resolve(dep) is not None
                        self.assertTrue(known, f'{row.phase} depends on unknown {dep}')


if __name__ == '__main__':
    unittest.main()
