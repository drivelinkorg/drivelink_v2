"""Which cases a run holds: targets, groups, IDs and filters, against the real cases and made-up ones."""
from contextlib import redirect_stderr, redirect_stdout
import io
import os
import unittest
from unittest.mock import patch

from runner_fakes import FolderTest, bench_file, case, empty_report, real_cases, run_args  # first: it puts tools/ on the path
import hil
from bench import boards, load_inventory, write_json
from bench.groups import GROUPS
from bench.confirm import not_confirmed, withdraw
from bench.lock import LOCK_ENV
from hilrun import selection
from hilrun.events import event_stream
from hilrun.selection import Selection, by_groups, not_run_reasons, read_ids

EXAMPLE = hil.ROOT / 'docs/bench.example.toml'
S3, H723 = 'esp32s3', 'h723'
SPI, I2C, S3_AUX_I2C = boards.PAIRS


def picked(*groups, kind=S3, cases=None, **options):
    return [(found['nodeid'], image) for found, image in
            by_groups(kind, groups, **options).pick(real_cases() if cases is None else cases)]


class GroupTests(unittest.TestCase):
    def test_a_group_runs_its_cases_on_every_image_they_name(self):
        self.assertEqual({image for _, image in picked('safety')}, {'normal', 'bench'})
        link = picked('link')
        self.assertEqual(sum(image == 'hil-app' for _, image in link), 22)
        self.assertEqual(len(link), 23)
        self.assertEqual(len(picked('measured')), 9)
        self.assertEqual(len(picked('measured', kind=H723)), 9)
        self.assertEqual(len(picked('recovery', kind=H723)), 15)
        self.assertEqual(picked('recovery'), [])

    def test_the_groups_together_hold_every_case_of_a_board_once(self):
        for kind in (S3, H723):
            names = [entry for group in GROUPS for entry in picked(group, kind=kind)]
            self.assertEqual(sorted(names), sorted(set(names)))
            self.assertEqual(set(names), {entry for entry in picked('everything', kind=kind) if entry[1] != 'generic'})
            self.assertEqual({node for node, _ in names}, {found['nodeid'] for found in real_cases() if kind in found['boards']})

    def test_generic_repeats_the_cases_marked_for_it(self):
        cases = [case('a', generic=True), case('b', image='bench'), case('c'), case('vdev', targets=['vdev'], boards=())]
        self.assertEqual(picked('core', cases=cases), [('a', 'normal'), ('b', 'bench'), ('c', 'normal')])
        both = [('a', 'normal'), ('a', 'generic'), ('b', 'bench'), ('c', 'normal')]
        self.assertEqual(picked('core', cases=cases, generic=True), both)
        self.assertEqual(picked('everything', cases=cases), both)
        self.assertNotIn('generic', {image for _, image in picked('everything', kind=H723)})

    def test_the_generic_image_runs_the_agreed_cases(self):
        """hw_tests/D-82. No wired case is among them."""
        marked = {name for found in real_cases() if found['generic'] for name in found['checklist']}
        self.assertEqual(marked, {'HIL-CORE-SMOKE', 'HIL-CORE-LAYOUT', 'HIL-IDENTITY', 'HIL-STACK-NORMAL', 'HIL-CLOCK',
                                  'HIL-CAPTURE-MOCK', 'HIL-OTA'})
        self.assertEqual(len([image for _, image in picked('everything') if image == 'generic']), 8)

    def test_full_only_cases_are_not_run_in_a_run_of_groups(self):
        """hw_tests/D-81. They stay in the selection, so a run lists them with the reason."""
        self.assertEqual({name for found in real_cases() if found['full_only'] for name in found['checklist']},
                         {'HIL-CAPTURE-MOCK', 'HIL-TESTGEN-MOCK', 'HIL-MOTOR-MOCK', 'HIL-UART-APP'})
        inventory, long = load_inventory(EXAMPLE), case('a', full_only=True)
        for chosen, reasons in ((by_groups(S3, ['core']), ['only in everything']), (by_groups(S3, ['everything']), []),
                                (by_groups(S3, ['everything', 'core']), []), (Selection(S3, ids=frozenset({('a', 'normal')})), [])):
            self.assertEqual(chosen.pick([long]), [(long, 'normal')])
            self.assertEqual(not_run_reasons(long, 'normal', inventory, {'main': 'COM99'}, full=chosen.full), reasons)

    def test_an_unknown_group_is_refused_with_the_names(self):
        with self.assertRaisesRegex(ValueError, 'unknown group nightly; the groups are core, .*everything'):
            by_groups(S3, ['core', 'nightly'])


    def test_a_pair_runs_the_cases_that_name_its_aux_and_a_main_alone_none_of_them(self):
        """hw_tests/D-19."""
        cases = [case('bare', group='aux', boards=(S3, H723)), case('boot', group='aux', auxes=['f411'], boards=(SPI, I2C)),
                 case('hello', group='aux', auxes=['f411', 's3-aux'], boards=(I2C, S3_AUX_I2C))]
        for target, nodes in ((H723, ['bare']), (S3, ['bare']), (SPI, ['boot']), (I2C, ['boot', 'hello']), (S3_AUX_I2C, ['hello'])):
            for name in ('aux', 'everything'):
                self.assertEqual(picked(name, kind=target, cases=cases), [(node, 'normal') for node in nodes])
        self.assertEqual(picked('core', kind=SPI, cases=cases), [])
        for found in real_cases():
            self.assertEqual(bool(found['auxes']), any(target in boards.PAIRS for target in found['boards']), found['nodeid'])


