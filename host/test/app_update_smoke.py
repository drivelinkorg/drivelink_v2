"""Updates of the installed app on Windows: real installations with drivelink.iss.

    python host/test/app_update_smoke.py --probe <update_probe.exe> --stand-in <app_stand_in.exe>

Builds small setups whose programs are stand-ins, and installs, updates, interrupts and goes back with them. Every
test has an AppId, a title and a folder of its own, so the user's DriveLink isn't touched, and the tests run at the
same time. Nothing leaves this PC.
"""
import argparse
import concurrent.futures
import contextlib
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from app_installation import QUIET, Installation, link, wait_for
import package_win

ARGS = None
COMMIT = 40 * '5'
OLD, NEW, NEXT = (f'0.3.3-main.{n}+g{COMMIT[:7]}' for n in (1, 2, 3))
PROGRAMS = ('drivelink-gui.exe', 'drivelink-cli.exe', 'drivelink-vdev.exe')
MUST_BE_COMPLETE = bool(os.environ.get('CI'))  # a runner is an administrator, and nothing may be skipped there
SYNCHRONIZE = 0x100000
KERNEL = ctypes.WinDLL('kernel32', use_last_error=True)
KERNEL.CreateMutexW.restype = KERNEL.OpenMutexW.restype = ctypes.c_void_p
KERNEL.CloseHandle.argtypes = [ctypes.c_void_p]
STOPPED = 7  # Inno's exit code when PrepareToInstall refuses


class SmallInstallation(Installation):
    """One with an AppId of its own, whose programs are stand-ins."""

    def __init__(self, folder):
        self.guid = str(uuid.uuid4()).upper()
        super().__init__(folder, ARGS.probe, f'DriveLink Test {self.guid[:8]}')
        self.trace = self.folder / 'trace.txt'
        self.env['DRIVELINK_TEST_TRACE'] = str(self.trace)

    def setup(self, version, extra=(), *, pause_after_test_file=False):
        """Build the setup of a version that has these files besides the programs."""
        stage = self.folder / f'stage-{version}'
        stage.mkdir()
        for name in PROGRAMS:
            shutil.copy2(ARGS.stand_in, stage / name)
        (stage / 'version.txt').write_text(version)
        for name in extra:
            (stage / name).parent.mkdir(parents=True, exist_ok=True)
            (stage / name).write_text(f'{version} {name}')
        package_win.write_file_list(stage)
        iscc = package_win.find_iscc()
        if not iscc:
            raise AssertionError(f'Inno Setup 6 is missing: {package_win.INSTALL_HINT}')
        defines = ['/DPauseAfterTestFile'] if pause_after_test_file else []
        subprocess.run([iscc, f'/DAppVersion={version}', f'/DStageDir={stage}', f'/DRepoRoot={ROOT}', f'/DAppGuid={self.guid}',
                        f'/DAppTitle={self.title}', *defines, f'/O{self.folder}', '/Q', package_win.SCRIPT], check=True, timeout=120)
        return self.folder / package_win.output_name(version)

    def update(self, setup, version, **options):
        return super().update(setup, version, COMMIT, **options)

    def all(self):
        return self.files(), self.kept(), self.copy()

    def install_old(self):
        """(the setup of the new version, what is there now)"""
        old, new = self.setup(OLD, ['old.txt']), self.setup(NEW)
        self.run(old)
        return new, self.all()

    def version(self):
        return (self.app / 'version.txt').read_text()

    def started(self):
        return self.trace.read_text().splitlines() if self.trace.exists() else []


@contextlib.contextmanager
def program(*command, **options):
    """A program that says it is ready and runs until its input ends."""
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, **options)
    try:
        assert process.stdout.readline(), 'it did not start'
        yield process
    finally:
        process.communicate('\n', timeout=30)


@contextlib.contextmanager
def mutex(name):
    handle = KERNEL.CreateMutexW(None, False, name)
    assert handle, ctypes.WinError(ctypes.get_last_error())
    try:
        yield
    finally:
        KERNEL.CloseHandle(handle)


def mutex_exists(name):
    handle = KERNEL.OpenMutexW(SYNCHRONIZE, False, name)
    if handle:
        KERNEL.CloseHandle(handle)
    return bool(handle)


def holds(path, text):
    """False also while the setup is just replacing the file."""
    try:
        return text in path.read_text()
    except OSError:
        return False


class SmallSetupTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='drivelink-setup-', ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.at = SmallInstallation(folder.name)
        self.addCleanup(self.at.uninstall)

    def test_an_update_and_the_way_back(self):
        at = self.at
        old = at.setup(OLD, ['both.txt', 'old/only.txt', 'old/deep/er.txt'])
        new = at.setup(NEW, ['both.txt', 'new/only.txt'])
        at.run(old)
        self.assertEqual(at.copy(), {'version': OLD, 'previous': '', 'left': '', 'all_users': False})
        self.assertFalse(at.go_back_link().exists())
        (at.app / 'old/mine.txt').write_text('the user made this')
        before = at.files()

        self.assertEqual(at.update(new, NEW), {'offer': NEW, 'older': False})
        wait_for('the new version starts', at.started)
        self.assertEqual(at.started(), [NEW])
        self.assertEqual(at.version(), NEW)
        self.assertEqual(at.files(), before - {'old/only.txt', 'old/deep/er.txt'} | {'new/only.txt'})
        self.assertFalse((at.app / 'old/deep').exists())
        self.assertEqual(at.copy(), {'version': NEW, 'previous': OLD, 'left': '', 'all_users': False})
        self.assertEqual(at.kept(), [f'DriveLink-{OLD}-setup.exe', f'DriveLink-{NEW}-setup.exe'])
        self.assertEqual(at.probe('app-result', at.state, NEW), {'from': OLD, 'to': NEW, 'done': True})
        self.assertEqual(at.probe('app-result', at.state, NEW), {'to': None})
        self.assertEqual(at.update(new, NEW, sequence=2), {'offer': None})

        target, arguments = link(at.go_back_link())
        self.assertTrue(Path(target).samefile(at.app / f'setup/DriveLink-{OLD}-setup.exe'), target)
        self.assertEqual(arguments, '/CURRENTUSER /SILENT /NORESTART /GOBACK=1 /STARTAPP=1')

        self.assertEqual(at.probe('app-back', at.app, at.state, start=1), {'started': True})
        wait_for('the old version starts', lambda: len(at.started()) == 2)
        self.assertEqual(at.started()[1], OLD)
        self.assertEqual(at.files(), before | {'old/mine.txt'})
        self.assertEqual(at.copy(), {'version': OLD, 'previous': '', 'left': NEW, 'all_users': False})
        self.assertEqual(at.kept(), [f'DriveLink-{OLD}-setup.exe'])
        self.assertFalse(at.go_back_link().exists())
        self.assertEqual(at.probe('app-back', at.app, at.state)['error'], 'setup')

        at.run(new)  # by hand, as from the website
        self.assertEqual(at.copy(), {'version': NEW, 'previous': OLD, 'left': '', 'all_users': False})
        self.assertEqual(len(at.started()), 2)
        at.uninstall()
        wait_for('everything but the file of the user is gone', lambda: at.files() == {'old/mine.txt'})
        self.assertFalse((at.app / 'setup').exists())
        self.assertFalse(at.group().exists())

    def test_nothing_changes_while_drivelink_runs(self):
        at, new, before = self.at, *self.at.install_old()
        with program(at.app / 'drivelink-cli.exe', '--stay', env=at.env):
            self.assertIn('drivelink-cli.exe is running', at.run(new, code=STOPPED))
            at.uninstall(code=1)
            self.assertEqual(at.all(), before)
        # The mark of an open window is the same for every DriveLink on this PC, so the other tests must not meet it.
        with WINDOW.held(), program(ARGS.probe, 'app-window'):
            self.assertIn('DriveLink is open', at.run(new, code=STOPPED))
            at.uninstall(code=1)
        self.assertEqual(at.all(), before)
        at.run(new, '/HANDOFF=nobody', code=1)  # the app that started it is gone
        self.assertEqual(at.all(), before)
        self.assertEqual(at.version(), OLD)

    def test_a_failure_before_the_first_file_changes_nothing(self):
        at, new, before = self.at, *self.at.install_old()
        blocked = at.app / f'setup/DriveLink-{NEW}-setup.exe.part'
        blocked.mkdir()  # as a full disk: the setup can't keep itself
        handoff = f'test-{uuid.uuid4()}'
        with mutex(f'DriveLink.Handoff.{handoff}'):  # this test is the app that hands over
            process = subprocess.Popen([new, *QUIET, at.scope, f'/DIR={at.app}', f'/HANDOFF={handoff}', '/STARTAPP=1'], env=at.env)
            wait_for('the setup runs', lambda: mutex_exists(f'DriveLink.Setup.{handoff}'))
            with self.assertRaises(PermissionError):  # it holds its own file
                new.rename(new.with_suffix('.other'))
        self.assertNotEqual(process.wait(60), 0)
        blocked.rmdir()
        wait_for('the version in place is opened again', at.started)
        self.assertEqual(at.started(), [OLD])
        self.assertEqual(at.all(), before)
        self.assertNotIn('changing=1', (at.app / 'setup/kept.ini').read_text())

    def test_an_interrupted_update_has_a_way_back(self):
        at = self.at
        # Installed by a short name (PROGRA~1): the kept setup then runs from a path that isn't spelled as {app}.
        long = at.folder / 'a folder with a long name'
        long.mkdir()
        short = ctypes.create_unicode_buffer(1024)
        ctypes.windll.kernel32.GetShortPathNameW(str(long), short, len(short))
        at.app = Path(short.value) / 'app'
        old = at.setup(OLD, ['old.txt', 'changed.txt', 'pending.txt'])
        new = at.setup(NEW, ['new.txt', 'changed.txt', 'pending.txt'], pause_after_test_file=True)
        at.run(old)
        before = at.files()
        with mutex(f'DriveLink.TestInterrupt.{at.guid}'):
            process = subprocess.Popen([new, *QUIET, at.scope, f'/DIR={at.app}'], env=at.env)
            self.addCleanup(process.wait, 60)
            wait_for('Setup replaces changed.txt', lambda: holds(at.app / 'changed.txt', NEW), seconds=30)
            stopped = subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)],
                                     capture_output=True, text=True, timeout=15)
            self.assertEqual(stopped.returncode, 0, stopped.stdout + stopped.stderr)
            self.assertNotEqual(process.wait(10), 0)
        self.assertIn(NEW, (at.app / 'changed.txt').read_text())
        self.assertIn(OLD, (at.app / 'pending.txt').read_text())
        self.assertIn('changing=1', (at.app / 'setup/kept.ini').read_text())
        self.assertEqual(at.copy()['previous'], OLD)
        target, arguments = link(at.go_back_link())
        at.run(Path(target), *arguments.split(), '/SUPPRESSMSGBOXES', quiet=[])
        self.assertEqual(at.files(), before)
        for name in ('changed.txt', 'old.txt', 'pending.txt'):
            self.assertTrue((at.app / name).read_text().startswith(OLD), name)
        self.assertEqual(at.copy(), {'version': OLD, 'previous': '', 'left': NEW, 'all_users': False})
        wait_for('it starts', at.started)
        self.assertEqual(at.started(), [OLD])

    def test_a_third_version_replaces_the_first(self):
        at = self.at
        for version in (OLD, NEW, NEW, NEXT):
            path = at.folder / package_win.output_name(version)
            at.run(path if path.exists() else at.setup(version))
        self.assertEqual(at.copy(), {'version': NEXT, 'previous': NEW, 'left': '', 'all_users': False})
        self.assertEqual(at.kept(), [f'DriveLink-{NEW}-setup.exe', f'DriveLink-{NEXT}-setup.exe'])

    @unittest.skipUnless(MUST_BE_COMPLETE or ctypes.windll.shell32.IsUserAnAdmin(), 'an all-users installation needs an administrator')
    def test_an_installation_for_all_users(self):
        at = self.at
        at.scope = '/ALLUSERS'
        old, new = at.setup(OLD), at.setup(NEW)
        at.run(old)
        self.assertTrue(at.copy()['all_users'])
        self.assertEqual(at.update(new, NEW)['offer'], NEW)
        wait_for('the new version starts', at.started)
        self.assertEqual(at.copy(), {'version': NEW, 'previous': OLD, 'left': '', 'all_users': True})
        self.assertIn('/ALLUSERS', link(at.go_back_link())[1])
        at.probe('app-back', at.app, at.state, start=1)
        wait_for('the old version starts', lambda: len(at.started()) == 2)
        self.assertEqual(at.version(), OLD)


