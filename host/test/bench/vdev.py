"""Launch the production virtual device with isolated persistent state."""
from pathlib import Path
import queue
import os
import subprocess
import sys
import tempfile
import threading
import time

from .wait import wait_until


def _read_stdout(stream, lines):
    try:
        for line in stream:
            lines.put(line.strip())
    finally:
        lines.put(None)


class Vdev:
    def __init__(self, path, *extra, state=None):
        self.path = path
        self.extra = extra
        self.state = None if state is None else Path(state)
        self._temporary = None
        self._process = None
        self._endpoint = None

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
        """Publish a scenario instruction and wait for vdev to apply it."""
        replacement = path.with_suffix('.new')
        replacement.write_text(f'{sequence} {action}\n', encoding='ascii')

        def publish():
            try:
                replacement.replace(path)
                return True
            except PermissionError as error:
                # Windows can deny replacement while vdev has the file open.
                if getattr(error, 'winerror', None) not in (5, 32):
                    raise
                return False

        expected = f'SCENARIO {sequence} {action.split()[0]}'
        wait_until(publish, f'publishing {expected}', timeout=10)
        deadline = time.monotonic() + 10
        while (remaining := deadline - time.monotonic()) > 0:
            try:
                line = self.read_line(timeout=remaining)
            except queue.Empty:
                break
            if line == expected:
                return
            if line is None:
                break
        raise AssertionError(f'vdev did not acknowledge {expected}')

    def _start(self, *extra):
        self._lines = queue.Queue()
        self._stderr = tempfile.TemporaryFile()
        try:
            self._process = subprocess.Popen(
                self.argv(*extra), stdout=subprocess.PIPE, stderr=self._stderr,
                encoding='utf-8', errors='replace')
        except BaseException:
            self._stderr.close()
            raise
        self._reader = threading.Thread(target=_read_stdout,
                                        args=(self._process.stdout, self._lines), daemon=True)
        self._reader.start()
        try:
            line = self.read_line(timeout=15)
        except queue.Empty:
            line = None
        if line and line.startswith(('READY tcp://', 'READY serial://')) and line[6:].split('://', 1)[1]:
            self._endpoint = line[6:]
            return self.endpoint
        self.stop()
        raise AssertionError(('expected vdev READY', line, self._stderr_tail))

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
            self._reader.join(timeout=2)
            process.stdout.close()
            size = self._stderr.seek(0, 2)
            self._stderr.seek(max(0, size - 4000))
            self._stderr_tail = self._stderr.read().decode('utf-8', errors='replace')
            self._stderr.close()
            if self._stderr_tail and os.environ.get('DRIVELINK_VDEV_TEST_TRACE') == '1':
                print(self._stderr_tail, file=sys.stderr, end='')
            self._process = self._endpoint = None
        return process.returncode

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
            self.stop()
        finally:
            if self._temporary is not None:
                self._temporary.cleanup()
                self._temporary = self.state = None