class ReasonTests(FolderTest):
    def test_not_run_names_the_pins_the_equipment_and_the_approval(self):
        inventory = load_inventory(bench_file(self.folder))
        on_harness = load_inventory(bench_file(self.folder, 'fixture'))
        inventory.harness.roles['linked'] = 4
        pins = case('test.py::test_real', drives=['absent', 'linked'], pool=[11, 'ledc'])
        ports = {'main': 'COM99'}
        self.assertEqual(not_run_reasons(pins, 'normal', inventory, ports), [
            'missing-harness-role: absent', 'gpio-not-declared-unconnected: linked',
            'needs 11 eligible unconnected GPIOs for pool check'])
        for group in ('measured', 'recovery'):
            wired = case('test.py::test_wired', group=group, needs=('bare', 'fixture'))
            self.assertEqual(not_run_reasons(wired, 'normal', inventory, ports),
                             ['missing equipment: fixture'])
            self.assertEqual(not_run_reasons(wired, 'normal', on_harness, ports), [
                "harness 'fixture' is not confirmed: check its wires, then run `python tools/hil.py confirm fixture`"])
            self.assertEqual(not_run_reasons(wired, 'normal', on_harness, ports, confirmed=True), [])
        self.assertEqual(not_run_reasons(case('a'), 'normal', inventory, {'main': None}),
                         ['main protocol port unavailable'])

    def test_a_pair_needs_its_aux_in_the_file_and_connected(self):
        inventory, found = load_inventory(bench_file(self.folder), of_kind=H723), case('boot', auxes=['f411'], boards=(SPI,))
        for aux, reasons in (('COM98', []), (None, ['f411 console port unavailable'])):
            self.assertEqual(not_run_reasons(found, 'normal', inventory, {'main': 'COM99', 'aux': aux}, target=SPI), reasons)
        del inventory.auxes['f411']
        self.assertEqual(not_run_reasons(found, 'normal', inventory, {'main': 'COM99', 'aux': None}, target=SPI),
                         ['the bench file has no f411'])

    def test_the_ota_case_runs_on_the_normal_and_the_generic_image(self):
        ota, inventory = case('test_ota.py::test_ota', group='update'), load_inventory(EXAMPLE)
        reasons = [not_run_reasons(ota, image, inventory, {'main': 'COM99'}) for image in ('normal', 'generic')]
        self.assertEqual(reasons, [[], []])