class WindowLock:
    """Installations run at the same time, unless one test shows an open window: that would stop them all."""

    def __init__(self):
        self.change, self.installing = threading.Condition(), 0

    @contextlib.contextmanager
    def installation(self):
        with self.change:
            self.installing += 1
        try:
            yield
        finally:
            with self.change:
                self.installing -= 1
                self.change.notify_all()

    @contextlib.contextmanager
    def held(self):
        """Waits until this test is the only one left."""
        with self.change:
            self.change.wait_for(lambda: self.installing <= 1, 120)
            yield


WINDOW = WindowLock()


def run_test(test):
    result = unittest.TestResult()
    started = time.monotonic()
    with WINDOW.installation():
        test.run(result)
    return test, result, time.monotonic() - started


def main():
    global ARGS
    sys.stdout.reconfigure(errors='backslashreplace')  # a setup's log in a console without UTF-8
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--probe', required=True, type=Path)
    parser.add_argument('--stand-in', required=True, type=Path)
    parser.add_argument('-k', default='', help='only tests with this in their name')
    ARGS = parser.parse_args()
    tests = [test for test in unittest.defaultTestLoader.loadTestsFromTestCase(SmallSetupTest) if ARGS.k in test.id()]
    failed = False
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for done in concurrent.futures.as_completed([pool.submit(run_test, test) for test in tests]):
            test, result, seconds = done.result()
            problems = [text for _, text in result.failures + result.errors]
            failed = failed or bool(problems) or not result.testsRun
            print(f'{"FAIL" if problems else "SKIP" if result.skipped else "PASS"} {test._testMethodName} ({seconds:.1f} s)',
                  *problems, sep='\n', flush=True)
    return 1 if failed or not tests else 0


if __name__ == '__main__':
    sys.exit(main())
