"""Which cases use a test file: the real files against what a person read there, and made-up ones (hw_tests/D-79)."""
import unittest

from runner_fakes import FolderTest, real_cases  # first: it puts tools/ on the path
from hilrun.uses import Uses, holds, is_test_file

REAL = Uses()
MOTOR_USERS = {'HIL-MOTOR-MOCK', 'HIL-MOTOR-STALL', 'HIL-MOTOR-FUNCTION', 'HIL-MOTOR-POOL', 'HIL-H723-MOTOR', 'HIL-H723-SHARED',
               # servo_smoke, capture_smoke and testgen_smoke import it, and aux_smoke for the aux and IMU smokes
               'S5-1-FUNCTION', 'S5-1-POOL', 'HIL-CAPTURE-MOCK', 'HIL-TESTGEN-MOCK', 'HIL-AUX-BARE', 'HIL-IMU-MISSING'}


def users(path):
    """The checklist IDs of the hardware cases that use a file."""
    return {name for case in real_cases() if case['boards'] and holds(REAL.by_case(case['nodeid']), path)
            for name in case['checklist']}


class RealTests(unittest.TestCase):
    def test_a_smoke_selects_the_cases_that_run_it(self):
        smokes, raw = 'host/test/', 'firmware/test/uart_comm/'
        safety = {'HIL-SAFETY', 'HIL-SAFETY-BENCH', 'HIL-WATCHDOG'}
        for path, cases in ((smokes + 'motor_smoke.py', MOTOR_USERS), (smokes + 'hardware_smoke.py', {'HIL-CORE-SMOKE'}),
                            (smokes + 'aux_smoke.py', {'HIL-AUX-BARE', 'HIL-IMU-MISSING'}),
                            (smokes + 'time_smoke.py', {'HIL-CLOCK', 'HIL-H723-TIME'}),
                            (smokes + 'testgen_cli_failure.py', {'HIL-TESTGEN-MOCK'}),
                            (raw + 'smoke_sources_firmware.py', {'HIL-SOURCES'}),
                            (raw + 'smoke_safety_firmware.py', {*safety, 'HIL-SOURCES'}),
                            (raw + 'pytest_uart_comm.py', {'HIL-UART-APP'}),
                            ('host/test/hil/_conformance.py', {'HIL-CONFORMANCE', 'HIL-CONFORMANCE-GPIO'}),
                            # Vdev cases, programs outside the runner, and nothing
                            (smokes + 'aux_update_smoke.py', set()), (smokes + 'h723_uart_bench.py', set()),
                            (smokes + 'install_smoke.py', set())):
            with self.subTest(path):
                self.assertEqual(users(path), cases)

    def test_the_raw_smokes_and_the_fixture_cases_share_the_protocol_smoke(self):
        found = users('firmware/test/uart_comm/smoke_protocol_firmware.py')
        fixture = {name for case in real_cases() if case['nodeid'].startswith(('test_fixture.py', 'test_h723_fixture.py'))
                   for name in case['checklist']} - {'C2B-RESET'}  # over the CLI alone
        # smoke_h723_cdc.py imports it, and smoke_core_firmware.py imports that one inside a function.
        self.assertEqual(found, {'HIL-PROTOCOL', 'HIL-H723-CDC', 'HIL-CORE-LAYOUT', 'HIL-SAFE-MODE', 'HIL-SAFETY',
                                 'HIL-SAFETY-BENCH', 'HIL-WATCHDOG', 'HIL-SOURCES', *fixture})

    def test_a_bench_module_counts_for_the_cases_that_name_it(self):
        recovery = {name for case in real_cases() if case['group'] == 'recovery' for name in case['checklist']}
        self.assertEqual(users('host/test/bench/h723_recovery.py'), recovery)
        self.assertEqual(users('host/test/bench/watchdog.py'), recovery | {'HIL-LOOP-ATTRIBUTION'})
        # Shared, and named by these cases too.
        self.assertIn('host/test/bench/stacks.py', REAL.shared)
        self.assertEqual(users('host/test/bench/stacks.py'), {'HIL-AFFINITY', 'HIL-STACK-NORMAL', 'HIL-STACK-BENCH',
                                                              'HIL-H723-STACK', 'HIL-H723-STACK-BENCH'})
        # What every case runs on is no use by one of them.
        for path in ('host/test/bench/__init__.py', 'host/test/hil/_helpers.py', 'host/test/hil/conftest.py',
                     'host/test/bench/groups.py'):
            self.assertEqual(users(path), set(), path)

    def test_a_case_file_selects_all_its_cases(self):
        self.assertEqual(users('host/test/hil/test_motor.py'),
                         {'HIL-MOTOR-MOCK', 'HIL-MOTOR-STALL', 'HIL-MOTOR-FUNCTION', 'HIL-MOTOR-POOL'})
        self.assertEqual(users('host/test/hil/test_uart_comm.py'), {'HIL-UART-APP'})

    def test_a_script_outside_the_runner(self):
        used = REAL.by_script('host/test/aux_hil_bench.py')
        self.assertTrue(holds(used, 'host/test/aux_update_smoke.py'))
        self.assertFalse(holds(used, 'host/test/servo_smoke.py'))

    def test_the_tests_of_the_harness_are_no_test_files(self):
        self.assertTrue(is_test_file('host/test/bench/gone.py'))
        for path in ('host/test/hil/tests/raw_board.py', 'host/test/hil/pytest.ini', 'tools/hil.py'):
            self.assertFalse(is_test_file(path), path)


