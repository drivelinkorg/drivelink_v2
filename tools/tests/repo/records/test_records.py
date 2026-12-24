"""What the plans and decision logs must keep true: the `docs` check runs these (tools/tests/repo/README.md)."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools'))
import decisions  # noqa: E402
import phases  # noqa: E402


class DecisionLogsTest(unittest.TestCase):
    def test_the_repository_logs_parse(self):
        logs = decisions.load_logs()
        self.assertGreaterEqual(len(logs['multi_controller'].rows), 178)
        self.assertTrue(logs['multi_controller'].frozen)
        self.assertEqual(logs['hil_automation'].rows, [])
        self.assertTrue(all(row.date for log_ in logs.values() for row in log_.rows))


class PhasesTest(unittest.TestCase):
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
