"""Cross-platform bench lock with stale-PID recovery."""
from __future__ import annotations

from contextlib import contextmanager
import ctypes
from dataclasses import asdict, dataclass
import datetime
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time
import uuid

from .evidence import write_json

DEFAULT_LOCK_PATH = Path('build/hil/bench.lock')
LOCK_ENV = 'DRIVELINK_BENCH_LOCK'
OWNER_ENV = 'DRIVELINK_HIL_OWNER'
FIXTURE_LOCK_ENV = 'DRIVELINK_FIXTURE_LOCK'
FIXTURE_OWNER_ENV = 'DRIVELINK_FIXTURE_OWNER'
ROOT = Path(__file__).resolve().parents[3]
TOOLS = str(ROOT / 'tools')
# Keep the tools directory off the permanent search path. Its hil.py would
# shadow the pytest harness's hil namespace package.
ADD_TOOLS = TOOLS not in sys.path
if ADD_TOOLS:
    sys.path.append(TOOLS)
try:
    from validation import workspace
finally:
    if ADD_TOOLS:
        sys.path.remove(TOOLS)


def _primary_worktree_root() -> Path:
    tree = subprocess.run(['git', '-C', str(ROOT), 'worktree', 'list', '--porcelain', '-z'],
                          capture_output=True, check=True, timeout=10).stdout
    first = tree.split(b'\0', 1)[0].decode('utf-8')
    if not first.startswith('worktree '):
        raise ValueError('cannot resolve the primary Git worktree')
    return Path(first.removeprefix('worktree '))


def resource_lock_path(resource: str = 'bench', override=None) -> Path:
    """Resolve the shared lock path for `bench`, `fixture`, or a named board (`bench-<name>.lock`)."""
    name = resource.strip().lower()
    if name == 'aux' or not re.fullmatch(r'[a-z0-9]+(?:-[a-z0-9]+)*', name):
        raise ValueError(f'invalid lock resource name: {resource!r}')
    if name == 'bench':
        env_var = LOCK_ENV
        rel = DEFAULT_LOCK_PATH
    elif name == 'fixture':
        env_var = FIXTURE_LOCK_ENV
        rel = Path('build/hil/fixture.lock')
    else:
        env_var = f'DRIVELINK_{name.upper().replace("-", "_")}_BENCH_LOCK'
        rel = Path(f'build/hil/bench-{name}.lock')

    configured = override or os.environ.get(env_var)
    if configured:
        path = Path(configured)
        if not path.is_absolute():
            raise ValueError(f'{env_var} / --lock-path requires an absolute path')
        return path.resolve()
    key = {'bench': 'bench.lock', 'h723': 'bench.h723_lock', 'fixture': 'bench.fixture_lock'}.get(name)
    if key:
        found = workspace.resolve(key)
        if found.problem:
            raise ValueError(workspace.fix(found))
        if found.ok:
            return found.path.resolve()
    if name not in ('bench', 'fixture'):
        return bench_lock_path().with_name(rel.name)
    return _primary_worktree_root() / rel


def bench_lock_path(override=None):
    return resource_lock_path('bench', override)


_BOARD_LOCK_NAMES = {'esp32s3': 'bench.lock', 'h723': 'bench-h723.lock', 'f411': 'bench-f411.lock'}


def board_lock_path(kind, override=None):
    """Resolve a board's lock, refusing an override that names another board's lock file."""
    path = resource_lock_path({'esp32s3': 'bench', 'h723': 'h723', 'f411': 'f411'}[kind], override)
    foreign = {name for other, name in _BOARD_LOCK_NAMES.items() if other != kind} | {'fixture.lock'}
    if path.name.casefold() in foreign:
        raise ValueError(f'{kind} lock path {path} names another bench resource; '
                         f'use {_BOARD_LOCK_NAMES[kind]} or its configured override')
    return path


def fixture_lock_path(override=None):
    return resource_lock_path('fixture', override)


def recovery_path(path, kind='esp32s3'):
    return path.with_name({'esp32s3': 'bench-recovery.json', 'h723': 'bench-h723-recovery.json',
                           'f411': 'bench-f411-recovery.json'}[kind])


