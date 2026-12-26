"""Build slots shared by every validate.py run on this PC.

Each worktree's validate.py runs up to --max-builds build steps, each with
--jobs compilers. Several agent sessions at once oversubscribe the CPU and
memory, and every build slows down. A build step therefore also holds one of
DRIVELINK_BUILD_SLOTS machine-wide slots (default config.DEFAULT_MAX_BUILDS;
0 turns them off; off in CI, where a runner is one job). A slot is an OS lock
on a file in the slot folder, so a run that dies frees its slot.
"""
import contextlib
import os
from pathlib import Path
import time

from . import config

VARIABLE = 'DRIVELINK_BUILD_SLOTS'


def slot_count(env=None):
    """How many build steps may run at once on this PC (0: no limit)."""
    src = os.environ if env is None else env
    value = (src.get(VARIABLE) or '').strip()
    if not value:
        return 0 if config.CI else config.DEFAULT_MAX_BUILDS
    try:
        count = int(value)
    except ValueError:
        raise config.Unavailable(f'{VARIABLE} must be a whole number, not {value!r}') from None
    if count < 0:
        raise config.Unavailable(f'{VARIABLE} must be 0 or more, not {count}')
    return count


def slot_dir(env=None):
    """The folder of slot lock files: beside the shared ccache."""
    src = os.environ if env is None else env
    if config.WINDOWS and src.get('LOCALAPPDATA'):
        return Path(src['LOCALAPPDATA']) / 'drivelink' / 'build-slots'
    home = src.get('HOME') or src.get('USERPROFILE')
    return (Path(home) if home else Path.home()) / '.cache' / 'drivelink' / 'build-slots'


def _try_lock(fd):
    if os.name == 'nt':
        import msvcrt
        # Windows locks a byte past the end of the file too, so the file stays
        # empty: writing to it could hit a byte another run has locked.
        os.lseek(fd, 0, os.SEEK_SET)
        try:
            msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
        except OSError:
            return False
        return True
    import fcntl
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


def _unlock(fd):
    if os.name == 'nt':
        import msvcrt
        os.lseek(fd, 0, os.SEEK_SET)
        msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
    else:
        import fcntl
        fcntl.flock(fd, fcntl.LOCK_UN)


@contextlib.contextmanager
def build_slot(count=None, directory=None, *, poll=0.5, on_wait=None):
    """Hold one of `count` slots in `directory` (defaults: slot_count(), slot_dir()).

    Yields the slot number, or None when slots are off. `on_wait` is called
    once if every slot is taken."""
    count = slot_count() if count is None else count
    if count == 0:
        yield None
        return
    directory = slot_dir() if directory is None else Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    waited = False
    while True:
        for number in range(count):
            # codeql[py/overly-permissive-file] an empty lock file; the umask applies, as with open()
            fd = os.open(directory / f'slot-{number}.lock', os.O_CREAT | os.O_RDWR, 0o666)
            try:
                locked = _try_lock(fd)
            except BaseException:
                os.close(fd)
                raise
            if not locked:
                os.close(fd)
                continue
            try:
                yield number
            finally:
                try:
                    _unlock(fd)
                finally:
                    os.close(fd)
            return
        if not waited and on_wait is not None:
            on_wait()
            waited = True
        time.sleep(poll)
