"""Run a child process: follow the events it writes, pass it answers and a stop, and end it for sure.

Standard library only. The child's side is `host/test/bench/runner.py`.
"""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import json
import os
from pathlib import Path
import signal
import subprocess
from time import monotonic

GRACE_S = 30  # for a child that was told to stop: its fixtures restore the layout
INTERRUPT_GRACE_S = 20  # for a child without a link, after Ctrl+C or a timeout
POLL_S = .1


@dataclass(frozen=True)
class Link:
    """What connects the runner with its child."""
    path: Path  # the child appends its events here, one JSON object for each line
    handle: Callable  # (event, alive) -> a message for the child, or None. `alive()` is false once the child is gone
    stopped: Callable  # () -> whether the run was asked to stop
    grace: float = GRACE_S  # seconds from a stop until the child is killed


class Follower:
    """The events of a file that is still being written."""

    def __init__(self, path):
        self.path, self.offset = Path(path), 0

    def read(self):
        """The complete lines since the last call. A line that the child's death cut short is left out."""
        try:
            with self.path.open('rb') as stream:
                stream.seek(self.offset)
                data = stream.read()
        except FileNotFoundError:
            return []
        lines = data[:data.rfind(b'\n') + 1]
        self.offset += len(lines)
        return [json.loads(line) for line in lines.splitlines()]


def send(process, message):
    try:
        process.stdin.write(json.dumps(message).encode() + b'\n')
        process.stdin.flush()
    except (OSError, ValueError):
        pass  # it has ended, or was told to


def tell_to_stop(process):
    send(process, {'stop': True})
    try:
        process.stdin.close()
    except OSError:
        pass


def kill_tree(process, stream):
    """End the child and the programs it started."""
    if process.poll() is not None:
        return
    if os.name == 'nt':
        subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)], stdout=stream, stderr=subprocess.STDOUT,
                       timeout=15)
    else:
        os.killpg(process.pid, signal.SIGKILL)
    process.wait(10)


def _end(process, link, stream):
    """End a child after Ctrl+C, a timeout or an error here. A second Ctrl+C kills it at once."""
    try:
        if link is not None:
            tell_to_stop(process)
        elif os.name != 'nt' and process.poll() is None:
            os.killpg(process.pid, signal.SIGINT)
        process.wait(INTERRUPT_GRACE_S if link is None else link.grace)
    except (subprocess.TimeoutExpired, KeyboardInterrupt):
        kill_tree(process, stream)


def _follow(process, link, timeout, stream):
    follower, deadline, told = Follower(link.path), monotonic() + timeout, None
    while True:
        code = process.poll()  # before the read, so that the last events aren't missed
        for event in follower.read():
            began = monotonic()
            reply = link.handle(event, lambda: process.poll() is None)
            deadline += monotonic() - began  # the time that a person took to answer
            if reply is not None:
                send(process, reply)
        if code is not None:
            return code
        if told is None and link.stopped():
            told = monotonic()
            tell_to_stop(process)
        if told is not None and monotonic() - told > link.grace:
            kill_tree(process, stream)
        elif told is None and monotonic() > deadline:
            raise subprocess.TimeoutExpired(process.args, timeout)
        try:
            process.wait(POLL_S)
        except subprocess.TimeoutExpired:
            pass


def run(argv, logfile, *, cwd, timeout, env=None, link=None):
    """Run a child with its output in `logfile` and return its exit code.

    With a `link` its events are handled as they come, and a stop reaches it. A child that is still there
    `link.grace` after that is killed with everything it started. Nothing leaves this function while the child runs.
    """
    with Path(logfile).open('w', encoding='utf-8') as stream:
        stream.write(subprocess.list2cmdline(argv) + '\n')
        stream.flush()
        process = subprocess.Popen(argv, cwd=cwd, stdin=None if link is None else subprocess.PIPE, stdout=stream,
                                   stderr=subprocess.STDOUT, env=env, start_new_session=os.name != 'nt')
        try:
            return process.wait(timeout) if link is None else _follow(process, link, timeout, stream)
        except BaseException:
            _end(process, link, stream)
            raise
        finally:
            if process.stdin is not None:
                try:
                    process.stdin.close()
                except OSError:
                    pass