def require_recovered(path, kind='esp32s3'):
    record = recovery_path(path, kind)
    if record.exists():
        raise RuntimeError(f'unresolved bench recovery: {record}; follow the recovery instructions in it')

_PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
_STILL_ACTIVE = 259
_ERROR_ACCESS_DENIED = 5
_ERROR_INVALID_PARAMETER = 87


@dataclass(frozen=True)
class LockInfo:
    pid: int
    host: str
    command: str
    started: str
    token: str = ''
    platform: str = ''

    def to_dict(self) -> dict:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: dict) -> LockInfo:
        pid = data.get('pid')
        host = data.get('host')
        command = data.get('command')
        started = data.get('started')
        if (
            isinstance(pid, bool)
            or not isinstance(pid, int)
            or not isinstance(host, str)
            or not isinstance(command, str)
            or not isinstance(started, str)
        ):
            raise ValueError('malformed bench lock owner fields')
        token, platform = data.get('token', ''), data.get('platform', '')
        if not isinstance(token, str) or not isinstance(platform, str):
            raise ValueError('malformed bench lock token or platform')
        return cls(pid, host, command, started, token, platform)


class BenchLockError(RuntimeError):
    """Raised when the bench lock is held by another active process or host."""

    def __init__(self, path: Path, owner: LockInfo | None, message: str):
        self.path = path
        self.owner = owner
        super().__init__(message)


def _pid_alive(pid: int) -> bool:
    """Return True if a local OS process with `pid` appears to be running."""
    if pid <= 0:
        return False
    if os.name == 'nt':
        kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel32.OpenProcess.restype = ctypes.c_void_p
        kernel32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
        kernel32.GetExitCodeProcess.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
        kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel32.OpenProcess(_PROCESS_QUERY_LIMITED_INFORMATION, 0, pid)
        if not handle:
            err = ctypes.get_last_error()
            if err == _ERROR_ACCESS_DENIED:
                return True
            if err == _ERROR_INVALID_PARAMETER:
                return False
            return True
        try:
            code = ctypes.c_uint32(0)
            if not kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
                return True
            return code.value == _STILL_ACTIVE
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    return True


def read_lock(path: Path | str = DEFAULT_LOCK_PATH) -> LockInfo | None:
    """Read the lock file if present, returning None if absent."""
    lock_path = Path(path)
    try:
        raw = lock_path.read_text(encoding='utf-8')
    except FileNotFoundError:
        return None
    try:
        data = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise ValueError(f'corrupt bench lock {lock_path}: {exc}') from exc
    if not isinstance(data, dict):
        raise ValueError(f'corrupt bench lock {lock_path}: expected JSON object')
    return LockInfo.from_dict(data)


