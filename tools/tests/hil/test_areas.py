"""The table of code areas: its reader, and the cases it names against the ledger and the collected ones (hw_tests/D-79)."""
import datetime
import unittest

from runner_fakes import real_cases  # first: it puts tools/ on the path
from bench.boards import ADAPTERS, PAIRS
from bench.ledger import load_ledger
from hilrun import areas, uses
from hilrun.listing import other_checks
from hilrun.selection import images_of
from validation import config
import yaml

ONE = '''
ignored = ["*.md"]
[startup]
esp32s3 = "S"
h723 = "H"
[[area]]
name = "Motor"
about = "The motor"
cases = ["A"]
portable = ["src/motor/"]
platform = ["src/*_idf.cpp"]
'''


class ReaderTests(unittest.TestCase):
    def test_the_first_area_that_holds_a_path_wins(self):
        table = areas.parse(ONE + '[[area]]\nname = "Rest"\nabout = "The rest"\nreason = "none"\nportable = ["src/"]\n')
        self.assertEqual([area and area.name for area in map(table.find, (
            'src/motor/a.cpp', 'src/x_idf.cpp', 'src/deep/x_idf.cpp', 'src/motor.cpp', 'other/a.cpp'))],
            ['Motor', 'Motor', 'Rest', 'Rest', None])
        self.assertEqual((table.areas[0].cases, table.areas[1].reason, table.ignored), (('A',), 'none', ('*.md',)))
        self.assertTrue(areas.matches('docs/x.md', table.ignored))

    def test_a_wrong_table_is_refused_with_the_name_of_the_area(self):
        area = ONE[ONE.index('[[area]]'):]
        for text, message in (
                (ONE + area, 'two areas have the name Motor'),
                (ONE + 'suite = "x"', 'Motor: unknown key suite'),
                (ONE.replace('cases = ["A"]', ''), 'Motor: name its cases, or give the reason'),
                (ONE + 'reason = "x"', 'Motor: name its cases, or give the reason'),
                (ONE.replace('["A"]', '"A"'), 'Motor: cases must be a list of strings'),
                (ONE.replace('["A"]', '["A", "A"]'), 'Motor: cases names something twice'),
                (ONE.replace('about = "The motor"', ''), 'Motor: `about`'),
                (ONE + 'boards = ["f411"]', 'Motor: `boards` are esp32s3, h723'),
                (ONE.replace('portable = ["src/motor/"]\nplatform = ["src/*_idf.cpp"]', ''), 'Motor: it holds no path'),
                (ONE.replace('name = "Motor"', ''), 'an area has no name'),
                (ONE.replace('h723 = "H"', ''), 'names one case for each of esp32s3, h723'),
                ('suites = 1\n' + ONE, 'unknown key suites')):
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                areas.parse(text)

    def test_an_area_is_free_with_a_date_a_pr_and_proofs(self):
        free = 'free = { since = 2026-12-30, pr = 594, proofs = ["a.yaml"] }'
        area = areas.parse(ONE + free).areas[0]
        self.assertEqual(area.free, areas.Free(datetime.date(2026, 12, 30), 594, ('a.yaml',)))
        self.assertIsNone(areas.parse(ONE).areas[0].free)
        for text, message in (
                (ONE + free + '\nsafety = true', 'Motor: it can\'t be free, since it holds safety code'),
                (ONE.replace('portable = ["src/motor/"]', '') + free, 'Motor: it can\'t be free, since it holds no portable'),
                (ONE + 'free = true', 'Motor: `free` holds since, pr and proofs'),
                (ONE + free.replace('pr = 594, ', ''), 'Motor: `free` holds since, pr and proofs'),
                (ONE + free.replace('594', '0'), 'Motor: `free` needs a date'),
                (ONE + free.replace('2026-12-30', '"today"'), 'Motor: `free` needs a date'),
                (ONE + free.replace('"a.yaml"', ''), 'Motor: `free` needs a date'),
                (ONE + 'safety = 1', 'Motor: `safety` is true or false')):
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                areas.parse(text)

    def test_the_main_comes_from_the_inputs_of_its_ci_builds(self):
        for path, mains in (('firmware/components/core/src/safety.cpp', {'esp32s3', 'h723'}),
                            ('firmware/components/core/README.md', set()),
                            ('firmware/targets/esp32s3/main/main.cpp', {'esp32s3'}),
                            ('firmware/test/uart_comm/main/CMakeLists.txt', {'esp32s3'}),
                            ('vendor/freertos_kernel/tasks.c', {'h723'}),
                            # mod_aux_link includes the claim table of the aux controllers.
                            ('aux_controller/common/include/drivelink/aux_common/channel_claims.hpp', {'esp32s3', 'h723'}),
                            ('host/cli/src/main.cpp', set()), ('fixture/src/main.cpp', set()),
                            # In the inputs of every check, so they say nothing.
                            ('tools/validation/checks.py', set()), ('tools/setup_linux.sh', set())):
            with self.subTest(path):
                self.assertEqual(areas.mains_that_build(path), mains)


