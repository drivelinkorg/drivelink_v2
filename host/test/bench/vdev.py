"""Launch the production virtual device with isolated persistent state."""
from collections import deque
import ctypes
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import tempfile
import threading
import time

from .scenario import ScenarioRefused, publish


def _read_stdout(stream, lines):
    try:
        for line in stream:
            lines.put(line.strip())
    finally:
        lines.put(None)


def _read_stderr(stream, tail):
    for line in stream:
        tail.append(line)


class Vdev:
    def __init__(self, path, *extra, state=None):
        self.path = path
        self.extra = extra
        self.state = None if state is None else Path(state)
        self._temporary = None
        self._process = None
        self._endpoint = None
        self._stderr_lines = deque(maxlen=40)

    @property
    def stderr_tail(self):
        """The last stderr lines, also while vdev runs."""
        return ''.join(self._stderr_lines.copy())

    @property
    def endpoint(self):
        assert self._endpoint is not None, 'vdev is not running'
        return self._endpoint

    def argv(self, *extra):
        return [str(self.path), '--port', '0', '--state', str(self.state), *map(str, extra)]

    def read_line(self, timeout):
        """Read a vdev output line (used by the link scenario tests)."""
        return self._lines.get(timeout=timeout)

    def scenario(self, path, sequence, action):
        """Publish a scenario instruction and wait for vdev to apply it. Fails at once if vdev refuses it."""
        expected = f'SCENARIO {sequence} {action.split()[0]}'
        publish(path, sequence, action)
        deadline = time.monotonic() + 10
        while (remaining := deadline - time.monotonic()) > 0:
            try:
                line = self.read_line(timeout=remaining)
            except queue.Empty:
                break
            if line == expected:
                return
            if line is not None and line.startswith(f'REFUSED {sequence} '):
                raise ScenarioRefused(action, line)
            if line is None:
                break
        raise AssertionError(f'vdev did not acknowledge {expected}')

    def _start(self, *extra):
        self._lines = queue.Queue()
        self._stderr_lines = deque(maxlen=40)
        self._process = subprocess.Popen(
            self.argv(*extra), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            encoding='utf-8', errors='replace')
        self._readers = [
            threading.Thread(target=_read_stdout, args=(self._process.stdout, self._lines), daemon=True),
            threading.Thread(target=_read_stderr, args=(self._process.stderr, self._stderr_lines), daemon=True)]
        for reader in self._readers:
            reader.start()
        try:
            line = self.read_line(timeout=15)
        except queue.Empty:
            line = None
        if line and line.startswith(('READY tcp://', 'READY serial://')) and line[6:].split('://', 1)[1]:
            self._endpoint = line[6:]
            return self.endpoint
        self.stop()
        raise AssertionError(('expected vdev READY', line, self.stderr_tail))

    def stop(self, *, graceful=False):
        if self._process is None:
            return None
        process = self._process
        if process.poll() is None:
            if graceful:
                process.terminate()
            else:
                process.kill()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=10)
            raise
        finally:
            for reader in self._readers:
                reader.join(timeout=2)
            process.stdout.close()
            process.stderr.close()
            if self._stderr_lines and os.environ.get('DRIVELINK_VDEV_TEST_TRACE') == '1':
                print(self.stderr_tail, file=sys.stderr, end='')
            self._process = self._endpoint = None
        return process.returncode

    def pause(self, seconds):
        """Halt the whole process for a while, as a busy PC can."""
        process = self._process
        if sys.platform == 'win32':
            ntdll = ctypes.WinDLL('ntdll')
            handle = ctypes.c_void_p(int(process._handle))
            halt, resume = (lambda: ntdll.NtSuspendProcess(handle)), (lambda: ntdll.NtResumeProcess(handle))
        else:
            halt, resume = (lambda: os.kill(process.pid, signal.SIGSTOP)), (lambda: os.kill(process.pid, signal.SIGCONT))
        assert not halt(), 'cannot halt vdev'
        try:
            time.sleep(seconds)
        finally:
            assert not resume(), 'cannot resume vdev'

    def wait_exit(self, timeout=10):
        """Wait until vdev ends by itself. Returns its exit code; stop() or restart() still follows."""
        code = self._process.wait(timeout=timeout)
        for reader in self._readers:
            reader.join(timeout=2)
        return code

    def restart(self, *extra):
        """Replace the process and its launch flags, reusing its state directory."""
        assert self.state is not None, 'enter the vdev context before restarting'
        self.stop()
        return self._start(*extra)

    def __enter__(self):
        if self.state is None:
            self._temporary = tempfile.TemporaryDirectory(prefix='drivelink-vdev-')
            self.state = Path(self._temporary.name)
        try:
            self._start(*self.extra)
        except BaseException:
            self.__exit__()
            raise
        return self

    def __exit__(self, *_):
        try:
            self.stop(graceful=True)  # the leak checker of a sanitizer build runs at a normal exit
        finally:
            if self._temporary is not None:
                self._temporary.cleanup()
                self._temporary = self.state = None