class IdTests(FolderTest):
    def setUp(self):
        super().setUp()
        self.cases = [case('test_a.py::test_a[x y@1]', boards=(S3, H723), generic=True), case('test_b.py::test_b', image='bench'),
                      case('test_v.py::test_v', targets=['vdev'], boards=())]

    def ids(self, text, kinds=(S3,)):
        path = self.folder / 'ids.txt'
        path.write_text(text, encoding='utf-8')
        return read_ids(path, kinds, self.cases)

    def test_an_id_names_the_board_the_case_and_maybe_the_image(self):
        a = 'test_a.py::test_a[x y@1]'
        found = self.ids(f'# a comment\n\ns3 {a}\ns3 {a}@generic\n s3 test_b.py::test_b@bench \n')
        self.assertEqual(found, {S3: {(a, 'normal'), (a, 'generic'), ('test_b.py::test_b', 'bench')}})
        chosen = Selection(S3, ids=found[S3]).pick(self.cases)
        self.assertEqual([(entry['nodeid'], image) for entry, image in chosen],
                         [(a, 'normal'), (a, 'generic'), ('test_b.py::test_b', 'bench')])
        self.assertEqual(self.ids(f'h723 {a}\n', kinds=(S3, H723)), {S3: frozenset(), H723: {(a, 'normal')}})
        self.assertEqual(selection.parse_id(selection.case_id(H723, a, 'normal')), (H723, a, 'normal'))
        self.cases.append(case('test_p.py::test_p', boards=(SPI,)))
        self.assertEqual(self.ids('h723+f411:spi test_p.py::test_p\n', kinds=(H723, SPI)),
                         {H723: frozenset(), SPI: {('test_p.py::test_p', 'normal')}})

    def test_an_id_that_no_case_has_is_refused(self):
        for text, message in (('s3 test_gone.py::test_gone', 'no case has the ID s3 test_gone'),
                              ('s3 test_b.py::test_b@generic', 'no case has the ID'),  # a case of the bench image
                              ('s3 test_v.py::test_v', 'no case has the ID'),  # vdev only
                              ('h723 test_b.py::test_b', 'not on the target of this run'),
                              ('h723+f411:can test_b.py::test_b', 'is no case ID'),
                              ('test_b.py::test_b', 'is no case ID'), ('s3', 'is no case ID'), ('# none', 'names no case')):
            with self.subTest(text), self.assertRaisesRegex(ValueError, message):
                self.ids(text + '\n')


