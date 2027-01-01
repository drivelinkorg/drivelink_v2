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
quiet = '--hide-log' in sys.argv
log = None
for line in sys.stdin:
    line = line.strip()
    print(f'(h723) {{line}}')
    file = re.fullmatch(r'logFile "(.*)" true', line)
    if file:
        log = open(file[1], 'w', buffering=1)
        log.write({log!r})
    if line.startswith('log "'):
        print(line[5:-1], file=log)
    trace = re.fullmatch(r'bench TraceTo "(.*)"', line)
    if trace:
        open(trace[1], 'w').write({trace!r})
    if line.startswith('echo '):
        # Renode's log comes from another thread: on the console it can part an answer.
        print(line[6:-1] if quiet else f'{{line[6:-2]}}[INFO] h723: Machine paused.\\n{{line[-2]}}', end='\\r\\n')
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

    def test_each_breach_of_the_models_is_found_in_their_source(self):
        (self.root / 'A.cs').write_text('''
            bench.Breach("RM0468 1.2", $"key 0x{value:X8} (again)");
            Error(Strberr, "4.7.4", $"byte {at} twice");
            if (Writable("10.26")) { }
            private bool Writable(string section) {
                bench.Breach("PY25Q64HA " + section, "erase without");
            private bool NeedQuad(string section) {
                bench.Breach("PY25Q64HA " + section, "four lines");
        ''')
        found = renode_h723_rules.reports(self.root)
        self.assertEqual(set(found), {'RM0468 1.2: key 0x{value:X8} (again)', 'RM0468 4.7.4: byte {at} twice',
                                      'PY25Q64HA 10.26: erase without'})
        self.assertTrue(found['RM0468 1.2: key 0x{value:X8} (again)'].match('RM0468 1.2: key 0x12 (again) (pc 0x1)'))
        self.assertGreater(len(renode_h723_rules.reports(renode_h723.MODELS)), 25)


