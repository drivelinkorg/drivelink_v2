"""tools/renode_h723.py without Renode: the images, the pin, the size of the models, what a scenario reads and refuses,
and runs against a stand-in for Renode."""
import contextlib
import io
import json
from pathlib import Path
import re
import signal
import sys
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import bench_fw
from emulator_case import EmulatorRuns, PinnedProgram, ScratchFolder, help_text
import renode_h723
import renode_h723_rules

LINUX = sys.platform == 'linux'
LOADER, SEED = b'L' * 1000, b'S' * 0x100000
APPS = {name: name.encode() * 5000 for name in ('off', 'variant', 'fault', 'hang')}

# Carries out the monitor's `echo`, and what `answers` has for a command. Writes down its PID.
RENODE = '''
import os, re, signal, sys, time
with open({pids!r}, 'a') as pids:
    pids.write(f'{{os.getpid()}}\\n')
if {ignores_term}:
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
if {ends}:
    sys.exit('no such option')
answers = {answers!r}
for line in sys.stdin:
    line = line.strip()
    print(f'(h723) {{line}}')
    trace = re.fullmatch(r'bench TraceTo "(.*)"', line)
    if trace:
        open(trace[1], 'w').write({trace!r})
    if line.startswith('echo '):
        print(line[6:-1], end='\\r\\n')
    for start, answer in answers.items():
        if line.startswith(start):
            print(answer)
            if answer == 'hang':
                time.sleep(60)
            if answer == 'end':
                sys.exit(3)
    sys.stdout.flush()
'''


def trace(*events):
    return ''.join(f'{us} {text}\n' for us, text in events)


def blink(start_us, *pulses):
    """The LED's edges for (on, off) times in ms, and the time after the last."""
    edges, us = [], start_us
    for on, off in pulses:
        edges += [(us, 'led 1'), (us + on * 1000, 'led 0')]
        us += (on + off) * 1000
    return edges, us


def code(blinks, groups):
    return ([(150, 150)] * (blinks - 1) + [(150, 1250)]) * groups


class ImagesTest(ScratchFolder):
    """The images are checked before any scenario starts."""

    def images(self, seed=None, broken=None):
        def build_dir(firmware, name):
            folder = firmware / name
            folder.mkdir(parents=True, exist_ok=True)
            (folder / 'drivelink_h723_app.bin').write_bytes(APPS[name])
            if name == 'off':
                (folder / 'drivelink_h723_loader.bin').write_bytes(LOADER)
            return folder

        def check(args, _memory, build):
            self.assertEqual((args.startup_test, args.app_only), (build.name, build.name != 'off'))
            if build.name == broken:
                raise ValueError(f'{build}: built with another startup test')
        memory = {'nor': {'regions': {'kv': {'offset': '0x700000', 'size_bytes': 0x100000}}}, 'flash': {'app': {'size_bytes': 917504}}}
        with mock.patch.object(bench_fw, 'h723_memory_map', return_value=memory), \
                mock.patch.object(bench_fw, 'h723_build_dir', side_effect=build_dir), \
                mock.patch.object(bench_fw, 'check_h723_binaries', side_effect=check), \
                mock.patch.object(bench_fw, 'h723_app_image', side_effect=lambda path: bench_fw.AppImage(path, path.parent.name, '1', 'p')):
            return renode_h723.read_images(seed or self.seed(), self.root)

    def seed(self, text='open(sys.argv[1], "wb").write(b"S" * 0x100000)'):
        return self.script('seed', f'import sys\n{text}')

    @unittest.skipUnless(LINUX, 'the seed program is a script here')
    def test_the_whole_slot_is_the_image_and_erased_flash(self):
        images = self.images()
        self.assertEqual((images.loader, images.seed, images.kv_offset), (LOADER, SEED, 0x700000))
        slot = images.slot('variant')
        self.assertEqual(len(slot), 7 * 128 * 1024)
        self.assertEqual(slot, APPS['variant'] + b'\xff' * (len(slot) - len(APPS['variant'])))

    @unittest.skipUnless(LINUX, 'the seed program is a script here')
    def test_a_wrong_image_names_the_check_that_builds_it(self):
        with self.assertRaisesRegex(renode_h723.Missing, r'another startup test: run python .* --only fw-h723 --force'):
            self.images(broken='hang')

    @unittest.skipUnless(LINUX, 'the seed program is a script here')
    def test_a_seed_that_fails_or_has_the_wrong_size_is_refused(self):
        with self.assertRaisesRegex(renode_h723.Missing, 'seed: no space'):
            self.images(self.seed('sys.exit("no space")'))
        with self.assertRaisesRegex(renode_h723.Missing, 'wrote 1 bytes, not the 1048576'):
            self.images(self.seed('open(sys.argv[1], "wb").write(b"S")'))
        with self.assertRaisesRegex(renode_h723.Missing, 'the seed program'):
            self.images(self.root / 'none')