@patch('hilrun.free.judge', new=lambda base, worktree: None)  # it reads the base from Git, which a shallow checkout lacks
class RunSelectionTests(FolderTest):
    """`hil.run` down to the boards it would run, without a lock or a board."""

    def setUp(self):
        super().setUp()
        self.cases = [case('test_a.py::test_a', boards=(S3, H723), generic=True), case('test_b.py::test_b', group='safety', image='bench'),
                      case('test_w.py::test_w', group='measured', needs=('bare', 'fixture'))]

    def start(self, *argv, ports=('main', 'h723'), reports=None, stop_after=None, typed=None):
        """The exit code of `run`, the (target, cases) it hands to each target, and what it printed. With `typed` a person
        types that at a terminal."""
        seen = []

        def run_board(args, chosen, cases, asked, events, held):
            seen.append((chosen.target, [(found['nodeid'], image) for found, image in chosen.pick(cases)]))
            if chosen.target == stop_after:
                events.stop('the client asked for it')
            return dict(dict(verdict='pass', errors=[]), **(reports or {}).get(chosen.target, {}))

        def port(resolve):
            return 'COM1' if getattr(resolve.__self__, 'role', 'fixture') in ports else None

        out = io.StringIO()
        with patch.object(hil, 'collect', return_value=self.cases), patch.object(hil, 'run_board', side_effect=run_board), \
                patch.object(hil, 'connected_port', side_effect=port), redirect_stdout(out), redirect_stderr(out), \
                patch.object(hil, 'is_terminal', return_value=typed is not None), patch('sys.stdin', io.StringIO(typed)), \
                patch.dict(os.environ, {LOCK_ENV: str(self.folder / 'bench.lock'), 'DRIVELINK_H723_BENCH_LOCK': ''}):
            code = hil.main(['run', *argv, '--inventory', str(EXAMPLE)])
        return code, seen, out.getvalue()

    def keep(self, name, *rows, kind=S3):
        (self.folder / name).mkdir()
        write_json(self.folder / name / 'report.json', dict(
            empty_report(id=name, board_kind=kind, started='2026-12-28', git=dict(sha='1' * 40, dirty=False)), schema=2,
            tests=[dict(id=node, image=image, verdict=verdict, rerun=False, attempts=[dict(duration_s=1)])
                   for node, image, verdict in rows]))

    def test_one_question_covers_both_boards_of_a_harness(self):
        self.cases.append(case('test_x.py::test_x', group='measured', needs=('bare', 'fixture'), boards=(H723,)))
        ports = ('main', 'h723', 'fixture')
        for typed, stored, not_run in (('confirm\n', True, 0), ('skip\n', False, 2)):
            with self.subTest(typed):
                code, seen, out = self.start('all', 'measured', ports=ports, typed=typed)
                self.assertEqual((code, [kind for kind, _ in seen]), (0, [S3, H723]), out)
                self.assertEqual(out.count('Is it wired like this'), 1)
                self.assertEqual(f'{not_run} not run: ' + not_confirmed('fixture') in out, bool(not_run), out)
                self.assertEqual((self.folder / 'confirm-fixture.json').exists(), stored)
                if stored:  # no question for the next run
                    self.assertNotIn('Is it wired', self.start('all', 'measured', ports=ports, typed='')[2])
                    withdraw('fixture')

    def test_only_a_person_is_asked_and_only_for_wired_cases_that_would_start(self):
        ports = ('main', 'h723', 'fixture')
        for argv, options in ((('s3', 'measured'), {}),                                        # an agent or a script
                              (('s3', 'measured', '--events', '--client', 'agent'), dict(typed='')),
                              (('s3', 'core'), dict(typed='')),                               # nothing wired
                              (('s3', 'measured'), dict(typed='', ports=('fixture',)))):      # no board
            with self.subTest(argv), patch.object(hil, 'event_stream', side_effect=lambda *args: event_stream(False)):
                code, seen, out = self.start(*argv, **dict(dict(ports=ports), **options))
                self.assertEqual((code, len(seen)), (0, 1), out)
                self.assertNotIn('Is it wired', out)

    def test_a_stop_during_the_question_starts_nothing(self):
        code, seen, out = self.start('all', 'measured', 'core', ports=('main', 'h723', 'fixture'), typed='')
        self.assertEqual((code, seen), (2, []))
        self.assertIn('Nothing was started.', out)
        self.assertEqual(list(self.folder.glob('confirm-*')), [])

    def test_without_a_selection_the_groups_are_printed(self):
        code, seen, out = self.start('s3')
        self.assertEqual((code, seen), (2, []))
        for name in (*GROUPS, 'everything'):
            self.assertIn(f'\n  {name}', out)

    def test_all_runs_the_connected_mains_in_turn_and_ends_with_the_worst_code(self):
        a = ('test_a.py::test_a', 'normal')
        self.assertEqual(self.start('all', 'core')[:2], (0, [(S3, [a]), (H723, [a])]))
        for s3, h723, worst in (('deferred', 'fail', 1), ('error', 'fail', 3), ('pass', 'deferred', 2), ('fail', 'pass', 1)):
            code, seen, _ = self.start('all', 'core', reports={S3: dict(verdict=s3), H723: dict(verdict=h723)})
            self.assertEqual((code, len(seen)), (worst, 2))
        code, seen, _ = self.start('all', 'core', reports={S3: dict(verdict='error', errors=['interrupted'])})
        self.assertEqual((code, [kind for kind, _ in seen]), (3, [S3]))  # Ctrl+C doesn't start the next board
        code, seen, _ = self.start('all', 'core', stop_after=S3)
        self.assertEqual((code, [kind for kind, _ in seen]), (2, [S3]))  # nor does a stop that came during the restore
        code, seen, out = self.start('all', 'core', ports=('h723',))
        self.assertEqual((code, seen), (0, [(H723, [a])]))
        self.assertIn('s3: not connected, skipped', out)
        self.assertEqual(self.start('all', 'core', ports=())[:2], (2, []))
        # A board without a case of the group is named and left out.
        code, seen, out = self.start('all', 'safety')
        self.assertEqual(seen, [(S3, [('test_b.py::test_b', 'bench')])])
        self.assertIn('h723: no case matches this selection', out)
        self.assertEqual(self.start('h723', 'safety')[:2], (2, []))

    def test_all_adds_each_pair_whose_boards_are_connected(self):
        boot = 'test_p.py::test_p'
        self.cases.append(case(boot, group='aux', auxes=['f411'], boards=(SPI, I2C)))
        pairs = [(SPI, [(boot, 'normal')]), (I2C, [(boot, 'normal')])]
        both = ('main', 'h723', 'f411')
        code, seen, out = self.start('all', 'aux', ports=both)
        self.assertEqual((code, seen), (0, pairs), out)
        self.assertIn('h723+s3-aux:i2c: the s3-aux is not connected, skipped', out)
        for ports in (('main', 'h723'), ('main', 'f411')):  # without the aux, and without the main
            self.assertEqual(self.start('all', 'aux', ports=ports)[:2], (2, []))
        self.assertEqual(self.start(SPI, 'aux', ports=both)[1], pairs[:1])
        code, seen, out = self.start(S3_AUX_I2C, 'aux', ports=both)
        self.assertEqual((code, seen), (2, []))
        self.assertIn('h723+s3-aux:i2c: no case matches this selection', out)

    def test_changed_stays_with_the_mains(self):
        with patch('hilrun.changed.changed_files', return_value=['docs/bench.md']):
            self.assertNotIn('h723+', self.start('all', '--changed', ports=('main', 'h723', 'f411'))[2])
            code, seen, out = self.start(SPI, '--changed')
        self.assertEqual((code, seen), (3, []))
        self.assertIn('name the groups of a pair', out)

    def test_failed_takes_the_cases_whose_last_result_is_a_failure(self):
        a, b, w = 'test_a.py::test_a', 'test_b.py::test_b', 'test_w.py::test_w'
        self.keep('1', (a, 'normal', 'fail'), (a, 'generic', 'pass'), (b, 'bench', 'pass'), ('gone', 'normal', 'fail'))
        self.keep('2', (a, 'normal', 'pass-after-rerun'), (a, 'generic', 'error'), (b, 'bench', 'fail'), (w, 'normal', 'fail'))
        self.keep('3', (b, 'bench', 'deferred'), (w, 'normal', 'stopped'))  # neither is a result
        self.keep('4', (a, 'normal', 'fail'), kind=H723)
        code, seen, out = self.start('s3', '--failed')
        self.assertEqual((code, seen), (0, [(S3, [(a, 'generic'), (b, 'bench'), (w, 'normal')])]))
        self.assertIn('gone@normal failed last, but no case has that ID now', out)
        self.assertEqual(self.start('s3', 'safety', '--failed')[1], [(S3, [(b, 'bench')])])
        with patch.dict(self.cases[1], full_only=True):  # a failure of a full-only case runs again too, group or not
            self.assertEqual(self.failing_reasons('safety'), {(b, 'bench'): []})
        self.keep('5', (a, 'generic', 'pass'), (b, 'bench', 'pass'), (w, 'normal', 'pass'))
        code, seen, out = self.start('s3', '--failed')
        self.assertEqual((code, seen), (0, []))
        self.assertIn('no case matches', out)

    def failing_reasons(self, group):
        """{case: why it doesn't run} of `run s3 GROUP --failed`, as its plan has it."""
        plans = []
        with patch.object(hil, 'start_long_run', side_effect=lambda args, plan, events: plans.append(plan)):
            self.start('s3', group, '--failed')
        return {(row['id'].removeprefix('s3 ').rpartition('@')[0], row['id'].rpartition('@')[2]): row['reasons']
                for row in plans[0]['cases']}

    def test_ids_come_from_a_file_and_only_narrows(self):
        path = self.folder / 'ids'
        path.write_text('h723 test_a.py::test_a\ns3 test_b.py::test_b\n', encoding='utf-8')
        self.assertEqual(self.start('all', '--ids', str(path))[1],
                         [(S3, [('test_b.py::test_b', 'bench')]), (H723, [('test_a.py::test_a', 'normal')])])
        # The board that isn't there is skipped, not taken for a wrong ID.
        self.assertEqual(self.start('all', '--ids', str(path), ports=('main',))[1], [(S3, [('test_b.py::test_b', 'bench')])])
        code, seen, out = self.start('s3', '--ids', str(path))
        self.assertEqual((code, seen), (3, []))
        self.assertIn('not on the target of this run', out)

    def test_changed_selects_by_id_and_only_narrows(self):
        a, b = 'test_a.py::test_a', 'test_b.py::test_b'
        cases = [case(a, boards=(S3, H723), checklist=['HIL-PROTOCOL']), case(b, image='bench', checklist=['HIL-CONFORMANCE']),
                 case('test_c.py::test_c', checklist=['HIL-OTA'])]
        with patch.object(hil, 'collected_cases', return_value=cases) as collected, \
                patch('hilrun.changed.changed_files', return_value=['protocol/src/x.cpp']) as files:
            asked = list(hil.select(run_args(self.folder, EXAMPLE, groups=[], changed='main', worktree=True, only='x or y'),
                                    [S3], lambda _: None))
        files.assert_called_once_with('main', worktree=True)
        # The rules see every case, and the run those that the expression leaves.
        self.assertEqual([call.args for call in collected.call_args_list], [(None,), ('x or y',)])
        self.assertEqual(asked[0][0], Selection(S3, only='x or y', ids=frozenset({(a, 'normal'), (b, 'bench')})))
        self.assertEqual(asked[0][2]['changed']['areas'], {'Wire library': ['protocol/src/x.cpp']})
        with patch('hilrun.changed.changed_files', return_value=['docs/bench.md']):
            code, seen, out = self.start('s3', '--changed')
        self.assertEqual((code, seen), (0, []))
        self.assertIn('s3: no case for 1 changed file since origin/main', out)

    def test_a_run_of_changed_says_what_it_leaves_out(self):
        self.cases = [case('test_a.py::test_a', checklist=['HIL-AUX-BARE'])]
        with patch('hilrun.changed.changed_files', return_value=['firmware/components/mod_aux_link/src/engine.cpp']):
            code, seen, out = self.start('s3', '--changed')
        self.assertEqual((code, seen), (0, [(S3, [('test_a.py::test_a', 'normal')])]))
        self.assertIn('  Aux link of the main: firmware/components/mod_aux_link/src/engine.cpp\n', out)
        self.assertIn('  by hand: Main with a wired aux controller', out)

    def test_options_that_contradict_each_other_are_refused(self):
        for argv in (['s3', 'core', '--ids', 'x'], ['s3', 'core', '--changed'], ['s3', '--failed', '--ids', 'x'],
                     ['s3', '--worktree', 'core'], ['s3', '--changed', '--generic'], ['s3', '--failed', '--generic']):
            with self.subTest(argv), self.assertRaises(SystemExit) as refused:
                self.start(*argv)
            self.assertEqual(refused.exception.code, 2)
        code, seen, out = self.start('h723', 'core', '--generic')
        self.assertEqual((code, seen), (3, []))
        self.assertIn('ESP32-S3 only', out)
        self.assertEqual([image for _, image in self.start('all', 'core', '--generic')[1][0][1]], ['normal', 'generic'])

    def test_no_port_is_looked_for_after_a_wrong_group(self):
        with patch.object(boards, 'Device') as device:
            code, seen, out = self.start('s3', 'nightly')
        device.assert_not_called()
        self.assertEqual((code, seen), (3, []))
        self.assertIn('unknown group nightly', out)


if __name__ == '__main__':
    unittest.main()
