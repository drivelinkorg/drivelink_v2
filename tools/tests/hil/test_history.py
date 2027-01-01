"""What the kept runs say about a case, from reports of both schemas."""
from argparse import Namespace
from contextlib import redirect_stdout
import io
import unittest

from runner_fakes import FolderTest, empty_report  # first: it puts tools/ on the path
import hil
from bench import write_json
from hilrun import history

H723 = 'h723'


class HistoryTests(FolderTest):
    def keep(self, name, *rows, kind=H723, schema=2, **run):
        """A run folder with rows of (case, verdict, seconds of each attempt)."""
        report = empty_report(id=name, started=f'{name}T00', git=dict(sha=name * 8, dirty=False), **run)
        if kind:
            report['run']['board_kind'] = kind
        report.update(schema=schema, tests=[
            dict(id=node, image='normal', verdict=verdict, rerun=len(seconds) == 2 and verdict != 'stopped',
                 attempts=[dict(duration_s=each) for each in seconds]) for node, verdict, *seconds in rows])
        (self.folder / name).mkdir()
        write_json(self.folder / name / 'report.json', report)
        return report

    def cases(self, kind=H723):
        return {node: case for (node, image), case in history.load(self.folder, kind).items()}

    def test_runs_failures_and_reruns_count_over_both_schemas(self):
        self.keep('a', ('stack', 'pass-after-rerun', 5, 6), ('time', 'pass', 1), schema=1, suite='bare')
        self.keep('b', ('stack', 'fail', 5, 5), ('time', 'deferred'))
        self.keep('c', ('stack', 'pass', 7), ('cdc', 'error', 1))
        self.keep('d', ('stack', 'stopped', 3), ('time', 'pending'))  # a stop: neither a run nor a failure
        self.keep('other-board', ('stack', 'fail', 1, 1), kind=None, schema=1)  # an old S3 report names no kind
        self.keep('later', ('stack', 'fail', 1), schema=3)
        for name, text in (('no-tests', '{"schema": 2, "run": {"board_kind": "h723"}}'), ('cut-short', '{"run"'),
                           ('list', '[]'), ('aux', '{"cases": [], "verdict": "pass"}')):
            (self.folder / name).mkdir()
            (self.folder / name / 'report.json').write_text(text, encoding='utf-8')
        self.assertEqual({node: case.counts for node, case in self.cases().items()}, {
            'stack': dict(runs=3, failed=1, reruns=2), 'time': dict(runs=1, failed=0, reruns=0),
            'cdc': dict(runs=1, failed=1, reruns=0)})
        self.assertEqual(self.cases('esp32s3')['stack'].counts, dict(runs=1, failed=1, reruns=1))
        self.assertEqual(history.counts_line('stack', 'normal', self.cases()['stack'].counts),
                         'stack@normal: 3 runs, 1 failed, 2 reruns')

    def test_a_pair_has_its_own_results(self):
        """Its report lies beside those of the main alone, whose cases it says nothing about."""
        self.keep('a', ('boot', 'pass', 1), target='h723+f411:spi')
        self.keep('b', ('stack', 'pass', 1), target='h723')
        self.assertEqual([list(self.cases(target)) for target in (H723, 'h723+f411:spi', 'h723+f411:i2c')],
                         [['stack'], ['boot'], []])

    def test_an_image_has_its_own_results(self):
        self.keep('a', ('stack', 'pass', 1))
        report = self.keep('b', ('stack', 'fail', 1))
        report['tests'][0]['image'] = 'generic'
        write_json(self.folder / 'b' / 'report.json', report)
        found = history.load(self.folder, H723)
        self.assertTrue(found['stack', 'normal'].last.passed)
        self.assertTrue(found['stack', 'generic'].last.failed)
        self.assertIsNone(found['stack', 'generic'].last_pass)

    def test_the_last_result_skips_a_case_that_deferred_itself(self):
        self.keep('a', ('stack', 'pass', 1))
        self.keep('b', ('stack', 'fail', 1, 1))
        self.keep('c', ('stack', 'deferred', 1))
        case = self.cases()['stack']
        self.assertEqual((case.last.run, case.last.failed), ('b', True))
        self.assertEqual((case.last_pass.run, case.last_pass.sha, case.last_pass.started), ('a', 'a' * 8, 'aT00'))

    def test_the_usual_time_is_the_median_of_the_last_ten_passes(self):
        for index in range(12):
            self.keep(f'{index:02}', ('time', 'pass', 1000 if index < 2 else index))
        self.keep('20', ('time', 'fail', 500, 500), ('new', 'fail', 3, 3))
        self.keep('21', ('time', 'pass-after-rerun', 900, 12))  # the attempt that passed
        self.assertEqual(self.cases()['time'].typical_s, 7.5)
        self.assertIsNone(self.cases()['new'].typical_s)

    def test_an_unstable_case_gets_its_counts_in_the_report(self):
        self.keep('a', ('stack', 'pass-after-rerun', 5, 6))
        report = self.keep('b', ('stack', 'pass-after-rerun', 5, 6), ('time', 'pass', 1))
        history.add_counts(report, self.folder, H723)
        self.assertEqual(report['tests'][0]['history'], dict(runs=2, failed=0, reruns=2))
        self.assertNotIn('history', report['tests'][1])

    def test_the_reruns_command_lists_the_unstable_cases_first(self):
        self.keep('a', ('time', 'pass', 1), ('cdc', 'fail', 1), ('stack', 'pass-after-rerun', 5, 6))
        for more, names in ((False, ['stack', 'cdc']), (True, ['stack', 'cdc', 'time'])):
            with redirect_stdout(io.StringIO()) as out:
                args = Namespace(command='reruns', target='h723', inventory=None, lock_path=self.folder / 'bench-h723.lock', all=more)
                self.assertEqual(hil.reruns_cmd(args), 0)
            *lines, total = out.getvalue().splitlines()
            self.assertEqual([line.split('@')[0] for line in lines], names)
            self.assertEqual(total, '2 of 3 h723 cases failed or needed a rerun in the kept runs')


if __name__ == '__main__':
    unittest.main()