class ProgramTest(PinnedProgram, ScratchFolder):
    runner, archive, cache = renode_h723, 'renode_v1-portable/renode', 'renode'

    def test_the_pin_names_one_release(self):
        pin = json.loads(renode_h723.PINS.read_text(encoding='utf-8'))
        version = re.escape(pin['version'])
        self.assertRegex(pin['url'], r'\Ahttps://github\.com/renode/renode/releases/download/'
                         rf'v{version}/renode-{version}\.linux-portable\.tar\.gz\Z')
        self.assertRegex(pin['sha256'], r'\A[0-9a-f]{64}\Z')

    def test_the_check_names_what_this_system_lacks(self):
        for system, machine, wanted in (('Linux', 'x86_64', 0), ('Windows', 'AMD64', 2), ('Linux', 'aarch64', 2)):
            output = io.StringIO()
            with mock.patch.object(renode_h723.platform, 'system', return_value=system), \
                    mock.patch.object(renode_h723.platform, 'machine', return_value=machine), contextlib.redirect_stderr(output):
                self.assertEqual(renode_h723.main(['--check']), wanted)
            if wanted:
                self.assertIn(f'not {system} on {machine}', output.getvalue())


class ModelsTest(ScratchFolder):
    def test_blank_lines_and_comments_do_not_count(self):
        (self.root / 'A.cs').write_text('// a\n\nint a;   // b\n    /// c\n    {\n')
        (self.root / 'b.repl').write_text('# a\nb: c @ d\n')
        self.assertEqual(renode_h723.model_lines(self.root), {'A.cs': 2, 'b.repl': 1})

    def test_the_models_stay_within_their_limit(self):
        self.assertLessEqual(sum(renode_h723.model_lines().values()), renode_h723.MODEL_LINES)

    def test_every_rule_of_a_model_is_broken_once(self):
        """Each section that a model can report has a rule which breaks it."""
        sections = set()
        for path in renode_h723.MODELS.glob('*.cs'):
            text = path.read_text(encoding='utf-8')
            sections |= set(re.findall(r'"((?:RM0468|PY25Q64HA) [\d.]+)"', text))
            sections |= {f'RM0468 {section}' for section in re.findall(r'Error\(\w+, "([\d.]+)"', text)}
            sections |= {f'PY25Q64HA {section}' for section in re.findall(r'(?:Writable|NeedQuad)\("([\d.]+)"\)', text)}
        self.assertGreater(len(sections), 15)
        self.assertEqual(sections, {rule.section for rule in renode_h723_rules.RULES if rule.section})


class Emulator:
    """What a scenario needs of Renode, for a trace that is there already."""
    process = types.SimpleNamespace(poll=lambda: None)
    events, led, judge = renode_h723.Renode.events, renode_h723.Renode.led, renode_h723.Renode.judge
    LOST = renode_h723.Renode.LOST

    def __init__(self, folder, text, output=''):
        self.trace_file, self.output, self.commands = folder / 'trace.txt', output, []
        self.trace_file.write_text(text)

    def text(self):
        return self.output

    def command(self, line, _limit_s=0):
        self.commands.append(line)
        return ''

    def run_for(self, _seconds):
        pass


class TraceTest(ScratchFolder):
    def test_a_line_that_is_still_being_written_is_left_out(self):
        emulator = Emulator(self.root, '5 reset PowerOn\n7 breach RM0468 4.7.3: a b\n9 rese')
        self.assertEqual(emulator.events('reset', 'breach'), [renode_h723.Event(5, 'reset', 'PowerOn'),
                                                              renode_h723.Event(7, 'breach', 'RM0468 4.7.3: a b')])
        self.assertEqual(emulator.events('reset', after_us=6), [])

    def test_the_led_reads_as_on_the_bench(self):
        edges, _ = blink(1_000_000, *code(7, 4))
        shown = Emulator(self.root, trace(*edges)).led()
        found = renode_h723.h723_led.find(shown, renode_h723.h723_led.BLINKS, blinks=7)
        self.assertGreaterEqual(found.repeats, 2)

    def test_a_broken_rule_fails_and_a_gap_gives_no_verdict(self):
        Emulator(self.root, trace((1, 'reset Pin'))).judge()
        with self.assertRaisesRegex(renode_h723.Failed, r'\Abroken rule at 2\.000 s, RM0468 4\.5\.1: x \(and 1 more\)'):
            Emulator(self.root, trace((1, 'gap g'), (2_000_000, 'breach RM0468 4.5.1: x'), (3_000_000, 'breach y'))).judge()
        for text, output in ((trace((1, 'gap a mode')), ''), ('', '[WARNING] sysbus: ReadDoubleWord from non existing peripheral at 0x1\n')):
            with self.assertRaisesRegex(renode_h723.NoVerdict, 'no verdict: the models lack something'):
                Emulator(self.root, text, output).judge()


