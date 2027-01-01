"""What the tests of the emulators' runners share (test_qemu_s3.py, test_renode_h723.py). No tests of its own."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import textwrap
import time
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pinned_download


class ScratchFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def script(self, name, text):
        path = self.root / name
        path.write_text(f'#!{sys.executable}\n{textwrap.dedent(text)}')
        path.chmod(0o755)
        return path


def help_text(runner):
    """The runner's --help, from a process of its own."""
    done = subprocess.run([sys.executable, runner.__file__, '--help'], capture_output=True, text=True, encoding='utf-8')
    if done.returncode:
        raise AssertionError(done.stderr)
    return done.stdout


class PinnedProgram:
    """Mixed into a ScratchFolder that names the `runner`, the path of the emulator in its `archive` and its `cache` folder."""
    runner = archive = cache = None

    def program(self, sha256=None):
        file = self.root / 'a.tar'
        with tarfile.open(file, 'w:xz') as tar:
            entry = tarfile.TarInfo(self.archive)
            entry.size = 4
            tar.addfile(entry, io.BytesIO(b'tool'))
        data = file.read_bytes()
        pins = self.root / self.runner.PINS.name
        pins.write_text(json.dumps({'version': 'v1', 'url': 'https://example.test/a.tar',
                                    'sha256': sha256 or hashlib.sha256(data).hexdigest()}))
        with mock.patch.object(self.runner, 'PINS', pins), contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.object(pinned_download, 'download',
                                  side_effect=lambda _url, target: target.write_bytes(data)) as download:
            return self.runner.program(self.root), download.call_count

    def test_it_is_downloaded_once_into_the_cache(self):
        path, downloads = self.program()
        self.assertEqual(path, self.root / '.cache/drivelink' / self.cache / 'v1' / self.archive)
        self.assertEqual((path.read_bytes(), downloads), (b'tool', 1))
        self.assertTrue(os.access(path, os.X_OK))
        self.assertEqual(self.program(), (path, 0))

    def test_another_hash_leaves_nothing_behind(self):
        with self.assertRaisesRegex(pinned_download.DownloadError, f'not the one in tools/{self.runner.PINS.name}'):
            self.program('0' * 64)
        self.assertEqual(list((self.root / '.cache/drivelink' / self.cache).iterdir()), [])


class EmulatorRuns:
    """Mixed into a ScratchFolder whose stand-in emulator writes its PID into the file `pids`."""

    @staticmethod
    def runs(pid):
        try:
            state = Path(f'/proc/{pid}/stat').read_text(encoding='utf-8').rpartition(')')[2].split()[0]
        except (FileNotFoundError, ProcessLookupError):
            return False
        return state != 'Z'     # ended, and not yet collected by the process that inherited it

    def assert_nothing_is_left(self, emulators):
        pids = [int(pid) for pid in self.pids.read_text().split()]
        self.assertEqual(len(pids), emulators)
        deadline = time.monotonic() + 10
        while (running := [pid for pid in pids if self.runs(pid)]) and time.monotonic() < deadline:
            time.sleep(.05)
        self.assertEqual(running, [])

    def assert_a_signal_ends_it(self, run, started, number, times=1):
        """`run` starts a whole run and creates the file `started`. The signal, sent `times` times, ends it with 130."""
        for path in (started, self.pids):
            path.unlink(missing_ok=True)
        child = os.fork()
        if not child:       # the run needs a main thread of its own to get the signal
            code = 99
            try:
                code, _ = run()
            finally:
                os._exit(code)
        deadline = time.monotonic() + 30
        while not started.exists() and time.monotonic() < deadline:
            time.sleep(.05)
        for _ in range(times):
            os.kill(child, number)
            time.sleep(.1)
        self.assertEqual(os.waitstatus_to_exitcode(os.waitpid(child, 0)[1]), 130)
        self.assert_nothing_is_left(1)