class Emulator:
    """What a scenario needs of Renode, for a trace that is there already."""
    events, led, judge = renode_h723.Renode.events, renode_h723.Renode.led, renode_h723.Renode.judge
    trouble, load, saving_at_reset = renode_h723.Renode.trouble, renode_h723.Renode.load, renode_h723.Renode.saving_at_reset
    TROUBLE = renode_h723.Renode.TROUBLE

    def __init__(self, folder, text, log='', ended=None):
        self.process = types.SimpleNamespace(poll=lambda: ended, returncode=ended)
        self.trace_file, self.log_file, self.output = (folder / name for name in ('trace.txt', 'log.txt', 'renode.txt'))
        self.trace_file.write_text(text)
        self.log_file.write_text(log)
        self.output.write_text('its last words\n')
        self.folder, self.commands = folder, []

    def catch_up(self):
        pass

    def file(self, name):
        return self.folder / f'scratch-{name}'

    def add(self, *events):
        with open(self.trace_file, 'a') as file:
            file.write(trace(*events))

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

    def judge(self, *events, log='', ended=None):
        Emulator(self.root, trace(*events), log, ended).judge()

    def test_a_broken_rule_fails_the_scenario(self):
        self.judge((1, 'reset Pin'), log='[1] [WARNING] dwt: Unhandled write\n')
        breach = '[1] [ERROR] bench: breach\n'
        with self.assertRaisesRegex(renode_h723.Failed, r'\Abroken rule at 2\.000 s, RM0468 4\.5\.1: x \(and 1 more\)\Z'):
            self.judge((2_000_000, 'breach RM0468 4.5.1: x'), (2_100_000, 'gap g'), (3_000_000, 'breach y'),
                       log=f'{breach}[1] [ERROR] cpu: CPU abort\n', ended=1)

    def test_what_went_wrong_before_the_broken_rule_gives_no_verdict(self):
        breach = (2_000_000, 'breach RM0468 4.5.1: x')
        logged = '[1] [ERROR] bench: breach\n'
        for events, log, says in (
                (((1, 'gap a mode'),), '', 'a mode'), (((1, 'gap a mode'), breach), logged, 'a mode'),
                ((), '[1] [WARNING] sysbus: ReadDoubleWord from non existing peripheral at 0x1\n', 'non existing peripheral'),
                ((breach,), f'[1] [ERROR] cpu: CPU abort [PC=0x0]\n{logged}', 'CPU abort')):
            with self.subTest(says), self.assertRaisesRegex(renode_h723.NoVerdict, f'no verdict: the emulator .*{says}'):
                self.judge(*events, log=log)
        with self.assertRaisesRegex(renode_h723.NoVerdict, 'Renode ended with 1: its last words'):
            self.judge(ended=1)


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
        board.emulator.file('flash').write_bytes(flash)
        board.run = renode_h723.emulator_run.Runs(self.root)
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

    @staticmethod
    def flash(name):
        return LOADER.ljust(renode_h723.SECTOR, b'\xff') + APPS[name].ljust(7 * renode_h723.SECTOR, b'\xff')

    def test_a_pattern_has_to_come_after_its_moment(self):
        edges, us = blink(1_000_000, *[(400, 100)] * 6)
        board = self.board(trace(*edges, *blink(us + 2_000_000, *[(120, 880)] * 4)[0]))
        board.require_pattern(renode_h723.h723_led.INSTALL, 0, 'then')
        for kind, after_us in ((renode_h723.h723_led.ROLLBACK, 0), (renode_h723.h723_led.INSTALL, us)):
            with self.assertRaisesRegex(renode_h723.Failed, f'then: no {kind} pattern on the LED, but'):
                board.require_pattern(kind, after_us, 'then')

    def test_a_reset_counts_from_where_the_wait_began(self):
        board = self.board(trace((0, 'reset PowerOn'), (5, 'reset Pin')))
        board.emulator.command = lambda line, _limit_s=0: line == 'start' and board.emulator.add((9, 'reset Pin'))
        self.assertEqual(board.pin_reset(), 9)
        with self.assertRaisesRegex(renode_h723.Failed, r'0 of 1 resets came within 0\.1 s'):
            board.resets(3, 1, .1)
        board.run.stopping.set()
        with self.assertRaises(renode_h723.emulator_run.Stopped):
            board.resets(3, 1)
        board.emulator.process.poll = lambda: 1
        with self.assertRaisesRegex(renode_h723.NoVerdict, 'Renode ended'):
            board.resets(3, 1)

    def bad_update(self, cause, pattern=(100, 400), reboot='Software'):
        board = self.board(trace((0, 'reset PowerOn')), flash=self.flash('off'))
        board.start = board.app = board.pause = lambda: None
        shown = []
        board.require_app = lambda *wanted: shown.append(wanted)

        def cli(command, *_):
            if command == 'reboot':
                board.emulator.add((10, f'reset {reboot}'), (20, f'reset {cause}'), *blink(1_000_000, *[pattern] * 6)[0])
        board.cli = cli
        renode_h723.bad_update(board, 'hang', 'Watchdog')
        self.assertEqual(shown, [('off', 0, False, 0, 'at the start'), ('off', 0, False, 0, 'after the update to hang')])

    def test_a_bad_update_needs_its_cause_and_the_rollback(self):
        self.bad_update('Watchdog')
        for wrong, message in (({'cause': 'Software'}, 'the update to hang: the resets Software, Software, not Software, Watchdog'),
                               ({'cause': 'Watchdog', 'reboot': 'Pin'}, 'the resets Pin, Watchdog, not Software, Watchdog'),
                               ({'cause': 'Watchdog', 'pattern': (400, 100)}, 'the update to hang: no rollback pattern')):
            with self.subTest(wrong), self.assertRaisesRegex(renode_h723.Failed, message):
                self.bad_update(**wrong)

    def cut(self, cuts=1, pattern=(400, 100), flash='variant'):
        board = self.board(trace((0, 'reset PowerOn'), (5, 'cut nor-erase 0x1')), flash=self.flash(flash))
        board.app = board.pause = lambda: None
        shown = []
        board.require_app = lambda *wanted: shown.append(wanted)

        def command(line, _limit_s=0):
            board.emulator.commands.append(line)
            if line == 'start':
                board.emulator.add((10, 'reset Pin'), *[(20 + i, 'cut nor-erase 0x100000') for i in range(cuts)],
                                   *blink(1_000_000, *[pattern] * 6)[0])
        board.emulator.command = command
        renode_h723.cut_and_resume(board, 'started', (('there', renode_h723.h723_led.INSTALL, ('nor-erase', 0x100000, 0x200000, 40)),),
                                   ('variant', 1, True))
        self.assertEqual(shown, [('variant', 1, True, 1, 'after a reset there')])
        return board.emulator.commands

    def test_a_cut_starts_from_the_saved_state_and_has_to_come_once(self):
        saved = {chip: self.root / f'scratch-started.{chip}' for chip in ('flash', 'nor')}
        self.assertEqual(self.cut()[:5], [f'flash Load "{saved["flash"]}" 0', f'nor Load "{saved["nor"]}" 0',
                                          'bench CutAt "nor-erase" 0x100000 0x200000 40', 'bench PinReset', 'start'])
        for wrong, message in (({'cuts': 0}, 'the reset there did not come'), ({'cuts': 2}, 'the reset there did not come'),
                               ({'pattern': (100, 400)}, 'after a reset there: no install pattern'),
                               ({'flash': 'off'}, 'after a reset there: the app slot differs')):
            with self.subTest(wrong), self.assertRaisesRegex(renode_h723.Failed, message):
                self.cut(**wrong)

    def test_the_state_of_an_update_is_saved_at_the_reset_before_the_loader_runs(self):
        emulator = self.board().emulator
        with emulator.saving_at_reset('started'):
            macro = emulator.file('reset.resc').read_text()
            emulator.log_file.write_text('[1] [INFO] saved started\n')
        saved = {chip: emulator.file(f'started.{chip}') for chip in ('flash', 'nor')}
        self.assertEqual(macro.split('\n')[2:6], ['cpu VectorTableOffset 0x08000000', f'flash Save "{saved["flash"]}"',
                                                  f'nor Save "{saved["nor"]}"', 'log "saved started"'])
        self.assertNotIn('Save', emulator.file('reset.resc').read_text())
        emulator.log_file.write_text('')
        with self.assertRaisesRegex(renode_h723.NoVerdict, 'saved started'), emulator.saving_at_reset('started'):
            pass

    def hold(self, name='fault', blinks=7, cause='Software', seen=None, first_us=5_000_000, retry=4.1, resets=3):
        """A hold after `resets` starts, with the first and the second one's times. `seen` is the cause in the trace."""
        seen = seen or cause
        first, _ = blink(first_us, *code(blinks, 4))
        window, open_until = blink(40_100_000, *[(50, 50)] * 20)
        again, _ = blink(int(open_until + retry * 1e6), *code(blinks, 4))
        failures = [(1_000_000 * (i + 1), f'reset {seen}') for i in range(resets)]
        board = self.board(trace((0, 'reset PowerOn'), *failures, *first), flash=self.flash(name))

        def command(line, _limit_s=0):
            if line == 'bench PinReset':
                board.emulator.add((40_000_000, 'reset Pin'), *window, *[(41_500_000 + i, f'reset {seen}') for i in range(3)], *again)
            return ''
        board.emulator.command = command
        renode_h723.hold(board, name, blinks, cause)

    def test_a_hold_needs_its_code_three_resets_and_the_times_of_the_board(self):
        hang = {'name': 'hang', 'blinks': 8, 'cause': 'Watchdog', 'first_us': 12_900_000, 'retry': 12.7}
        self.hold()
        self.hold(**hang)
        for wrong, message in (({'seen': 'Watchdog'}, 'not three of Software'), ({'resets': 2}, 'not three of Software'),
                               ({'retry': 5}, 'the way to the hold took'), ({**hang, 'first_us': 10_000_000}, 'the way to the hold took'),
                               ({**hang, 'seen': 'Software'}, 'not three of Watchdog')):
            with self.subTest(wrong), self.assertRaisesRegex(renode_h723.Failed, message):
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

    def renode(self, ends=False, ignores_term=False, answers=None, trace='', log=''):
        self.program = self.script('renode', RENODE.format(pids=str(self.pids), ends=ends, ignores_term=ignores_term,
                                                           answers=answers or {}, trace=trace, log=log))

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
        self.assertEqual(sorted(path.name for path in (self.out / 'bad').iterdir()), ['cli.jsonl', 'log.txt', 'renode.txt', 'trace.txt'])
        self.assertEqual(json.loads((self.out / 'bad/cli.jsonl').read_text())['code'], 5)
        self.assert_nothing_is_left(2)

    def test_live_logs_stay_in_scratch_and_copy_out_on_failure(self):
        seen = []

        def check(board):
            seen.append((board.emulator.output.parent, board.emulator.log_file.parent, board.emulator.trace_file.parent,
                         board.emulator.scratch, list(board.folder.iterdir())))
            raise renode_h723.Failed('stop')
        code, _ = self.run_main({'one': check})
        self.assertEqual(code, 1)
        out_dir, log_dir, trace_dir, scratch, during = seen[0]
        self.assertEqual((out_dir, log_dir, trace_dir), (scratch, scratch, scratch))
        self.assertNotEqual(scratch, self.out / 'one')
        self.assertEqual(during, [])
        self.assertEqual(sorted(path.name for path in (self.out / 'one').iterdir()), ['log.txt', 'renode.txt', 'trace.txt'])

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
        self.renode(log='[1] [ERROR] cpu: CPU abort\n')
        code, output = self.run_main({'one': lambda board: board.cli('refused')})
        self.assertRegex(output, r'(?m)^FAIL  one .*no verdict: the emulator lacks something or failed: cpu: CPU abort$')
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
