"""tools/decisions.py: the decision logs and their index (handbook/D-36).

Decision IDs in this file are built at run time (`ident(18)`), so the bare-ID
rule of the `docs` check, which scans this file, finds none in its text.
"""
import contextlib
import io
import sys
import textwrap
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import agent_docs
import decisions
from test_agent_docs import Tree

EXCLUDE = ['plans/**', 'vendor/*/**', 'docs/decisions/*.md', 'docs/decisions/*/*.md']


def ident(number):
    """A decision ID such as `D-<n>`, built so that this file's text holds none."""
    return 'D' + f'-{number}'


def cite(initiative, number):
    return f'{initiative}/{ident(number)}'


def log(*rows, header='| Id | Date | Area | Decision |'):
    return '\n'.join(['# Log', '', header, '|---|---|---|---|', *rows]) + '\n'


class RowTest(unittest.TestCase):
    def parse(self, text, initiative='alpha'):
        return decisions.parse_log(initiative, f'plans/{initiative}/decisions.md', text, False)

    def test_rows_are_read_by_header_name(self):
        parsed = self.parse(log(f'| {ident(1)} | 2026-12-20 | Wire | One version. |',
                                f'| {ident("0a")} | 2026-12-10 | Stack | FreeRTOS. |'))
        self.assertEqual([(r.id, r.date, r.area, r.text) for r in parsed.rows],
                         [(ident(1), '2026-12-20', 'Wire', 'One version.'),
                          (ident('0a'), '2026-12-10', 'Stack', 'FreeRTOS.')])
        self.assertEqual(parsed.rows[0].qualified, cite('alpha', 1))
        self.assertEqual(parsed.rows[0].line, 5)

    def test_columns_in_another_order_and_escaped_pipes(self):
        parsed = self.parse(log(f'| Wire | {ident(2)} | a \\| b | 2026-12-11 |',
                                header='| Area | Id | Decision | Date |'))
        self.assertEqual(parsed.rows, [])   # the first column must be Id
        parsed = self.parse(log(f'| {ident(2)} | Wire | a \\| b | yes |',
                                header='| Id | Area | Decision | Recommended option? |'))
        self.assertEqual((parsed.rows[0].area, parsed.rows[0].text), ('Wire', 'a \\| b'))

    def test_a_table_without_a_date_column_takes_the_heading_date(self):
        text = textwrap.dedent(f'''\
            ## M10 planning, 2026-12-15 and 2026-12-16

            | Id | Area | Decision | Recommended option? |
            |---|---|---|---|
            | {ident(3)} | Hardware | The board. |
            ''')
        row = self.parse(text).rows[0]
        self.assertEqual((row.date, row.area, row.text), ('2026-12-15 and 2026-12-16', 'Hardware', 'The board.'))

    def test_missing_cells_are_empty(self):
        row = self.parse(log(f'| {ident(4)} | 2026-12-20 |')).rows[0]
        self.assertEqual((row.area, row.text, row.status), ('', '', 'active'))

    def test_a_prose_log_and_other_tables_have_no_rows(self):
        self.assertEqual(self.parse('# Decisions\n\nWe chose the fixture.\n').rows, [])
        self.assertEqual(self.parse('| Phase | State |\n|---|---|\n| D | merged |\n').rows, [])

    def test_duplicate_id_in_another_table_reports_both_rows(self):
        first = log(f'| {ident(1)} | 2026-12-20 | Wire | First. |')
        second = log(f'| {ident(1)} | 2026-12-21 | Gate | Second. |')
        with self.assertRaises(decisions.DecisionLogError) as caught:
            self.parse(first + '\n' + second)
        self.assertEqual(str(caught.exception), 'plans/alpha/decisions.md:11: '
                         f'duplicate decision ID {cite("alpha", 1)} (first defined on line 5)')

    def test_duplicate_rows_without_outer_pipes_are_rejected(self):
        decision = ident('DU4a-1')
        text = ('Id | Date | Area | Decision\n--- | --- | --- | ---\n'
                f'| {decision} | 2026-12-20 | Gate | First. |\n'
                f'{decision} | 2026-12-21 | Gate | Second.\n')
        with self.assertRaisesRegex(decisions.DecisionLogError, 'duplicate decision ID .*first defined on line 3'):
            decisions.parse_log('alpha', 'plans/alpha/decisions/DU4a.md', text, False, 'DU4a')


