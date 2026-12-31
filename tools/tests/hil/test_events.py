"""The events of a run, its questions, and a stop in each phase, against a fake bench and fake pytest sessions.

`events.jsonl` holds the stream of one whole run, for the tests of other clients (hw_tests T7).
`python3 tools/tests/hil/test_events.py --write` records it again.
"""
from contextlib import contextmanager, redirect_stderr, redirect_stdout
from datetime import datetime, timedelta, timezone
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import threading
import time
import unittest
from unittest.mock import Mock, patch

sys.path[:0] = [str(Path(__file__).resolve().parents[2]), str(Path(__file__).resolve().parents[1])]
from runner_fakes import FolderTest, bench_file, case, confirmed, empty_report, fake_bench, phases, run_args
import bench_fw
import hil
from bench import confirm, write_json
from bench.lock import recovery_path
from hilrun.events import Events, Stopped, event_stream
from hilrun.selection import ATTENDED_REASON

EXAMPLE = hil.ROOT / 'docs/bench.example.toml'
RECORDED = Path(__file__).with_name('events.jsonl')
A, B, C, W, P = (f'test_{name}.py::test_{name}' for name in ('smoke', 'capture', 'stall', 'encoder', 'led'))
CASES = [case(A), case(B), case(C, group='safety', image='bench'),
         case(W, needs=('bare', 'fixture')), case(P, attended=True)]


class Client:
    """The other end of an event stream: keeps the events, and does something when one of them comes."""

    def __init__(self, *, name=None, on=None):
        self.lines, self.on, self.broken = [], on or (lambda event, client: None), False
        self.events = Events(self, name)

    def write(self, line):
        if self.broken:
            raise BrokenPipeError
        self.lines.append(json.loads(line))
        self.on(self.lines[-1], self)
        return len(line)

    def answer(self, question, choice):
        # From another thread, as the reader of stdin does.
        threading.Thread(target=self.events._take, args=(json.dumps(dict(answer=question['id'], choice=choice)),)).start()

    def of(self, name):
        return [event for event in self.lines if event['event'] == name]


