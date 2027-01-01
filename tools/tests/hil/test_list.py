"""`hil.py list` and the last passes in `status`, from made-up reports and without a board, a lock or an inventory.

`list.json` holds one whole `list --json`, for the tests of the VS Code extension (hw_tests T7).
`python3 tools/tests/hil/test_list.py --write` records it again.
"""
import argparse
from contextlib import redirect_stderr, redirect_stdout
import datetime
import io
import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

from runner_fakes import FolderTest, case, empty_report, real_cases  # first: it puts tools/ on the path
import hil
from bench import write_json
from bench.boards import PAIRS, adapter
from bench.groups import GROUPS
from bench.lock import LOCK_ENV
from hilrun import full_bench, history, listing
import test_events as stream

S3, H723 = 'esp32s3', 'h723'
A, B, W = 'test_a.py::test_a', 'test_b.py::test_b', 'test_w.py::test_w'
DUE = full_bench.Status(full_bench.Run(datetime.date(2026, 12, 20), '1' * 40), ('#12', '#34'), datetime.date(2026, 12, 24))
OLD, NEW, GONE = '1' * 40, '2' * 40, '3' * 40
RECORDED = Path(__file__).with_name('list.json')


class ListTests(FolderTest):
    def setUp(self):
        super().setUp()
        self.cases = [case(A, boards=(S3, H723), checklist=['HIL-A'], generic=True), case(B, image='bench'),
                      case(W, group='measured', needs=('bare', 'fixture'), attended=True)]

    def keep(self, name, sha, *rows, kind=S3, schema=2, dirty=False, **more):
        """The report of a run on `name`, a date, with rows of (case, image, verdict, seconds)."""
        folder = self.folder / name
        folder.mkdir()
        run = dict(id=name, started=f'{name}T10:00:00+00:00', git=dict(sha=sha, dirty=dirty), **more)
        if kind != S3 or schema == 2:
            run['board_kind'] = kind
        write_json(folder / 'report.json', dict(empty_report(**run), schema=schema, tests=[
            dict(id=node, image=image, verdict=verdict, rerun=False, attempts=[dict(duration_s=seconds)])
            for node, image, verdict, seconds in rows]))

    def hil(self, *argv, cases=None, due=None):
        """The exit code and the output of a command that may touch no board and no inventory."""
        out = io.StringIO()
        forbidden = AssertionError('list needs no board, lock, CLI or inventory')
        distances = {OLD: 7, NEW: 0}
        with patch.dict(os.environ, {LOCK_ENV: str(self.folder / 'bench.lock'), 'DRIVELINK_H723_BENCH_LOCK': ''}), \
                patch.object(hil, 'collect', return_value=self.cases if cases is None else cases), \
                patch.object(hil, 'load_inventory', side_effect=forbidden), patch.object(hil, 'BenchLock', side_effect=forbidden), \
                patch.object(hil, 'connected_port', side_effect=forbidden), \
                patch.object(hil, 'cli_defaults', side_effect=forbidden), \
                patch.object(listing.Commits, 'behind', side_effect=distances.get), \
                patch('hilrun.free.judge', return_value=None), \
                patch.object(hil.full_bench, 'status', **(due or dict(return_value=DUE))), \
                redirect_stdout(out), redirect_stderr(out):
            code = hil.main(list(argv))
        return code, out.getvalue()

    def lines(self, *argv):
        code, out = self.hil('list', *argv)
        self.assertEqual(code, 0, out)
        return [' '.join(line.split()) for line in out.splitlines()]

    def test_a_group_shows_the_oldest_last_pass_and_what_never_passed(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10), (B, 'bench', 'pass', 20), schema=1)
        self.keep('2026-12-24', NEW, (A, 'normal', 'pass', 30))
        lines = self.lines('s3')
        # Two cases of 20 s each, with 2.4 s for a case and 60 s for an image.
        self.assertIn('core 2 - - - 3 min 2026-12-20 at 11111111, 7 commits back', lines)
        self.assertIn('measured 1 - 1 1 unknown never', lines)
        self.keep('2026-12-25', NEW, (B, 'bench', 'fail', 1), dirty=True)
        lines = self.lines('s3')
        self.assertIn('core 2 - - - 3 min 2026-12-20 at 11111111, 7 commits back; 1 failed last', lines)
        self.keep('2026-12-26', NEW, (B, 'bench', 'pass', 20), dirty=True)
        self.keep('2026-12-27', GONE, (A, 'normal', 'pass', 20))
        self.assertIn('core 2 - - - 3 min 2026-12-26 at 22222222+', self.lines('s3'))
        self.keep('2026-12-28', NEW, (B, 'bench', 'pass', 20))
        self.assertIn('core 2 - - - 3 min 2026-12-27 at 33333333, not in this checkout', self.lines('s3'))
        # Generic is another image: everything holds it, and it never ran.
        self.assertIn('everything 4 - 1 1 3 min + 2 untimed 2026-12-27 at 33333333, not in this checkout; 2 never', self.lines('s3'))

    def test_a_group_counts_its_full_only_cases_apart_and_everything_counts_them_in(self):
        self.cases = [case(A), case(B, image='bench', full_only=True), case(W, group='link', full_only=True)]
        self.keep('2026-12-24', NEW, (A, 'normal', 'pass', 20))
        lines = self.lines('s3')
        self.assertIn('core 1 1 - - 82 s 2026-12-24 at 22222222', lines)
        self.assertIn('link 0 1 - - - only in everything', lines)
        self.assertIn('everything 3 - - - 82 s + 2 untimed 2026-12-24 at 22222222; 2 never', lines)
        self.assertIn(f's3 {W}@normal link full-only - never ran', self.lines('s3', 'link'))

    def test_without_a_target_every_main_and_what_stays_outside(self):
        lines = self.lines()
        self.assertEqual([line for line in lines if line.startswith(('s3 (', 'h723 ('))], ['s3 (ESP32-S3)', 'h723 (H723)'])
        self.assertIn('Main with a wired aux controller (moves here in T9b2, T11, T12)', lines)
        self.assertNotIn('Outside this runner', self.lines('h723'))

    def test_the_list_says_whether_a_full_bench_run_is_due(self):
        self.assertEqual(self.lines()[-1], DUE.text)
        self.assertNotIn(DUE.text, self.lines('s3', 'core'))
        code, out = self.hil('list', due=dict(side_effect=RuntimeError('git show failed: no origin/main')))
        self.assertEqual(code, 0)
        self.assertIn('whether a full bench run is due is not known: git show failed: no origin/main', out)

    def test_a_group_lists_its_cases_by_id(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10))
        self.keep('2026-12-24', NEW, (A, 'normal', 'fail', 100))
        self.assertEqual(self.lines('s3', 'core', 'measured'), [
            f's3 {A}@normal core generic 10 s fail 2026-12-24 at 22222222', f's3 {B}@bench core - never ran',
            f's3 {W}@normal measured wired attended - never ran'])
        path = self.folder / 'ids'
        path.write_text(f's3 {A}@generic\n', encoding='utf-8')
        self.assertEqual(self.lines('s3', '--ids', str(path)), [f's3 {A}@generic core generic - never ran'])
        self.assertEqual(self.lines('s3', '--failed'), [f's3 {A}@normal core generic 10 s fail 2026-12-24 at 22222222'])

    def test_changed_shows_the_areas_what_is_left_and_the_cases(self):
        cases = [case(A, boards=(S3, H723), checklist=['HIL-AUX-BARE']), case(W, group='measured', needs=('bare', 'fixture'),
                                                                            checklist=['HIL-IMU-MISSING'])]
        bus, sim = 'firmware/components/mod_bus/x.cpp', 'firmware/components/i2c_sim/x.cpp'
        with patch('hilrun.changed.changed_files', return_value=['docs/x.md', sim, bus]):
            code, out = self.hil('list', 's3', '--changed', cases=cases)
            found = json.loads(self.hil('list', '--changed', '--json', cases=cases)[1])
        lines = [' '.join(line.split()) for line in out.splitlines()]
        self.assertEqual(code, 0)
        self.assertEqual(lines[:3], ['s3: 2 cases on normal for 3 changed files since origin/main, 1 wired',
                                     f'Buses: {bus}', f'not covered: {sim} (no image of a main holds this code)'])
        self.assertIn(f's3 {A}@normal core - never ran', lines)
        self.assertEqual((found['changed']['s3']['areas'], found['changed']['s3']['uncovered']), ({'Buses': [bus]}, [sim]))
        self.assertEqual([target['target'] for target in found['targets']], ['s3', 'h723'])
        self.assertEqual((found['other'], found['notes']), ([], []))

    def test_changed_shows_a_main_without_a_case_too(self):
        """No case is selected, but a check by hand is due."""
        with patch('hilrun.changed.changed_files', return_value=['aux_controller/runtime/x.cpp']):
            lines = self.lines('--changed')
            found = json.loads(self.hil('list', '--changed', '--json')[1])
        self.assertEqual([line for line in lines if line.startswith(('s3:', 'h723:'))],
                         [f'{name}: no case for 1 changed file since origin/main' for name in ('s3', 'h723')])
        self.assertEqual(sum(line.startswith('by hand: Main with a wired aux controller') for line in lines), 2)
        self.assertEqual((found['targets'], found['changed']['h723']['by_hand']), ([], ['host/test/aux_hil_bench.py']))

    def test_json_holds_the_same_with_a_version(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10), kind=H723)
        code, out = self.hil('list', '--json')
        found = json.loads(out)
        self.assertEqual((code, found['version'], len(found['head'])), (0, 2, 40))
        h723 = found['targets'][1]
        self.assertEqual(h723['groups'][0], dict(
            name='core', holds=GROUPS['core'], cases=1, full_only=0, wired=0, attended=0, expected_s=60, untimed=0, never_passed=0,
            failed_last=0, last_pass=dict(verdict='pass', run='2026-12-20', date='2026-12-20', commit=OLD, dirty=False,
                                          behind=7)))
        self.assertEqual({key: h723['cases'][0][key] for key in ('id', 'image', 'checklist', 'full_only', 'generic', 'typical_s')},
                         dict(id=f'h723 {A}@normal', image='normal', checklist=['HIL-A'], full_only=False, generic=False, typical_s=10))
        self.assertTrue(found['targets'][0]['cases'][0]['generic'])  # the H723 has no generic image
        self.assertEqual(h723['cases'][0]['last'], h723['cases'][0]['last_pass'])
        self.assertEqual({check['path'] for check in found['other']}, {check['path'] for check in listing.other_checks()})
        # A board without a case is still JSON, with the reason in the notes.
        found = json.loads(self.hil('list', 'h723', 'link', '--json')[1])
        self.assertEqual((found['targets'], found['notes']), ([], ['h723: no case matches this selection']))

    def test_a_pair_has_its_own_entry_and_its_own_past(self):
        spi, i2c, other = PAIRS
        self.cases.append(case(W, group='aux', auxes=['f411'], boards=(spi, i2c)))
        self.keep('2026-12-20', OLD, (W, 'normal', 'pass', 10), kind=H723, target=spi)
        found = json.loads(self.hil('list', '--json')[1])
        entries = {target['target']: target for target in found['targets']}
        self.assertEqual(list(entries), ['s3', 'h723', spi, i2c])  # no entry for a pair without a case
        self.assertEqual((entries[spi]['kind'], entries[spi]['title']), (H723, 'H723 with the f411 aux on SPI'))
        self.assertEqual([[case['id'] for case in entries[name]['cases']] for name in (spi, i2c)],
                         [[f'{name} {W}@normal'] for name in (spi, i2c)])
        self.assertEqual([entries[name]['cases'][0]['last'] is None for name in (spi, i2c)], [False, True])
        self.assertIn(f'{other}: no case runs on it yet', self.lines(other))

    def test_the_whole_list_is_as_recorded(self):
        self.assertEqual(self.record(), RECORDED.read_text(encoding='utf-8'),
                         f'record it again with {Path(__file__).name} --write, and bump VERSION if a reader would break')

    def record(self):
        """The list of the cases that `events.jsonl` runs, and one more that never ran. The smoke is on both boards."""
        pins = 'test_pins.py::test_pins[pwm-1]'
        cases = [{**found, 'line': 10 * number, 'generic': found['nodeid'] in (stream.A, stream.B),
                  'boards': [S3, H723] if found['nodeid'] == stream.A else found['boards']}
                 for number, found in enumerate(stream.CASES, 1)]
        self.keep('2026-12-20', OLD, *((node, 'normal', 'pass', seconds) for node, seconds in (
            (stream.A, 3), (stream.B, 240), (stream.W, 5), (stream.P, 5))))
        self.keep('2026-12-22', GONE, (stream.C, 'bench', 'pass', 20))
        self.keep('2026-12-23', NEW, (stream.A, 'normal', 'pass', 3), kind=H723)
        self.keep('2026-12-24', NEW, (stream.B, 'normal', 'fail', 7), dirty=True)
        outside = [dict(name='A check outside', path='tools/x.py', command='python tools/x.py', needs='a person')]
        with patch.object(hil, 'output', return_value=NEW), patch.object(listing, 'other_checks', return_value=outside):
            code, out = self.hil('list', '--json', cases=[*cases, case(pins, group='outputs', boards=(H723,), line=60)])
        self.assertEqual(code, 0, out)
        return out

    def test_the_real_cases_can_be_listed_and_named(self):
        found = json.loads(self.hil('list', '--json', cases=real_cases())[1])
        for entry in (entry for target in found['targets'] for entry in target['cases']):
            self.assertTrue((hil.ROOT / entry['file']).is_file(), entry)
            self.assertGreater(entry['line'], 0)
        ids = [entry['id'] for target in found['targets'] for entry in target['cases']]
        self.assertEqual(len(ids), len(set(ids)))
        path = self.folder / 'ids'
        path.write_text('\n'.join(ids), encoding='utf-8')
        again = json.loads(self.hil('list', '--json', '--ids', str(path), cases=real_cases())[1])
        self.assertEqual([entry['id'] for target in again['targets'] for entry in target['cases']], ids)

    def test_expected_time_counts_untimed_cases_apart(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10))
        pairs = [(self.cases[0], 'normal'), (self.cases[1], 'bench')]
        board = adapter(S3)
        self.assertEqual(listing.expected(S3, pairs, history.load(self.folder, S3)),
                         (round(10 + board.case_overhead_s + board.image_overhead_s), 1))
        self.assertEqual(listing.expected(S3, pairs, {}), (0, 2))

    def test_a_commit_that_is_gone_has_no_distance(self):
        commits = listing.Commits()
        self.assertIsNone(commits.behind('0' * 40))
        self.assertEqual(commits.behind(hil.output(['git', 'rev-parse', 'HEAD'])), 0)

    def test_the_checks_outside_the_runner_exist(self):
        for check in listing.other_checks():
            with self.subTest(check['name']):
                self.assertLessEqual({'name', 'path', 'command', 'needs'}, set(check))
                self.assertLessEqual(set(check), {'name', 'path', 'command', 'needs', 'moves'})
                self.assertTrue((hil.ROOT / check['path']).is_file())

    def test_status_shows_when_each_group_last_passed(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10), (B, 'bench', 'pass', 20))
        with patch.object(listing.Commits, 'behind', return_value=7), patch.object(hil, 'collect', return_value=self.cases):
            self.assertEqual(hil.last_passes(S3, self.folder / 'bench.lock'),
                             dict(core='2026-12-20 at 11111111, 7 commits back', measured='never'))
        with patch.object(hil, 'collect', side_effect=RuntimeError('pytest is missing')):
            self.assertEqual(hil.last_passes(S3, self.folder / 'bench.lock'), {'not read': 'pytest is missing'})

    def test_status_passes_over_the_reports_of_other_programs(self):
        self.keep('2026-12-20', OLD, (A, 'normal', 'pass', 10))
        (self.folder / 'z-aux').mkdir()
        (self.folder / 'z-aux' / 'report.json').write_text('{"verdict": "pass"}', encoding='utf-8')
        args = argparse.Namespace(all=False, target='s3', lock_path=self.folder / 'bench.lock',
                                  inventory=self.folder / 'missing.toml')
        with patch.object(hil, 'collect', return_value=self.cases), redirect_stdout(io.StringIO()) as shown:
            self.assertEqual(hil.status(args), 2)
        self.assertNotIn('z-aux', json.loads(shown.getvalue())['latest'])


def write():
    test = ListTests('test_the_whole_list_is_as_recorded')
    test.setUp()
    try:
        RECORDED.write_text(test.record(), encoding='utf-8', newline='\n')
    finally:
        test.doCleanups()


if __name__ == '__main__':
    write() if sys.argv[1:] == ['--write'] else unittest.main()
