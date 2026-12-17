"""tools/guide_sync.py: the guide's sync marker, areas and the change summary, with a fake git."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import guide_sync

ROOT = Path(__file__).resolve().parents[2]
OLD = 'a' * 40
NEW = 'b' * 40


class FakeGit:
    def __init__(self, head=NEW, log='', diff=''):
        self.answers = {'rev-parse': head + '\n', 'log': log, 'diff': diff, 'show': '2026-12-17\n'}
        self.calls = []

    def __call__(self, *args):
        self.calls.append(args)
        return self.answers[args[0]]


class GuideSyncTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / 'guide').mkdir()
        guide_sync.write_marker(OLD, '2026-12-15', self.root)

    def test_areas(self):
        self.assertEqual(guide_sync.area('host/cli/src/main.cpp'), 'Command line')
        self.assertEqual(guide_sync.area('host/gui/tests/test_x.cpp'), None)
        self.assertEqual(guide_sync.area('host/gui/qml/Main.qml'), 'Desktop app')
        self.assertEqual(guide_sync.area('guide/src/data/generated.json'), 'Guide data (generated)')
        self.assertEqual(guide_sync.area('guide/src/content/docs/cli.mdx'), 'Guide (already edited)')
        self.assertEqual(guide_sync.area('firmware/test/native/t.cpp'), None)
        self.assertEqual(guide_sync.area('tools/bench_fw.py'), 'Flashing and updates')
        self.assertEqual(guide_sync.area('tools/validate.py'), None)
        self.assertEqual(guide_sync.area('host/CLAUDE.md'), None)
        self.assertEqual(guide_sync.area('protocol/test/test_defs.cpp'), None)
        self.assertEqual(guide_sync.area('protocol/include/drivelink/protocol/defs.hpp'), None)
        self.assertEqual(guide_sync.area('host/libdrivelink/tests/t.cpp'), None)
        self.assertEqual(guide_sync.area('LICENSE'), 'Other')

    def test_merged_prs(self):
        lines = [f'{NEW} Merge pull request #304 from drivelinkorg/codex/153-imu-shared-i2c',
                 f'{OLD} Fix the thing (#12)', f'{OLD} A direct commit']
        self.assertEqual([n for n, _ in guide_sync.merged_prs(lines)], [304, 12])

    def test_marker_round_trip_and_validation(self):
        self.assertEqual(guide_sync.read_marker(self.root)['commit'], OLD)
        (self.root / guide_sync.MARKER).write_text(json.dumps({'commit': 'abc'}), encoding='utf-8')
        with self.assertRaises(ValueError):
            guide_sync.read_marker(self.root)

    def test_status_up_to_date(self):
        lines = guide_sync.status(run=FakeGit(head=OLD), root=self.root)
        self.assertIn('Up to date', lines[-1])

    def test_status_groups_changes(self):
        git = FakeGit(log=f'{NEW} Merge pull request #7 from o/x\n{OLD} Direct\n',
                      diff='host/cli/a.cpp\nhost/cli/b.cpp\nplans/x.md\nprotocol/defs/core.yaml\n')
        text = '\n'.join(guide_sync.status(files=True, run=git, root=self.root))
        self.assertIn('2 first-parent commits since the marker, 1 merged PRs', text)
        self.assertIn('#7  Merge pull request #7', text)
        self.assertIn('(1 not user-facing left out)', text)
        self.assertIn('  Command line: 2\n    host/cli/a.cpp', text)
        self.assertIn('Protocol definitions (modules, settings, codes): 1', text)
        self.assertIn(('log', '--first-parent', '--format=%H %s', f'{OLD}..{NEW}'), git.calls)

    def test_mark_writes_the_resolved_commit(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            guide_sync.main(['mark', 'origin/main'], run=FakeGit(head=NEW), root=self.root)
        self.assertEqual(guide_sync.read_marker(self.root), {**guide_sync.read_marker(self.root),
                                                            'commit': NEW, 'date': '2026-12-17'})

    def test_the_repository_marker(self):
        marker = guide_sync.read_marker(ROOT)
        self.assertRegex(marker['commit'], r'^[0-9a-f]{40}$')


if __name__ == '__main__':
    unittest.main()