class BoardTest(ScratchFolder):
    """What a scenario accepts, with the answers of the CLI given."""

    def board(self, text='', answers=None, flash=b''):
        board = renode_h723.Board.__new__(renode_h723.Board)
        apps = {}
        for name, data in APPS.items():
            (self.root / name).write_bytes(data)
            apps[name] = bench_fw.AppImage(self.root / name, name.upper(), '1', 'p')
        board.images = renode_h723.Images(LOADER, apps, SEED, 0)
        board.emulator = Emulator(self.root, text)
        board.emulator.file = lambda name: self.root / f'scratch-{name}'
        board.emulator.file('flash').write_bytes(flash)
        board.cli = lambda command, *_, **__: (answers or {})[command]
        return board

    @staticmethod
    def status(name='variant', slot=1, pending=True, state=0):
        return {'elf_sha256': name, 'running_slot': slot, 'boot_slot': slot, 'pending_confirm': pending, 'state': state}

    def test_the_app_its_slot_its_state_and_the_resumes_count(self):
        resumed = [{'source': 4, 'code': 265, 'count': 1}, {'source': 3, 'code': 265, 'count': 5}, {'source': 4, 'code': 1, 'count': 2}]
        check = ('variant', 1, True, 1, 'then')
        self.board(answers={'ota-status': self.status(), 'diag-entries': resumed}).require_app(*check)
        for wrong in ({'name': 'off'}, {'slot': 0}, {'pending': False}, {'state': 2}):
            with self.subTest(wrong), self.assertRaisesRegex(renode_h723.Failed, 'then: expected variant in slot 1'):
                self.board(answers={'ota-status': self.status(**wrong), 'diag-entries': resumed}).require_app(*check)
        for count, entries in ((0, []), (2, [{'source': 4, 'code': 265, 'count': 2}])):
            with self.assertRaisesRegex(renode_h723.Failed, f'{count} OtaLoaderResumed, not 1'):
                self.board(answers={'ota-status': self.status(), 'diag-entries': entries}).require_app(*check)

    def test_the_app_has_to_use_the_confirmed_uart_link(self):
        uart = trace((1, 'uart 923076'))
        info = {'link_transport': 1, 'link_trial_ms': 0}
        self.board(uart, {'info': info}).app()
        for text, answer in ((uart, {**info, 'link_transport': 0}), (uart, {**info, 'link_trial_ms': 9}),
                             (trace((1, 'uart 115200')), info)):
            with self.assertRaises(renode_h723.Failed):
                self.board(text, {'info': answer}).app()

    def test_the_whole_flash_is_compared(self):
        sector = renode_h723.SECTOR
        good = LOADER.ljust(sector, b'\xff') + APPS['off'].ljust(7 * sector, b'\xff')
        self.board(flash=good).require_flash('off', 'then')
        for at, what in ((0, "the loader's sector"), (sector - 1, "the loader's sector"), (sector, 'the app slot'), (8 * sector - 1, 'the app slot')):
            bad = bytearray(good)
            bad[at] ^= 1
            with self.assertRaisesRegex(renode_h723.Failed, f'then: {what} differs from the image at 0x{0x08000000 + at:08X}'):
                self.board(flash=bytes(bad)).require_flash('off', 'then')

    def hold(self, name='fault', blinks=7, cause='Software', retry=4.1, resets=3):
        """A hold after `resets` starts, with the first and the second one's times."""
        first, _ = blink(5_000_000, *code(blinks, 4))
        window, open_until = blink(20_100_000, *[(50, 50)] * 20)
        again, _ = blink(int(open_until + retry * 1e6), *code(blinks, 4))
        failures = [(1_000_000 * (i + 1), f'reset {cause}') for i in range(resets)]
        text = [(0, 'reset PowerOn'), *failures, *first]
        later = [(20_000_000, 'reset Pin'), *window, *[(21_500_000 + i, f'reset {cause}') for i in range(3)], *again]
        board = self.board(trace(*text), flash=LOADER.ljust(renode_h723.SECTOR, b'\xff') + APPS[name].ljust(7 * renode_h723.SECTOR, b'\xff'))

        def command(line, _limit_s=0):
            if line == 'bench PinReset':
                board.emulator.trace_file.write_text(trace(*text, *later))
            return ''
        board.emulator.command = command
        renode_h723.hold(board, name, blinks, cause)

    def test_a_hold_needs_its_code_three_resets_and_the_times_of_the_board(self):
        self.hold()
        for wrong, message in (({'cause': 'Watchdog', 'name': 'fault'}, None), ({'resets': 2}, 'not three of Software'),
                               ({'retry': 5}, 'the way to the hold took')):
            with self.subTest(wrong):
                if message:
                    with self.assertRaisesRegex(renode_h723.Failed, message):
                        self.hold(**wrong)
        with self.assertRaisesRegex(renode_h723.Failed, 'no hold on 8 blinks'):
            board = self.board(trace((0, 'reset PowerOn'), *blink(5_000_000, *code(7, 4))[0]))
            renode_h723.hold(board, 'hang', 8, 'Watchdog')

    def test_times_are_compared_within_a_tenth(self):
        renode_h723.near(4.5, 4.1, 'it')
        for seconds in (3.6, 4.6):
            with self.assertRaises(renode_h723.Failed):
                renode_h723.near(seconds, 4.1, 'it')


