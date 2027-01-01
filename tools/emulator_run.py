"""What the runners of an emulator share (tools/qemu_s3.py, tools/renode_h723.py): programs that never outlive the
run, ports, time limits, and the run of several tests at once with its report and the files of a failed one.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import contextlib
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

from pinned_download import DownloadError

STOP_LIMIT_S = 5            # until a program that was asked to end is killed
POLL_S = 0.1
SIGNALS = (signal.SIGINT, signal.SIGTERM) + ((signal.SIGHUP,) if hasattr(signal, 'SIGHUP') else ())


class Missing(Exception):
    """Something the tests need isn't there, or isn't usable."""


class Stopped(Exception):
    """The run was interrupted."""


class Failed(Exception):
    """The test failed; the message says why in one line."""


# --- Programs ------------------------------------------------------------------

def stop(process, limit_s=None):
    """End a program that `started` started, with every program that it started itself: those that outlive it too."""
    limit_s = STOP_LIMIT_S if limit_s is None else limit_s
    for number in (signal.SIGTERM, signal.SIGKILL):
        with contextlib.suppress(ProcessLookupError):   # the group is empty
            os.killpg(process.pid, number)
        with contextlib.suppress(subprocess.TimeoutExpired):
            process.wait(limit_s)


@contextlib.contextmanager
def started(argv, output, stop_limit_s=None, **options):
    """A program in a process group of its own, which is gone at the end whatever happens. Its messages go to `output`."""
    with open(output, 'wb') as stream:
        process = subprocess.Popen([str(word) for word in argv], **{'stdin': subprocess.DEVNULL, **options}, stdout=stream,
                                   stderr=subprocess.STDOUT, start_new_session=True)
        try:
            yield process
        finally:
            stop(process, stop_limit_s)


@contextlib.contextmanager
def reserved_port():
    """A port of 127.0.0.1 that no other program gets. The emulator can still listen on it: it sets SO_REUSEADDR too."""
    with socket.socket() as holder:
        holder.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        holder.bind(('127.0.0.1', 0))
        yield holder.getsockname()[1]


def last_line(path):
    lines = [line.strip() for line in path.read_text(encoding='utf-8', errors='replace').splitlines() if line.strip()]
    return lines[-1] if lines else 'no output'


# --- The run -------------------------------------------------------------------

class Runs:
    """The tests of one run. Each has a `name`, and its files are in a folder of that name below `out`."""

    def __init__(self, out):
        self.out = out
        self.stopping = threading.Event()

    def wait(self, process, limit_s):
        """The program's exit code, or None when it still runs at the limit."""
        deadline = time.monotonic() + limit_s
        while process.poll() is None:
            if self.stopping.is_set():
                raise Stopped
            if time.monotonic() >= deadline:
                return None
            time.sleep(POLL_S)
        return process.returncode

    def run_all(self, tests, jobs, run_test, title, shown):
        """Run every test, also after a failure. Returns the names of those that failed.

        `run_test(test)` raises Failed when it doesn't pass, `title(test)` begins its line, and the ends of the files
        named in `shown` follow the line of a failed one."""
        for test in tests:
            shutil.rmtree(self.out / test.name, ignore_errors=True)
            (self.out / test.name).mkdir(parents=True)

        def one(test):
            began = time.monotonic()
            try:
                run_test(test)
                reason = None
            except (Failed, OSError) as error:
                reason = str(error) or type(error).__name__
            return test, time.monotonic() - began, reason

        failed = []
        with ThreadPoolExecutor(jobs) as pool:
            try:
                for done in as_completed([pool.submit(one, test) for test in tests]):
                    test, seconds, reason = done.result()
                    self.report(title(test), seconds, reason, self.out / test.name, shown)
                    if reason:
                        failed.append(test.name)
                    else:
                        shutil.rmtree(self.out / test.name)
            except BaseException:       # Ctrl+C among them: the threads end their programs, then the pool ends
                self.stopping.set()
                pool.shutdown(wait=False, cancel_futures=True)
                raise
        return failed

    @staticmethod
    def report(title, seconds, reason, folder, shown):
        line = f'{"FAIL" if reason else "pass"}  {title} {seconds:6.1f} s'
        print(line + (f'  {reason}' if reason else ''), flush=True)
        if not reason:
            return
        for file in sorted(folder.iterdir()):
            if file.name in shown:
                tail = file.read_text(encoding='utf-8', errors='replace').splitlines()[-25:]
                print(*(f'      {text}' for text in tail), sep='\n', flush=True)
        print(f'      Kept in {folder}: {", ".join(file.name for file in sorted(folder.iterdir()))}', flush=True)


def exit_code(program, play):
    """What `play` returns, or the code and the message when something is missing or the run is interrupted."""
    try:
        return play()
    except (Missing, DownloadError) as error:
        print(f'{program}: {error}', file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print(f'{program}: interrupted', file=sys.stderr)
        return 130


def arguments(doc, names, jobs, out):
    """A parser with the options that every runner has."""
    parser = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cli', type=Path, help='drivelink-cli')
    parser.add_argument('--check', action='store_true', help='only check that this system can run the tests')
    parser.add_argument('--only', nargs='+', choices=names, metavar='TEST', help=f'run just these: {", ".join(names)}')
    parser.add_argument('--jobs', type=int, default=jobs, help=f'tests at the same time (default: {jobs})')
    parser.add_argument('--out', type=Path, default=out, help='where the files of a failed test stay')
    return parser


def summary(tests, failed, what='tests'):
    print(f'{len(tests) - len(failed)} of {len(tests)} {what} passed' + (f'; failed: {", ".join(failed)}' if failed else ''))


def interrupt(_number, _frame):
    for number in SIGNALS:      # a second one would cut off the end of the programs
        signal.signal(number, signal.SIG_IGN)
    raise KeyboardInterrupt


def end_on_signals():
    """From now on a signal ends the run like Ctrl+C, so that no emulator stays behind, whoever ends the run."""
    for number in SIGNALS:
        signal.signal(number, interrupt)