class TableTests(unittest.TestCase):
    """The committed table against the cases."""

    @classmethod
    def setUpClass(cls):
        cls.table = areas.load()

    def test_the_mains_are_those_of_the_bench(self):
        self.assertEqual(set(areas.BUILDS), set(ADAPTERS))

    def test_every_id_is_in_the_ledger_and_has_a_case_on_a_main_or_a_pair(self):
        ledger = load_ledger().cases
        for area in self.table.areas:
            with self.subTest(area.name):
                mains = area.boards or (*ADAPTERS, *PAIRS)
                self.assertEqual([name for name in area.cases if not set(ledger.get(name, ())) & set(mains)], [])
        for kind, name in self.table.startup.items():
            self.assertIn(kind, ledger[name])

    def test_every_case_of_a_main_is_in_an_area_that_concerns_it(self):
        """That its own test file selects it isn't enough: a change of the firmware has to reach the case."""
        for kind in ADAPTERS:
            named = {name for area in self.table.areas if area.concerns(kind) for name in area.cases}
            left = {name for case in real_cases() if images_of(case, kind) and not named & set(case['checklist'])
                    for name in case['checklist']}
            with self.subTest(kind):
                self.assertEqual(left, set(), 'add these IDs to an area of tools/hilrun/areas.toml')

    def test_the_case_table_of_the_catalog_names_the_right_ids(self):
        """tools/faults/cases.yaml: its IDs decide which proofs an area needs."""
        listed = yaml.safe_load((config.ROOT / 'tools/faults/cases.yaml').read_text(encoding='utf-8'))['cases']
        real = {}
        for case in real_cases():
            real.setdefault(case['nodeid'].partition('[')[0], set()).update(case['checklist'])
        # test_uart_comm.py takes its tests over from the campaign's own file.
        folders = (('host/test/hil/', ''), ('firmware/test/uart_comm/pytest_uart_comm.py', 'test_uart_comm.py'))
        for name, case in listed.items():
            nodes = case['node'] if isinstance(case['node'], list) else [case['node']]
            for old, new in folders:
                nodes = [new + node.removeprefix(old) if node.startswith(old) else node for node in nodes]
            with self.subTest(name):
                for node in nodes:
                    self.assertIn(case['id'], real[node])
                if len(nodes) > 1:
                    self.assertEqual(set(nodes), {node for node, ids in real.items() if case['id'] in ids})

    def test_the_checks_by_hand_are_listed(self):
        self.assertLessEqual({path for area in self.table.areas for path in area.by_hand},
                             {check['path'] for check in other_checks()})

    def test_the_shared_harness_selects_the_short_set(self):
        """Of all that conftest.py, _helpers.py, bench/__init__.py and hil.py import, only the fixture has its own area."""
        short = next(area for area in self.table.areas if area.name == 'Shared host and harness')
        self.assertEqual({path for path in uses.Uses().shared if self.table.find(path) is not short},
                         {'host/test/bench/fixture.py'})
        for kind in ADAPTERS:
            self.assertIn(self.table.startup[kind], short.cases)


if __name__ == '__main__':
    unittest.main()