@unittest.skipUnless(LINUX, 'the runner starts programs on Linux only')
class RunTest(EmulatorRuns, ScratchFolder):
    """Whole runs of main() with a stand-in for Renode and scenarios of their own."""

    def setUp(self):
        super().setUp()
        self.pids, self.out = self.root / 'pids', self.root / 'out'
        self.cli = self.script('cli', '''
            import json, sys
            command = sys.argv[sys.argv.index('--json') + 1]
            if command == 'refused':
                print(json.dumps({'ok': False, 'error': 'the board said no'}))
                sys.exit(5)
            print('OTA 100%')
            print(json.dumps({'ok': True, 'data': {'command': command}}))
        ''')
        self.renode()
        apps = {name: bench_fw.AppImage(self.cli, name, '1', 'p') for name in APPS}
        self.images = renode_h723.Images(LOADER, apps, SEED, 0)

    def renode(self, ends=False, ignores_term=False, answers=None, trace=''):
        self.program = self.script('renode', RENODE.format(pids=str(self.pids), ends=ends, ignores_term=ignores_term,
                                                           answers=answers or {}, trace=trace))

    def run_main(self, plays, *options):
        """`plays` are the scenarios by name, with an underscore for a hyphen."""
        scenarios = tuple(renode_h723.Scenario(name.replace('_', '-'), play) for name, play in plays.items())
        output = io.StringIO()
        with contextlib.ExitStack() as stack:
            for name, value in (('SCENARIOS', scenarios), ('program', lambda: self.program), ('check_system', lambda: None),
                                ('read_images', lambda _seed: self.images)):
                stack.enter_context(mock.patch.object(renode_h723, name, value))
            for number in renode_h723.emulator_run.SIGNALS:
                stack.callback(signal.signal, number, signal.getsignal(number))
            stack.enter_context(contextlib.redirect_stdout(output))
            stack.enter_context(contextlib.redirect_stderr(output))
            code = renode_h723.main(['--cli', str(self.cli), '--seed', str(self.cli), '--out', str(self.out), *options])
        return code, output.getvalue()

    def test_each_scenario_has_a_renode_of_its_own_and_a_pass_keeps_nothing(self):
        endpoints = []

        def play(board):
            endpoints.append(board.endpoint)
            self.assertEqual(board.cli('info'), {'command': 'info'})
        code, output = self.run_main({'one': play, 'two': play, 'three': play}, '--jobs', '3')
        self.assertEqual(code, 0, output)
        self.assertEqual(sorted(re.findall(r'^pass  (\S+) +[\d.]+ s$', output, re.MULTILINE)), ['one', 'three', 'two'])
        self.assertRegex(output, r'(?m)^Own models: \d+ of 1200 lines \(Bench\.cs \d+, ')
        self.assertIn('3 of 3 scenarios passed', output)
        self.assertEqual(len(set(endpoints)), 3)
        self.assertEqual(list(self.out.iterdir()), [])
        self.assert_nothing_is_left(3)

    def test_a_failure_is_not_repeated_keeps_its_files_and_the_others_still_run(self):
        played = []

        def bad(board):
            played.append(1)
            board.cli('refused')
        code, output = self.run_main({'bad': bad, 'good': lambda board: None}, '--jobs', '1')
        self.assertEqual((code, played), (1, [1]))
        self.assertRegex(output, r"(?m)^FAIL  bad +[\d.]+ s  the CLI's refused: .*the board said no")
        self.assertRegex(output, r'(?m)^pass  good ')
        self.assertIn('1 of 2 scenarios passed; failed: bad', output)
        self.assertEqual(sorted(path.name for path in (self.out / 'bad').iterdir()), ['cli.jsonl', 'renode.txt', 'trace.txt'])
        self.assertEqual(json.loads((self.out / 'bad/cli.jsonl').read_text())['code'], 5)
        self.assert_nothing_is_left(2)

    def test_a_broken_rule_fails_a_scenario_that_passed_otherwise(self):
        self.renode(trace='5 breach RM0468 4.7.3: write without PG\n')
        code, output = self.run_main({'one': lambda board: None})
        self.assertEqual(code, 1)
        self.assertRegex(output, r'(?m)^FAIL  one +[\d.]+ s  broken rule at 0\.000 s, RM0468 4\.7\.3: write without PG$')

    def test_an_error_of_renode_or_of_the_runner_gives_no_verdict(self):
        for answers, message in (({'nor': 'There was an error executing command \'nor\''}, 'Renode: `nor Load'),
                                 ({'include': 'Errors during compilation or loading:'}, 'Renode: `include'),
                                 ({'start': 'end'}, 'Renode ended with 3')):
            self.renode(answers=answers)
            code, output = self.run_main({'one': lambda board: board.emulator.command('start')})
            self.assertEqual(code, 1)
            self.assertRegex(output, rf'(?m)^FAIL  one +[\d.]+ s  no verdict: {re.escape(message)}')
        self.renode()
        code, output = self.run_main({'one': lambda board: board.cli('info')['absent']})
        self.assertRegex(output, r"(?m)^FAIL  one +[\d.]+ s  no verdict: KeyError: 'absent'$")

    def test_a_renode_that_ends_hangs_or_ignores_the_request_to_end(self):
        self.renode(ends=True)
        code, output = self.run_main({'one': lambda board: None})
        self.assertRegex(output, r'(?m)^FAIL  one .*no verdict: Renode ended with 1: no such option$')
        self.renode(ignores_term=True, answers={'emulation RunFor': 'hang'})
        with mock.patch.object(renode_h723, 'RUN_LIMIT_S', .5), mock.patch.object(renode_h723.emulator_run, 'STOP_LIMIT_S', .3):
            code, output = self.run_main({'one': lambda board: board.emulator.run_for(1)})
        self.assertEqual(code, 1)
        self.assertRegex(output, r'(?m)^FAIL  one .*no verdict: Renode did not finish `emulation RunFor "1"` within 0\.5 s$')
        self.assert_nothing_is_left(2)

    def test_an_interrupted_run_leaves_no_program(self):
        started = self.root / 'started'

        def hangs(board):
            started.touch()
            board.emulator.run_for(1)
        self.renode(answers={'emulation RunFor': 'hang'})
        for number in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(number):
                self.assert_a_signal_ends_it(
                    lambda: self.run_main({'hangs': hangs, 'later': lambda board: None}, '--jobs', '1'), started, number)

    def test_only_chooses_the_scenarios(self):
        plays = dict.fromkeys(('one', 'two', 'three'), lambda board: None)
        code, output = self.run_main(plays, '--only', 'three', 'one')
        self.assertEqual((code, sorted(re.findall(r'^pass  (\S+)', output, re.MULTILINE))), (0, ['one', 'three']))
        for options in (('--only', 'four'), ('--jobs', '0'), ('--seed', '')):
            with self.subTest(options), self.assertRaises(SystemExit):
                self.run_main(plays, *options) if options[-1] else renode_h723.main(['--cli', 'x'])

    def test_what_is_missing_ends_the_run_before_any_scenario(self):
        self.cli = self.root / 'none'
        code, output = self.run_main({'one': lambda board: None})
        self.assertEqual(code, 2)
        self.assertIn('build it first', output)
        self.assertFalse(self.pids.exists())

    def test_too_many_lines_of_models_end_the_run(self):
        with mock.patch.object(renode_h723, 'MODEL_LINES', 100):
            code, output = self.run_main({'one': lambda board: None})
        self.assertEqual(code, 2)
        self.assertIn('more than 100 lines', output)


class HelpTest(unittest.TestCase):
    def test_the_program_starts_on_every_system(self):
        text = help_text(renode_h723)
        for scenario in renode_h723.SCENARIOS:
            self.assertIn(scenario.name, text)


if __name__ == '__main__':
    unittest.main()