class EventsTests(unittest.TestCase):
    def test_every_event_is_an_object_with_a_version_a_name_and_a_time(self):
        client = Client()
        client.events.note('two\nlines')
        client.events.error(ValueError('wrong'))
        self.assertEqual([(line['v'], line['event'], line['text']) for line in client.lines],
                         [(1, 'note', 'two\nlines'), (1, 'error', 'wrong')])
        self.assertRegex(client.lines[0]['time'], r'^\d{4}-\d\d-\d\dT[\d:.]+\+00:00$')

    def test_an_answer_needs_the_open_question_and_one_of_its_choices(self):
        client = Client(name='panel')
        take = client.events._take
        for line in ('yes', '[1]', '{"answer": 1}', '{"stop": false}', '{"stop": true, "answer": 1}'):
            take(line)
        self.assertEqual(len(client.of('error')), 5)

        def reply(event, client):
            if event['event'] == 'question':
                for wrong in ({'answer': 7, 'choice': 'start'}, {'answer': 1, 'choice': 'perhaps'}):
                    take(json.dumps(wrong))
                client.answer(event, 'start')

        client.on = reply
        self.assertEqual(client.events.ask('long-run', 'Start?', ('start', 'skip')), ('start', 'panel'))
        self.assertEqual(len(client.of('error')), 7)
        take('{"answer": 1, "choice": "skip"}')  # it is closed
        self.assertEqual(len(client.of('error')), 8)
        self.assertIsNone(client.events.stopped)
        self.assertEqual(client.of('question')[0] | dict(time=''), dict(
            v=1, event='question', time='', id=1, kind='long-run', text='Start?', choices=['start', 'skip'], case=None,
            harness=None))
        closed = client.of('question-closed')[0]
        self.assertEqual((closed['id'], closed['choice'], closed['by']), (1, 'start', 'panel'))
        self.assertEqual((client.events.questions[0]['choice'], client.events.questions[0]['by']), ('start', 'panel'))

    def test_a_stop_a_closed_stdin_or_a_dead_child_closes_an_open_question(self):
        for end in (lambda events: events._take('{"stop": true}'), lambda events: events.listen(os.open(os.devnull, os.O_RDONLY)),
                    None):
            client = Client()
            client.on = lambda event, client, end=end: (
                threading.Thread(target=end, args=(client.events,)).start() if end and event['event'] == 'question' else None)
            self.assertEqual(client.events.ask('attended', 'Ready?', ('yes',), alive=lambda end=end: bool(end)), (None, None))
            self.assertEqual(bool(client.events.stopped), bool(end))
            self.assertIsNone(client.of('question-closed')[0]['choice'])

    def test_a_client_that_closed_stdout_stops_the_run_and_breaks_nothing(self):
        client = Client()
        client.broken = True
        client.events.note('nobody reads this')
        client.events.note('nor this')
        with self.assertRaisesRegex(Stopped, 'the client closed stdout'):
            client.events.check()

    def test_a_closed_stdout_of_a_terminal_run_stops_it_too(self):
        broken = Mock(write=Mock(side_effect=BrokenPipeError))
        with patch.object(sys, 'stdout', broken), event_stream(False) as events:
            print('a line of a board adapter')
            events.note('nobody reads this')
        self.assertEqual(events.stopped, 'stdout was closed')

    def test_a_character_that_a_windows_pipe_cannot_show_is_replaced(self):
        raw = io.BytesIO()
        with patch.object(sys, 'stdout', io.TextIOWrapper(raw, encoding='cp1252', newline='\n')), event_stream(False) as events:
            events.note('0 → 1')
            shown = raw.getvalue()
        self.assertEqual(shown, b'0 ? 1\n')

    def test_ctrl_c_closes_an_open_question(self):
        client = Client()
        with patch.object(client.events._changed, 'wait', side_effect=KeyboardInterrupt), self.assertRaises(KeyboardInterrupt):
            client.events.ask('attended', 'Ready?', ('yes',))
        self.assertEqual([event['event'] for event in client.lines], ['question', 'question-closed'])
        self.assertIsNone(client.lines[-1]['choice'])
        client.events._take('{"answer": 1, "choice": "yes"}')
        self.assertIn('no open question', client.of('error')[0]['text'])

    @unittest.skipIf(os.name == 'nt', 'needs a pseudoterminal')
    def test_what_was_typed_before_a_question_is_no_answer_to_it(self):
        ours, theirs = os.openpty()
        self.addCleanup(os.close, ours)
        with os.fdopen(theirs) as terminal, patch.object(sys, 'stdin', terminal), redirect_stdout(io.StringIO()) as shown:
            os.write(ours, b'yes\n')
            type_no = threading.Thread(target=lambda: (self.wait_for(shown, 'Is the LED on?'), os.write(ours, b'no\n')))
            type_no.start()
            self.assertEqual(Events().ask('attended', 'Is the LED on?', ('yes', 'no')), ('no', 'terminal'))
            type_no.join()

    @staticmethod
    def wait_for(shown, text):
        while text not in shown.getvalue():
            time.sleep(.01)

    @staticmethod
    def own_process(script):
        return subprocess.Popen([sys.executable, '-c', script, str(hil.ROOT / 'tools'), str(hil.HOST_TEST)],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_a_client_that_stops_reading_holds_up_neither_the_run_nor_a_stop(self):
        script = '''if True:
            import sys
            sys.path[:0] = [sys.argv[1], sys.argv[2]]
            from hilrun import events as module
            module.CLOSE_S = .1
            with module.event_stream(True) as events:
                for number in range(5000):  # more than a pipe holds
                    events.note(f'{number:0100}')
                while not events.stopped:
                    pass
                sys.stderr.write(events.stopped)
            '''
        process = self.own_process(script)
        self.addCleanup(process.stdout.close)
        self.addCleanup(process.kill)
        process.stdin.write('{"stop": true}\n')
        process.stdin.flush()
        self.assertEqual(process.wait(30), 0)
        with process.stdin, process.stderr:
            self.assertEqual(process.stderr.read(), 'the client asked for it')

    def test_at_a_terminal_a_question_takes_a_line_and_the_end_of_the_input_is_a_stop(self):
        with patch.object(sys, 'stdin', io.StringIO('perhaps\nyes\n')), redirect_stdout(io.StringIO()) as shown:
            events = Events()
            self.assertEqual(events.ask('attended', 'Is the LED on?', ('yes', 'no')), ('yes', 'terminal'))
            self.assertIsNone(events.stopped)
            self.assertEqual(events.ask('attended', 'And now?', ('yes', 'no')), (None, None))
        self.assertEqual(events.stopped, 'stdin was closed')
        self.assertIn('Is the LED on? [yes/no]', shown.getvalue())
        self.assertIn('Type one of: yes, no', shown.getvalue())

    def test_only_events_reach_stdout_and_the_lines_of_the_client_come_in(self):
        """`event_stream` in a process of its own, with a program that prints and one that reads stdin."""
        script = '''if True:
            import subprocess, sys
            sys.path[:0] = [sys.argv[1], sys.argv[2]]
            from hilrun.events import event_stream
            with event_stream(True, 'panel') as events:
                print('from Python')
                sys.stdout.write('half ')
                print('a line')
                subprocess.run([sys.executable, '-c', 'print("from a program")'])
                read = subprocess.run([sys.executable, '-c', 'import sys; sys.exit(len(sys.stdin.read()))'])
                events.note(f'read {read.returncode}')
                print(events.ask('long-run', 'Start?', ('start',)))
                while not events.stopped:
                    pass
                events.emit('end', code=0)
            print('after')
            '''
        process = self.own_process(script)
        lines = []
        for line in process.stdout:
            if line == 'after\n':
                break
            lines.append(json.loads(line))
            if lines[-1]['event'] == 'question':
                process.stdin.write('{"answer": 1, "choice": "start"}\n')
                process.stdin.close()
        rest, errors = process.stdout.read(), process.stderr.read()
        process.stdout.close()
        process.stderr.close()
        self.assertEqual((process.wait(30), rest), (0, ''), errors)
        self.assertIn('from a program', errors)
        self.assertEqual([line['text'] for line in lines if line['event'] == 'note'],
                         ['from Python', 'half a line', 'read 0', "('start', 'panel')"])
        self.assertEqual(lines[-1]['event'], 'end')


class RunTests(FolderTest):
    """`hil.py run --events` on an S3 that isn't there."""

    def setUp(self):
        super().setUp()
        (self.folder / 'cli.exe').touch()
        self.board = {'elf_sha256': 'n' * 64, 'running_slot': 0}
        self.flashed = []
        self.fails = lambda node: None  # called when a case has started; may raise what ends the session
        self.outcomes = {}  # node -> the outcomes of its attempts, where they aren't all passed
        self.sessions = 0

    def build(self, mode, logfile, image=None):
        return bench_fw.AppImage(self.folder / 'x.bin', 'x' * 64, 'v', 'drivelink_v2')

    def image(self, path):
        return bench_fw.AppImage(Path(path), Path(path).stem[0] * 64, Path(path).stem, 'drivelink_v2')

    def pytest(self, argv, logfile, *, link, **_):
        """A session as the pytest child runs it: records for each case, then the results. A stop cuts a case off."""
        batch, nodes = logfile.parent, [Path(arg).name for arg in argv if '.py::' in arg]
        self.assertEqual(Path(argv[argv.index('--runner-events') + 1]), link.path)
        results, waited = {}, {}
        for node in nodes:
            if link.stopped():
                return 2
            began = 1_800_000_000 + 10 * self.sessions
            self.sessions += 1
            link.handle(dict(event='case-start', node=node, time=began), lambda: True)
            self.fails(node)
            if node == P:
                reply = link.handle(dict(event='question', node=node, id=1, text='Is the LED on?', choices=['yes', 'no']),
                                    lambda: True)
                self.assertEqual(reply, link.stopped() and None or dict(answer=1, choice='yes', by='vscode'))
                waited[node] = 1.5
            if link.stopped():
                return 2
            results[node] = phases(self.outcomes.get(node, ['passed']).pop(0) if self.outcomes.get(node) else 'passed',
                                   start=began)
            for phase in results[node]:
                if phase['outcome'] == 'failed':
                    phase.update(message='AssertionError: lost 3 samples\nassert 3 == 0', file='host/test/hil/test_capture.py',
                                 line=41)
            link.handle(dict(event='case-end', node=node, phases=results[node], deferred=[], guard_error=None,
                             waited_s=waited.get(node, 0)), lambda: True)
        (batch / 'junit.xml').touch()
        write_json(batch / 'session.json', dict(results=results, guard_errors={}, waited=waited))
        write_json(batch / 'deferred.json', dict(deferred=[]))
        return int(any(phase['outcome'] == 'failed' for found in results.values() for phase in found))

    def keep(self, **seconds):
        """An earlier run in which these cases passed, and took that long."""
        (self.folder / 'earlier').mkdir()
        write_json(self.folder / 'earlier' / 'report.json', dict(
            empty_report(id='earlier', board_kind='esp32s3', started='2026-12-01', git=dict(sha='1' * 40, dirty=False)), schema=2,
            tests=[dict(id=f'test_{name}.py::test_{name}', image=image, verdict='pass', rerun=False,
                        attempts=[dict(duration_s=time)]) for name, time in seconds.items() for image in ('normal', 'bench')]))

    def start(self, client, groups=('core', 'safety'), cases=CASES, *, wired=(), **options):
        """Run with this client, on a bench with these harnesses `wired`, and return the exit code and the newest report."""
        flash = Mock(used=None)

        def write(slot, image):
            client.on(dict(event='writing', image=image.path.stem), client)
            self.flashed.append(image.path.stem)
            self.board['elf_sha256'] = image.elf_sha

        def restore(device, flash, slot, normal, snapshot, result, *, pair, **_):
            self.restored, self.pair = self.board['elf_sha256'], pair
            result.update(image_verified=True, layout_verified=True, disarmed=True, bench_refused=True)

        @contextmanager
        def stream(as_json, name):
            assert (as_json, name) == (True, client.events.client)
            yield client.events

        flash.write.side_effect = write
        self.restored = None
        args = run_args(self.folder, bench_file(self.folder, *wired), groups=list(groups), events=True,
                        client=client.events.client, **options)
        with fake_bench(self.folder, 'COM98' if wired else None, self.board, build=self.build, image=self.image, pytest=self.pytest) as bench, \
                patch.object(hil, 'collect', return_value=cases), patch.object(hil, 'event_stream', side_effect=stream), \
                patch.object(bench_fw, 'SlotFlash', return_value=flash):
            bench.restore.side_effect = restore
            code = hil.run(args)
        reports = [path for path in self.folder.glob('2*/report.json')]
        return code, hil.read_report(max(reports).parent) if reports else None

    def test_a_whole_run_as_recorded(self):
        self.assertEqual(self.record(), RECORDED.read_text(encoding='utf-8').splitlines(),
                         f'record it again with {Path(__file__).name} --write, and bump VERSION if a client would break')

    def record(self):
        """The stream of a run with a rerun, a case that asks a person, and a wiring question that is skipped."""
        self.keep(smoke=3, capture=240, stall=20, led=5)
        self.outcomes = {B: ['failed', 'passed']}
        client = Client(name='vscode', on=lambda event, client: event['event'] == 'question' and client.answer(
            event, 'skip' if event['kind'] == 'wiring' else event['choices'][0]))
        code, report = self.start(client, attended=True, wired=('fixture',))
        self.assertEqual((code, report['verdict']), (0, 'pass-after-rerun'))
        self.assertEqual([(asked['kind'], asked['case'], asked['choice'], asked['by']) for asked in report['questions']],
                         [('wiring', None, 'skip', 'vscode'), ('long-run', None, 'start', 'vscode'), ('attended', f's3 {P}@normal', 'yes', 'vscode')])
        self.assertEqual((report['run']['client'], report['run']['attended']), ('vscode', True))
        lines = []
        for number, event in enumerate(client.lines):
            event['time'] = f'2027-01-15T08:{number // 60:02}:{number % 60:02}.000+00:00'
            text = json.dumps(event).replace(json.dumps(str(self.folder))[1:-1], '/bench').replace('\\\\', '/')
            lines.append(re.sub(r'\d{8}-\d{6}-[0-9a-f]{7}', '20270115-080000-1234567', text))
        return lines

    def test_the_events_tell_the_run_and_every_case_starts_and_ends(self):
        self.outcomes = {B: ['failed', 'failed']}
        client = Client()
        code, report = self.start(client)
        self.assertEqual((code, report['verdict']), (1, 'fail'))
        plan = client.of('plan')[0]
        self.assertEqual({found['id']: found['reasons'] for found in plan['cases']}, {
            f's3 {A}@normal': [], f's3 {B}@normal': [], f's3 {C}@bench': [], f's3 {W}@normal': ['missing equipment: fixture'],
            f's3 {P}@normal': [ATTENDED_REASON]})
        self.assertEqual((plan['expected_s'], plan['untimed']), (0, 3))
        self.assertEqual([(event['phase'], event['image']) for event in client.of('phase')], [
            ('preflight', None), ('build', 'normal'), ('build', 'bench'), ('test', 'normal'), ('rerun', 'normal'),
            ('flash', 'bench'), ('test', 'bench'), ('restore', 'normal')])
        self.assertEqual([(event['case'].split('::')[1], event['attempt'], event['verdict'], event['final'])
                          for event in client.of('case-result')],
                         [('test_smoke@normal', 1, 'pass', True), ('test_capture@normal', 1, 'fail', False),
                          ('test_capture@normal', 2, 'fail', True), ('test_stall@bench', 1, 'pass', True)])
        self.assertEqual([(event['case'], event['attempt']) for event in client.of('case-start')],
                         [(event['case'], event['attempt']) for event in client.of('case-result')])
        failed = client.of('case-result')[1]
        self.assertEqual((failed['message'].splitlines()[0], failed['file'], failed['line']),
                         ('AssertionError: lost 3 samples', 'host/test/hil/test_capture.py', 41))
        end = client.of('run-end')[0]
        self.assertEqual((end['target'], end['verdict'], end['restored'], end['stopped']), ('s3', 'fail', True, None))
        self.assertEqual(hil.read_json(Path(end['report'])), report)
        self.assertEqual((client.lines[-1]['event'], client.lines[-1]['code']), ('end', 1))
        self.assertEqual(client.of('question'), [])

    def check_stopped(self, on, phase, *, image=None, case=None, restored, verdicts, code=2, verdict='stopped'):
        """A run that `on` stops: it ends in `phase`, puts the board back and leaves no record."""
        client = Client(on=on)
        found, report = self.start(client)
        self.assertEqual((found, report['verdict']), (code, verdict))
        stopped = report['run']['stopped']
        self.assertEqual((stopped['phase'], stopped['image'], stopped['case']), (phase, image, case))
        self.assertEqual([row['verdict'] for row in report['tests'] if row['verdict'] != 'deferred'], verdicts)
        self.assertEqual(client.of('run-end')[0]['restored'], restored)
        self.assertEqual(self.restored is not None, bool(restored))
        self.assertFalse(recovery_path(self.folder / 'bench.lock').exists())
        self.assertFalse((self.folder / 'bench.lock').exists())
        self.assertEqual(client.lines[-1]['event'], 'end')
        return client, report

    @staticmethod
    def stop_at(name, **fields):
        def on(event, client):
            if event['event'] == name and all(event.get(key) == value for key, value in fields.items()):
                client.events._take('{"stop": true}')
        return on

    def test_a_stop_in_the_preflight_or_a_build_never_touches_the_board(self):
        self.check_stopped(self.stop_at('phase', phase='preflight'), 'preflight', restored=None, verdicts=['pending'] * 3)
        with patch.object(self, 'build', wraps=self.build) as build:
            self.check_stopped(self.stop_at('phase', phase='build', image='normal'), 'build', image='normal', restored=None,
                               verdicts=['pending'] * 3)
            self.assertEqual(build.call_count, 1)  # it ended, and the next one didn't start
        self.check_stopped(self.stop_at('phase', phase='build', image='bench'), 'build', image='bench', restored=None,
                           verdicts=['pending'] * 3)
        self.assertEqual((self.flashed, self.sessions), ([], 0))

    def test_a_stop_in_a_case_cuts_it_off_and_restores_the_board(self):
        client, report = self.check_stopped(
            self.stop_at('case-start', case=f's3 {B}@normal'), 'test', image='normal', case=B, restored=True,
            verdicts=['pass', 'stopped', 'pending'])
        last = client.of('case-result')[-1]
        self.assertEqual((last['case'], last['verdict'], last['final']), (f's3 {B}@normal', 'stopped', True))
        self.assertEqual(report['tests'][1]['reasons'], ['the run was stopped'])
        self.assertEqual(hil.history.load(self.folder, 'esp32s3')[A, 'normal'].counts['runs'], 1)
        self.assertNotIn((B, 'normal'), hil.history.load(self.folder, 'esp32s3'))

    def test_a_stop_in_the_ota_case_lets_the_restore_bring_its_image_back(self):
        """The case is cut off with either image in either slot; `restore_board` needs both for that (hw_tests/D-83)."""
        ota = 'test_ota.py::test_ota'
        client = Client(on=self.stop_at('case-start'))
        code, report = self.start(client, ['update'], cases=[case(ota, group='update')])
        self.assertEqual((code, report['run']['stopped']['case']), (2, ota))
        self.assertEqual([event['image'] for event in client.of('phase') if event['phase'] == 'build'], ['normal', 'ota-candidate'])
        self.assertEqual((self.restored, self.pair.baseline.elf_sha, self.pair.candidate.elf_sha), ('n' * 64, 'n' * 64, 'o' * 64))

    def test_a_withdrawal_in_the_ota_case_changes_nothing_for_its_restore(self):
        """The restore after a cut-off OTA case goes over USB, so it needs no confirmation (hw_tests/D-52, hw_tests/D-83)."""
        ota = 'test_ota.py::test_ota'
        stop = self.stop_at('case-start', case=f's3 {ota}@normal')

        def on(event, client):
            if event['event'] == 'case-start':
                confirm.withdraw('fixture')
            stop(event, client)

        confirmed(bench_file(self.folder, 'fixture'))
        cases = [case(ota, group='update'), case(W, group='update', image='bench', needs=('bare', 'fixture'))]
        code, report = self.start(Client(on=on), ['update'], cases=cases, wired=('fixture',))
        self.assertEqual((code, report['verdict'], report['bench']['confirmation']['harness']), (2, 'stopped', 'fixture'))
        self.assertEqual((self.pair.baseline.elf_sha, self.pair.candidate.elf_sha), ('n' * 64, 'o' * 64))
        self.assertTrue(report['restore']['bench_refused'])

    def test_only_the_session_of_the_ota_case_leaves_its_images(self):
        """A session after it can't have left them, so a restore refuses them there (hw_tests/D-83)."""
        cases = [case('test_ota.py::test_ota', group='update'), case(C, group='update', image='bench')]
        self.start(Client(on=self.stop_at('case-start', case=f's3 {C}@bench')), ['update'], cases=cases)
        self.assertIsNone(self.pair)

    def test_a_stop_in_a_rerun_leaves_the_failure(self):
        self.outcomes = {B: ['failed']}
        _, report = self.check_stopped(self.stop_at('case-start', attempt=2), 'rerun', image='normal', case=B, restored=True,
                                       verdicts=['pass', 'fail', 'pending'], code=1, verdict='fail')
        self.assertFalse(report['tests'][1]['rerun'])

    def test_a_stop_during_a_flash_takes_effect_when_it_has_ended(self):
        self.check_stopped(self.stop_at('writing', image='bench'), 'flash', image='bench', restored=True,
                           verdicts=['pass', 'pass', 'pending'])
        self.assertEqual((self.flashed, self.restored), (['bench'], 'b' * 64))

    def test_a_stop_between_two_sessions_starts_no_other(self):
        self.check_stopped(self.stop_at('case-result', case=f's3 {B}@normal'), 'test', image='normal', restored=True,
                           verdicts=['pass', 'pass', 'pending'])
        self.assertEqual(self.flashed, [])

    def test_a_stop_during_the_restore_or_after_the_last_case_changes_nothing(self):
        for on in (self.stop_at('phase', phase='restore'), self.stop_at('case-result', case=f's3 {C}@bench')):
            client = Client(on=on)
            code, report = self.start(client)
            self.assertEqual((code, report['verdict'], report['run']['stopped']), (0, 'pass', None))
            self.assertTrue(client.of('run-end')[0]['restored'])

    def test_a_client_that_goes_away_in_a_case_still_gets_its_board_restored(self):
        def on(event, client):
            if event['event'] == 'case-start':
                client.broken = True

        client = Client(on=on)
        code, report = self.start(client)
        self.assertEqual((code, report['verdict'], report['run']['stopped']['reason']),
                         (2, 'stopped', 'the client closed stdout'))
        self.assertTrue(report['restore']['bench_refused'])

    def test_a_closed_stdout_of_a_terminal_run_still_gets_the_board_restored(self):
        client = Client()
        lines = []

        def write(text):
            lines.append(text)
            if B in text:
                raise BrokenPipeError
            return len(text)

        client.events.stream = None
        client.events.terminal = Mock(write=write)
        code, report = self.start(client)
        self.assertEqual((code, report['verdict'], report['run']['stopped']['reason']), (2, 'stopped', 'stdout was closed'))
        self.assertTrue(report['restore']['bench_refused'])
        self.assertFalse(recovery_path(self.folder / 'bench.lock').exists())

    def test_a_session_that_ends_badly_closes_its_case_and_keeps_the_others(self):
        for error, verdict, code in ((subprocess.TimeoutExpired('pytest', 1800), 'error', 3),
                                     (KeyboardInterrupt(), 'stopped', 3), (None, 'error', 3)):
            def fails(node, error=error):
                if node == B:
                    raise error or SystemExit(1)

            self.fails = fails
            client = Client()
            with self.subTest(error=error):
                found, report = self.start(client)
                self.assertEqual((found, report['verdict']), (code, 'error'))
                self.assertEqual([row['verdict'] for row in report['tests'][:3]], ['pass', verdict, 'pending'])
                self.assertEqual([event['case'] for event in client.of('case-start')],
                                 [event['case'] for event in client.of('case-result')])
                self.assertEqual(client.of('case-result')[-1]['verdict'], verdict)
                self.assertTrue(report['restore']['bench_refused'])

    def test_a_yes_to_the_wiring_question_starts_the_wired_cases(self):
        client = Client(name='vscode', on=lambda event, client: event['event'] == 'question' and client.answer(event, 'confirm'))
        self.keep(smoke=1000)  # a run with wired cases asks no second question
        code, report = self.start(client, wired=('fixture',))
        self.assertEqual((code, report['verdict']), (0, 'pass'))
        [question] = client.of('question')
        self.assertEqual((question['kind'], question['choices'], question['case']), ('wiring', ['confirm', 'skip'], None))
        self.assertEqual((question['harness']['harness'], question['harness']['boards'], question['harness']['withdraws']),
                         ('fixture', ['h723', 'main'], []))
        self.assertLess(client.lines.index(question), client.lines.index(client.of('plan')[0]))
        self.assertIn(f's3 {W}@normal', [event['case'] for event in client.of('case-start')])
        self.assertEqual((report['bench']['confirmation']['harness'], report['bench']['confirmation']['by']), ('fixture', 'vscode'))
        self.assertNotIn('confirm_pins', report['run'])
        self.assertIn('confirmation.json', report['artifacts'])
        self.assertEqual([asked['choice'] for asked in report['questions']], ['confirm'])

    def test_a_wired_case_that_only_everything_runs_is_no_reason_to_ask(self):
        """Its group leaves it out, so a yes would start nothing (hw_tests/D-81)."""
        cases = [case(A), case(W, needs=('bare', 'fixture'), full_only=True)]
        for groups, asked in ((['core'], []), (['everything'], ['wiring'])):
            client = Client(name='vscode', on=lambda event, client: event['event'] == 'question' and client.answer(event, 'skip'))
            _, report = self.start(client, groups, cases, wired=('fixture',))
            with self.subTest(groups=groups):
                self.assertEqual([event['kind'] for event in client.of('question')], asked)
                self.assertIn(confirm.not_confirmed('fixture'), report['tests'][1]['reasons'])

    def test_a_run_of_an_agent_starts_the_rest_and_names_the_command(self):
        client = Client(name='agent')
        code, report = self.start(client, wired=('fixture',))
        self.assertEqual((code, report['bench']['confirmation'], client.of('question')), (0, None, []))
        self.assertEqual({row['id']: row['reasons'] for row in report['tests'] if row['reasons']},
                         {W: [confirm.not_confirmed('fixture')], P: [ATTENDED_REASON]})
        confirmed(self.folder / 'bench.toml', by='agent')
        code, report = self.start(Client(name='agent'), wired=('fixture',))
        self.assertEqual((code, report['bench']['confirmation']['by']), (0, 'agent'))
        self.assertEqual([row['id'] for row in report['tests'] if row['reasons']], [P])

    def test_a_skipped_harness_stays_out_of_the_run_whoever_confirms_it_meanwhile(self):
        def on(event, client):
            if event['event'] == 'question':
                client.answer(event, 'skip')
            elif event['event'] == 'plan':
                confirmed(self.folder / 'bench.toml')

        client = Client(name='vscode', on=on)
        code, report = self.start(client, ['core'], wired=('fixture',))
        self.assertEqual((code, report['bench']['confirmation']), (0, None))
        self.assertNotIn(f's3 {W}@normal', [event['case'] for event in client.of('case-start')])

    def wiring_ends(self, how, *, at, attempt=1):
        """A run that began with a confirmation, and `how` is called when the case `at` has ended its attempt. Returns its
        client and report. The wired case is in the second session, of the image `bench`, and fails once."""
        cases = [case(A), case(W, image='bench', needs=('bare', 'fixture'))]

        def on(event, client):
            if event['event'] == 'case-result' and event['case'].split('@')[0] == f's3 {at}' and event['attempt'] == attempt:
                how()

        confirmed(bench_file(self.folder, 'fixture'))
        self.outcomes = {W: ['failed', 'passed']}
        client = Client(on=on)
        _, report = self.start(client, ['core'], cases, wired=('fixture',))
        self.assertTrue(report['restore']['bench_refused'])  # over USB
        self.assertFalse(recovery_path(self.folder / 'bench.lock').exists())
        return client, report

    def test_a_withdrawal_ends_the_run_before_its_next_session_with_wired_cases(self):
        def change_the_harness():
            path = self.folder / 'bench.toml'
            path.write_text(path.read_text(encoding='utf-8').replace('reset_target = 0 ', '# '), encoding='utf-8')

        for how in (lambda: confirm.withdraw('fixture'), change_the_harness):
            for at, started in ((A, [A]), (W, [A, W])):  # before its first session, and before its rerun
                with self.subTest(at=at, how=how):
                    client, report = self.wiring_ends(how, at=at)
                    self.assertEqual(report['verdict'], 'error')
                    self.assertIn("the confirmation of harness 'fixture' was taken back", report['errors'][0])
                    self.assertEqual([event['case'].split()[1].split('@')[0] for event in client.of('case-start')], started)
                    bench_file(self.folder, 'fixture')  # as it was: the confirmation ended all the same
                    self.assertEqual(confirm.refresh(confirm.read_bench(self.folder / 'bench.toml')), {})

    def test_the_end_of_the_twelve_hours_does_not_end_a_run(self):
        def later():  # another command, 13 hours on
            bench = confirm.read_bench(self.folder / 'bench.toml')
            self.assertEqual(confirm.refresh(bench, datetime.now(timezone.utc) + timedelta(hours=13)), {})

        client, report = self.wiring_ends(later, at=A)
        self.assertEqual((report['verdict'], report['errors']), ('pass-after-rerun', []))
        self.assertEqual([event['attempt'] for event in client.of('case-start')], [1, 1, 2])
        client = Client(name='agent')
        self.start(client, ['core'], [case(W, needs=('bare', 'fixture'))], wired=('fixture',))
        self.assertEqual(client.of('case-start'), [])  # but no other begins with it

    def test_a_long_unwired_run_asks_first(self):
        self.keep(smoke=100, capture=100, stall=20)
        client = Client(on=lambda event, client: event['event'] == 'question' and client.answer(event, 'skip'))
        self.assertEqual(self.start(client), (2, None))  # 220 s of cases, 7 s of checks and two images
        self.assertEqual(client.of('question')[0]['text'], 'This run takes about 6 min. Start it?')
        self.assertEqual(client.lines[-1]['code'], 2)
        client = Client(on=lambda event, client: event['event'] == 'question' and client.answer(event, 'start'))
        code, report = self.start(client)
        self.assertEqual((code, report['questions'][0]['choice'], report['questions'][0]['by']), (0, 'start', 'client'))
        client = Client()
        self.assertEqual(self.start(client, ['safety'])[0], 0)  # short
        self.assertEqual(client.of('question'), [])

    def test_many_cases_without_a_known_time_are_a_long_run_too(self):
        many = [case(f'test_{number}.py::test_a') for number in range(31)]
        client = Client(on=lambda event, client: event['event'] == 'question' and client.answer(event, 'skip'))
        self.assertEqual(self.start(client, ['core'], cases=many), (2, None))
        self.assertIn(' plus 31 cases without a known time. Start it?', client.of('question')[0]['text'])

    def test_an_error_before_the_run_is_an_event_too(self):
        client = Client()
        code, report = self.start(client, ['nightly'])
        self.assertEqual((code, report), (3, None))
        self.assertIn('unknown group nightly', client.of('error')[0]['text'])
        self.assertEqual((client.lines[-1]['event'], client.lines[-1]['code']), ('end', 3))

    def test_an_unexpected_error_is_an_event_with_a_traceback_on_stderr(self):
        client = Client()
        with patch.object(hil, 'run_selected', side_effect=AttributeError('no such thing')), \
                redirect_stderr(io.StringIO()) as shown:
            self.assertEqual(self.start(client), (3, None))
        self.assertEqual([(event['event'], event.get('text'), event.get('code')) for event in client.lines],
                         [('error', 'AttributeError: no such thing', None), ('end', None, 3)])
        self.assertIn('Traceback', shown.getvalue())

    def test_only_a_terminal_or_the_extension_may_start_attended_cases(self):
        def run(*options, terminal=False):
            argv = ['run', 's3', 'core', '--attended', '--inventory', str(EXAMPLE), '--lock-path', str(self.folder / 'l'), *options]
            shown = io.StringIO()  # either as events or as the message of the command
            with patch.object(hil, 'is_terminal', return_value=terminal), patch.object(hil, 'run_selected', return_value=0) as run, \
                    patch.object(hil, 'event_stream', side_effect=lambda *args: event_stream(False)), redirect_stderr(shown), \
                    redirect_stdout(shown):
                code = hil.main(argv)
            self.assertEqual('needs a person' in shown.getvalue(), not run.called)
            return code

        self.assertEqual(run(), 3)  # an agent, a script or a pipe
        self.assertEqual(run('--events'), 3)
        self.assertEqual(run('--events', '--client', 'agent'), 3)
        self.assertEqual(run('--events', terminal=True), 3)
        self.assertEqual(run('--events', '--client', 'vscode'), 0)
        self.assertEqual(run(terminal=True), 0)
        self.assertFalse((self.folder / 'l').exists())

    def test_no_selection_starts_an_attended_case_without_the_option(self):
        ids = self.folder / 'ids'
        ids.write_text(f's3 {P}\ns3 {A}\n', encoding='utf-8')
        for groups, options in ((['everything'], {}), (['core'], {}), ([], dict(ids=ids))):
            code, report = self.start(Client(), groups=groups, **options)
            self.assertEqual(code, 0)
            row = next(row for row in report['tests'] if row['id'] == P)
            self.assertEqual((row['verdict'], row['reasons'], row['attempts']), ('deferred', [ATTENDED_REASON], []))


def write():
    test = RunTests('test_a_whole_run_as_recorded')
    test.setUp()
    try:
        RECORDED.write_text('\n'.join(test.record()) + '\n', encoding='utf-8', newline='\n')
    finally:
        test.doCleanups()


if __name__ == '__main__':
    write() if sys.argv[1:] == ['--write'] else unittest.main()