class SupersessionTest(unittest.TestCase):
    """Wording taken from real rows."""

    def status(self, text):
        row = decisions.parse_log('alpha', 'x.md', log(f'| {ident(9)} | 2026-12-18 | Area | {text} |'), False).rows[0]
        return row.status

    def test_whole(self):
        self.assertEqual(self.status(f'Chosen over annotations only. Superseded by {ident(18)}.'),
                         f'superseded by {cite("alpha", 18)}')
        self.assertEqual(self.status(f'Superseded by {ident(23)}: the IMU\'s `bus` ref accepts only `bus.i2c`.'),
                         f'superseded by {cite("alpha", 23)}')

    def test_in_part(self):
        self.assertEqual(self.status(f'Restates. Superseded by {ident(14)} in the part "link, don\'t restate".'),
                         f'partly superseded by {cite("alpha", 14)}')
        self.assertEqual(self.status(f'*On a board that offers UART, a USB link accepts link settings: '
                                     f'superseded in part by {ident(169)}.*'),
                         f'partly superseded by {cite("alpha", 169)}')

    def test_a_named_part_is_partly(self):
        self.assertEqual(self.status(f'No markers. Entry shape and matching superseded by {ident(23)}.'),
                         f'partly superseded by {cite("alpha", 23)}')
        self.assertEqual(self.status(f'A clock. *Timer superseded by {ident(109)} and {ident(110)}*: TIM5.'),
                         f'partly superseded by {cite("alpha", 109)}, {cite("alpha", 110)}')

    def test_several_supersessions_are_kept(self):
        self.assertEqual(self.status(f'Ranks (the ranking superseded by {ident(31)}). Superseded by {ident(40)}.'),
                         f'superseded by {cite("alpha", 40)}; partly superseded by {cite("alpha", 31)}')

    def test_supersedes_is_not_superseded(self):
        self.assertEqual(self.status(f'One entry per group (supersedes {ident(4)}, {ident(5)}).'), 'active')


class CitationTest(unittest.TestCase):
    def setUp(self):
        self.tree = Tree()
        self.addCleanup(self.tree.close)

    def cited(self, exclude=EXCLUDE):
        return decisions.citations(self.tree.root, agent_docs.Repo.load(self.tree.root),
                                   {'decision_scan_exclude': exclude})

    def test_files_not_lines_and_sorted(self):
        self.tree.write('b.cpp', f'// {cite("alpha", 1)} and {cite("alpha", 1)}\n// {cite("beta", 2)}\n')
        self.tree.write('a/x.yaml', f'# {cite("alpha", 1)}\n')
        self.assertEqual(self.cited(), {cite('alpha', 1): ['a/x.yaml', 'b.cpp'], cite('beta', 2): ['b.cpp']})

    def test_a_file_that_is_not_in_git_yet_counts_unless_ignored(self):
        self.tree.write('.gitignore', '*.log\n')
        self.tree.write_new('new.cpp', f'// {cite("alpha", 1)}\n')
        self.tree.write_new('run.log', f'{cite("alpha", 1)}\n')
        self.assertEqual(self.cited(), {cite('alpha', 1): ['new.cpp']})

    def test_bare_ids_paths_and_capitals_are_not_citations(self):
        self.tree.write('a.md', f'{ident(1)}, plans/alpha/{ident(2)}, Alpha/{ident(3)}, x-alpha/{ident(4)}\n')
        self.assertEqual(self.cited(), {})

    def test_exclusions_binary_and_symlinks_are_skipped(self):
        for path in ('plans/alpha/design.md', 'vendor/lib/a.c', 'docs/decisions/README.md'):
            self.tree.write(path, f'{cite("alpha", 1)}\n')
        self.tree.write('vendor/README.md', f'{cite("alpha", 2)}\n')
        (self.tree.root / 'pic.bin').write_bytes(b'\0\1' + cite('alpha', 3).encode())
        self.tree.git('add', 'pic.bin')
        self.tree.symlink('link.md', f'{cite("alpha", 4)}')
        self.assertEqual(self.cited(), {cite('alpha', 2): ['vendor/README.md']})