class MadeUpTests(FolderTest):
    def uses(self, case_file, **others):
        """`Uses` of a tree with test_x.py and other files, named with __ for each folder below host/test."""
        for name, text in {'hil__test_x': case_file, 'bench____init__': '', **others}.items():
            path = self.folder / 'host/test' / (name.replace('__', '/', 1) + '.py')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8')
        return Uses(self.folder)

    def check(self, uses, case, *used, no=()):
        found = uses.by_case(f'test_x.py::{case}')
        for path in used:
            self.assertTrue(holds(found, path), path)
        for path in no:
            self.assertFalse(holds(found, path), path)

    def test_only_what_the_function_and_its_fixtures_name_counts(self):
        uses = self.uses('''
import a_smoke
from b_smoke import run as go
import c_smoke as c
LIMIT = c.LIMIT

@fixture
def rig(base):
    import d_smoke

@fixture
def base():
    from bench import e_helper

def helper():
    go()

def test_a():
    """Not e_smoke.py: a docstring runs nothing."""
    a_smoke.run()

def test_b(request):
    helper()

def test_limit():
    return LIMIT

def test_rig(rig):
    pass

def test_named(request):
    request.getfixturevalue('base')
''')
        a, b, c, d = (f'host/test/{name}_smoke.py' for name in 'abcd')
        e = 'host/test/bench/e_helper.py'
        self.check(uses, 'test_a', a, no=(b, c, d, e, 'host/test/e_smoke.py'))
        self.check(uses, 'test_b[one]', b, no=(a, c, d))
        self.check(uses, 'test_limit', c, no=(a, b))
        self.check(uses, 'test_rig[x]', d, e, no=(a,))
        self.check(uses, 'test_named', e, no=(d,))

    def test_what_every_case_of_the_file_uses(self):
        uses = self.uses('''
import side_effect
import by_mark
import looped
import in_auto
pytestmark = mark(by_mark.X)
if TYPE_CHECKING:
    from only_types import Client

for name in vars(looped):
    globals()[name] = 1

@fixture(autouse=True)
def auto():
    in_auto.run()

def test_a(client: Client):
    pass

def test_b():
    pass
''')
        every = [f'host/test/{name}.py' for name in ('side_effect', 'by_mark', 'looped', 'in_auto')]
        self.check(uses, 'test_a', *every, 'host/test/only_types.py')
        self.check(uses, 'test_b', *every, no=('host/test/only_types.py',))
        # A case that no function defines may use all that the file does.
        self.check(uses, 'test_made_in_the_loop', *every, 'host/test/only_types.py')

    def test_script_names_and_files_that_use_others(self):
        uses = self.uses("def test_a():\n    run('raw_smoke.py', folder / 'other.py', 'see imu_smoke.py')\n",
                         raw_smoke='def f():\n    from bench import deep\n', bench__deep="NAME = 'last.py'\n")
        self.check(uses, 'test_a', 'firmware/test/uart_comm/raw_smoke.py', 'host/test/raw_smoke.py', 'host/test/other.py',
                   'host/test/bench/deep.py', 'host/test/last.py', no=('host/test/imu_smoke.py',))

    def test_the_walk_stops_at_the_shared_harness(self):
        uses = self.uses('from bench import Device, preflight\nfrom bench.layout import x\ndef test_a():\n    Device(x)\n',
                         bench____init__='from .cli import Device\nfrom .layout import x\n', bench__cli='import hidden\n',
                         bench__layout='import hidden\n')
        self.check(uses, 'test_a', 'host/test/bench/layout.py', no=('host/test/hidden.py', 'host/test/bench/cli.py'))

    def test_a_name_that_the_source_does_not_give_counts_as_every_file(self):
        for text in ('importlib.import_module(name)', "f'{board}_smoke.py'", "board + '_smoke.py'", "'{}.py'.format(board)",
                     "import_module('.led', package)", "import_module('..led', 'bench')", "spec_from_file_location('x', ROOT / name)",
                     "run(command, shell=True)", "[sys.executable, '-m', module]"):
            with self.subTest(text):
                uses = self.uses(f'def test_a():\n    run({text})\ndef test_b():\n    pass\n')
                self.check(uses, 'test_a', 'host/test/whatever.py')
                self.check(uses, 'test_b', no=('host/test/whatever.py',))
        self.check(self.uses('import bench\ndef test_a():\n    bench.led.x()\n'), 'test_a', 'host/test/bench/led.py')

    def test_a_file_loaded_or_started_by_name(self):
        smoke = 'host/test/one_smoke.py'
        for text, path in (("import_module('one_smoke')", smoke), ("import_module('.led', 'bench')", 'host/test/bench/led.py'),
                           ("import_module('.led', package='bench')", 'host/test/bench/led.py'),
                           ("spec_from_file_location('x', ROOT / 'one_smoke.py')", smoke),
                           ("run([sys.executable, '-m', 'one_smoke'])", smoke),
                           ("run('python host/test/one_smoke.py --fast', shell=True)", smoke)):
            with self.subTest(text):
                self.check(self.uses(f'def test_a():\n    {text}\n'), 'test_a', path, no=('host/test/whatever.py',))


if __name__ == '__main__':
    unittest.main()