@contextmanager
def guard(path):
    """Serialize owner-record changes, including stale takeover and manual unlock."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.with_suffix('.guard').open('a+b') as stream:
        if os.name == 'nt':
            import msvcrt

            deadline = time.monotonic() + 5
            while True:
                stream.seek(0)
                try:
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(.05)
        else:
            import fcntl

            fcntl.flock(stream, fcntl.LOCK_EX)
        yield


def _delegated_owner(path, owner_env: str, label: str = 'bench'):
    owner = read_lock(path)
    if (not owner or not owner.token or owner.token != os.environ.get(owner_env)
            or owner.host != socket.gethostname() or owner.platform != sys.platform
            or not _pid_alive(owner.pid)):
        raise BenchLockError(path, owner, f'requires the live {label} lock owned by the parent runner')
    return owner


def delegated_owner(path):
    """Return the live runner that handed this process its private lock token.

    The token reaches only the runner's child processes. The owner PID is not
    compared with the parent PID: a Windows venv `python.exe` is a launcher
    that starts the real interpreter as its own child.
    """
    return _delegated_owner(path, OWNER_ENV, 'bench')


def delegated_fixture_owner(path):
    """Return the live runner that handed this process its private fixture lock token."""
    return _delegated_owner(path, FIXTURE_OWNER_ENV, 'fixture')


def _require_resource_access(path: Path, owner_env: str, *, recovery_kind=None):
    owner = read_lock(path)
    if owner is not None:
        if (owner.token and owner.token == os.environ.get(owner_env) and
                owner.host == socket.gethostname() and owner.platform == sys.platform and _pid_alive(owner.pid)):
            return owner
        mine = (owner.pid == os.getpid() and owner.host == socket.gethostname()
                and owner.platform in ('', sys.platform))
        if mine:
            return owner
        if not BenchLock(path)._stale(owner):
            raise BenchLock(path)._busy(owner)
    if recovery_kind:
        require_recovered(path, recovery_kind)
    return None


def require_bench_access(path=None):
    """Refuse bench I/O while another process owns the bench or a recovery is pending.

    Allowed: no owner, a stale owner without a pending recovery, this process
    (direct pytest), or a holder of the owner's token (runner children and
    `wsl_serial.py run`). Nothing is acquired.
    """
    return require_board_access('esp32s3', path)


def require_board_access(kind, path=None):
    return _require_resource_access(board_lock_path(kind, path), OWNER_ENV, recovery_kind=kind)


def require_fixture_access(path=None):
    """Refuse fixture I/O while another process owns the fixture lock."""
    return _require_resource_access(fixture_lock_path(path), FIXTURE_OWNER_ENV)


def require_fixture_reset_locks(kind='esp32s3'):
    """Require live ownership of the reset target's board lock and the fixture lock for a reset command."""
    checks = ((board_lock_path(kind), lambda path: require_board_access(kind, path)),
              (fixture_lock_path(), require_fixture_access))
    for path, access in checks:
        if access(path) is None:
            raise BenchLockError(path, None, 'fixture reset requires the target and fixture locks')


class BenchLock:
    """Exclusive bench lock with a durable owner record. The locks of one run may share their `token`, so that its
    children need only one."""

    def __init__(self, path=None, *, command=None, pid_alive=None, token=None):
        self.path = Path(path) if path is not None else bench_lock_path()
        self._command = command or ' '.join(sys.argv)
        self._pid_alive = pid_alive or _pid_alive
        self._host = socket.gethostname()
        self._token = token
        self.info = None
        self.stale_takeover = None

    def _stale(self, owner):
        return (owner.host == self._host and owner.pid > 0
                and owner.platform in ('', sys.platform) and not self._pid_alive(owner.pid))

    def _busy(self, owner):
        return BenchLockError(
            self.path, owner,
            f'bench lock {self.path} held by pid {owner.pid} on {owner.host} '
            f'({owner.command}, started {owner.started})',
        )

    def clear_stale(self):
        with guard(self.path):
            owner = read_lock(self.path)
            if owner is not None:
                if not self._stale(owner):
                    raise self._busy(owner)
                self.path.unlink()
            return owner

    def acquire(self):
        info = LockInfo(os.getpid(), self._host, self._command,
                        datetime.datetime.now(datetime.timezone.utc).isoformat(),
                        self._token or uuid.uuid4().hex, sys.platform)
        with guard(self.path):
            try:
                owner = read_lock(self.path)
            except ValueError as exc:
                raise BenchLockError(self.path, None, str(exc)) from exc
            if owner is not None:
                if not self._stale(owner):
                    raise self._busy(owner)
                self.stale_takeover = {'reason': 'stale_pid', 'previous': owner.to_dict()}
                write_json(self.path, info.to_dict())
            else:
                try:
                    with self.path.open('x', encoding='utf-8') as stream:
                        json.dump(info.to_dict(), stream)
                        stream.flush()
                        os.fsync(stream.fileno())
                except FileExistsError as exc:
                    raise BenchLockError(self.path, None, 'bench lock was acquired concurrently') from exc
            self.info = info
        return info

    def release(self):
        if self.info is not None:
            with guard(self.path):
                if read_lock(self.path) == self.info:
                    self.path.unlink()
            self.info = None

    def __enter__(self):
        self.acquire()
        return self

    def __exit__(self, *_exc):
        self.release()


@contextmanager
def main_board_lock(kind, *, allow_pending_recovery=False):
    """Hold a main board's own lock; refuse while its runner recovery is pending, unless allowed."""
    with BenchLock(board_lock_path(kind)) as lock:
        if not allow_pending_recovery:
            require_recovered(lock.path, kind)
        yield lock