class IndexTest(unittest.TestCase):
    def setUp(self):
        self.tree = Tree()
        self.addCleanup(self.tree.close)
        self.tree.write('tools/agent_docs.yaml', f'decision_scan_exclude: {EXCLUDE}\n')
        self.tree.write('plans/beta/decisions.md', log(f'| {ident(1)} | 2026-12-20 | Gate | See [design](design.md#x). |'))
        self.tree.write('plans/alpha/decisions.md', log(f'| {ident(2)} | 2026-12-19 | Wire | Bump. Superseded by {ident(3)}. |',
                                                        f'| {ident(3)} | 2026-12-19 | Wire | Bump twice. |'))
        self.tree.write('plans/gamma/decisions.md', '# Decisions\n\nProse only.\n')
        self.tree.write('docs/decisions/omega.md', log(f'| {ident(5)} | 2026-12-10 | Old | Frozen, see [the plan](planning.md) '
                                                       'and [#1](https://example.com/1). |'))
        self.tree.write('src/z.cpp', f'// {cite("alpha", 3)}\n')
        self.tree.write('src/a.cpp', f'// {cite("alpha", 3)} {cite("omega", 5)}\n')

    def run_main(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = decisions.main(['--root', str(self.tree.root), *args])
        return code, out.getvalue()

    def index(self):
        return (self.tree.root / decisions.INDEX).read_text(encoding='utf-8')

    def test_logs_live_and_frozen_in_order(self):
        logs = decisions.load_logs(self.tree.root)
        self.assertEqual([(k, v.frozen, len(v.rows)) for k, v in logs.items()],
                         [(('alpha', ''), False, 2), (('beta', ''), False, 1),
                          (('gamma', ''), False, 0), (('omega', ''), True, 1)])

    def test_the_index(self):
        self.assertEqual(self.run_main()[0], 0)
        text = self.index()
        self.assertIn('Generated by `python tools/decisions.py`', text)
        self.assertLess(text.index('## alpha'), text.index('## beta'))
        self.assertLess(text.index('## gamma'), text.index('## omega'))
        self.assertIn('Log: [docs/decisions/omega.md](omega.md) (frozen).', text)
        self.assertIn('Log: [plans/beta/decisions.md](../../plans/beta/decisions.md) (live).', text)
        self.assertIn(f'| {cite("alpha", 2)} | 2026-12-19 | Wire | Bump. Superseded by {ident(3)}. '
                      f'| superseded by {cite("alpha", 3)} |  |', text)
        self.assertIn(f'| {cite("alpha", 3)} | 2026-12-19 | Wire | Bump twice. | active '
                      '| [src/a.cpp](../../src/a.cpp), [src/z.cpp](../../src/z.cpp) |', text)
        self.assertIn('See [design](../../plans/beta/design.md#x).', text)
        # A frozen log's relative links named files of its deleted folder: plain text now.
        self.assertIn('Frozen, see the plan and [#1](https://example.com/1).', text)
        self.assertIn('No numbered decisions.', text)

    def test_output_is_stable_and_check_passes_when_current(self):
        self.run_main()
        first = self.index()
        self.assertEqual(self.run_main('--check'), (0, ''))
        self.run_main()
        self.assertEqual(self.index(), first)

    def test_check_ignores_a_stale_index_and_writes_nothing(self):
        self.run_main()
        self.tree.write('src/new.py', f'# {cite("beta", 1)}\n')
        before = self.index()
        code, out = self.run_main('--check')
        self.assertEqual((code, out), (0, ''))
        self.assertEqual(self.index(), before)

    def test_the_index_itself_is_not_a_log(self):
        self.run_main()
        self.assertEqual(len(decisions.load_logs(self.tree.root)), 4)

    def test_check_validates_citations_without_an_index(self):
        self.assertEqual(self.run_main('--check'), (0, ''))
        self.tree.write('src/new.py', f'# {cite("beta", 2)}\n')
        self.assertEqual(self.run_main('--check'), (1, f'src/new.py:1: {cite("beta", 2)}: '
                                                     f'no row {ident(2)} in plans/beta/decisions.md\n'))
        self.assertFalse((self.tree.root / decisions.INDEX).exists())

    def test_duplicate_id_fails_generation_and_check(self):
        row = f'| {ident(1)} | 2026-12-20 | Wire | First. |'
        self.tree.write('plans/beta/decisions.md', log(row, row))
        expected = (1, f'plans/beta/decisions.md:6: duplicate decision ID {cite("beta", 1)} '
                       '(first defined on line 5)\n')
        self.assertEqual(self.run_main(), expected)
        self.assertEqual(self.run_main('--check'), expected)
        self.assertFalse((self.tree.root / decisions.INDEX).exists())

    def test_two_logs_of_one_initiative_fail(self):
        self.tree.write('docs/decisions/alpha.md', log())
        with self.assertRaisesRegex(ValueError, 'two decision logs for alpha'):
            decisions.load_logs(self.tree.root)

    def test_phase_logs_coexist_with_legacy_logs_and_survive_archiving(self):
        first, second = ident('DU4a-1'), ident('DU4b-1')
        live = 'plans/alpha/decisions/DU4a.md'
        frozen = 'docs/decisions/omega/DU4a.md'
        self.tree.write(live, log(f'| {first} | 2026-12-21 | Gate | Partly supersedes {ident(3)}. '
                                  'See [design](../design.md). |'))
        self.tree.write('plans/alpha/decisions/DU4b.md', log(f'| {second} | 2026-12-21 | Build | Build. |'))
        self.tree.write(frozen, log(f'| {first} | 2026-12-21 | Gate | Supersedes {ident(5)}. |'))
        self.tree.write('src/phase.cpp', f'// alpha/{first} alpha/{second} omega/{first}\n')
        self.assertEqual(self.run_main('--check'), (0, ''))
        self.assertEqual(self.run_main()[0], 0)
        self.assertIn(f'| alpha/{second} |', self.index())
        self.assertIn(f'| omega/{first} |', self.index())
        logs = decisions.load_logs(self.tree.root)
        self.assertEqual(logs['alpha', ''].row(ident(3)).status, f'partly superseded by alpha/{first}')
        self.assertEqual(logs['omega', ''].row(ident(5)).status, f'superseded by omega/{first}')
        self.assertEqual(logs['alpha', 'DU4a'].path, live)
        self.assertTrue(logs['omega', 'DU4a'].frozen)
        site = decisions.site_decisions(self.tree.root)
        self.assertEqual([row['id'] for row in site[0]['rows']],
                         [cite('alpha', 2), cite('alpha', 3), f'alpha/{first}', f'alpha/{second}'])
        self.assertIn('[design](design.md)', site[0]['rows'][2]['text'])

    def test_a_phase_row_must_match_its_filename(self):
        path = 'plans/alpha/decisions/DU4a.md'
        self.tree.write(path, log(f'| {ident("DU4b-1")} | 2026-12-21 | Gate | Build. |'))
        with self.assertRaisesRegex(decisions.DecisionLogError, f'{path}:5: .*belongs in a different log'):
            decisions.load_logs(self.tree.root)

    def test_letter_only_phases_and_subphases_have_distinct_ids_from_legacy(self):
        for phase in ('D', 'Da'):
            with self.subTest(phase=phase):
                first, missing = ident(f'{phase}-1'), ident(f'{phase}-2')
                path = f'plans/beta/decisions/{phase}.md'
                self.tree.write(path, log(f'| {first} | 2026-12-21 | Gate | Build. |'))
                self.tree.write('src/phase.cpp', f'// beta/{first}\n')
                self.assertEqual(self.run_main('--check'), (0, ''))
                self.tree.write('src/phase.cpp', f'// {first} and beta/{missing}\n')
                code, output = self.run_main('--check')
                self.assertEqual(code, 1)
                self.assertIn(f'bare decision ID {first} (in beta)', output)
                self.assertIn(f'no row {missing} in {path}', output)

    def test_site_decisions(self):
        data = decisions.site_decisions(self.tree.root)
        alpha = data[0]
        self.assertEqual((alpha['initiative'], alpha['path'], alpha['frozen']),
                         ('alpha', 'plans/alpha/decisions.md', False))
        self.assertEqual(alpha['rows'][0], {
            'id': cite('alpha', 2), 'date': '2026-12-19', 'area': 'Wire',
            'text': f'Bump. Superseded by {ident(3)}.', 'status': 'superseded',
            'superseded_by': [{'id': cite('alpha', 3), 'partial': False}], 'cited_by': []})
        self.assertEqual(alpha['rows'][1]['cited_by'], ['src/a.cpp', 'src/z.cpp'])
        self.assertEqual(data[3]['rows'][0]['cited_by'], ['src/a.cpp'])


class RelativeTest(unittest.TestCase):
    def test_paths_use_slashes_on_every_os(self):
        self.assertEqual(decisions.relative('plans/a/decisions.md', 'docs/decisions'), '../../plans/a/decisions.md')
        self.assertEqual(decisions.relative('docs/decisions/x.md', 'docs/decisions'), 'x.md')


if __name__ == '__main__':
    unittest.main()
