"""Send an action to a running vdev through its scenario file (host/vdev/README.md, Scenario controls)."""
from pathlib import Path
import time

from .wait import wait_until

MAX_LINE = 127  # vdev ignores a longer line without an answer

_last_sequence = 0


class ScenarioRefused(AssertionError):
    """vdev did nothing: it doesn't know the action or can't use its arguments."""

    def __init__(self, action, answer):
        super().__init__(f'vdev refused the scenario {action!r}: {answer}')


class ScenarioTimeout(AssertionError):
    """No answer came. A vdev that a debugger holds runs the action once it goes on."""


def _while_shared(change, what):
    """Run `change`, again while Windows denies it because another program has the file open."""
    def done():
        try:
            change()
            return True
        except PermissionError as error:
            if getattr(error, 'winerror', None) not in (5, 32):
                raise
            return False
    try:
        wait_until(done, what, timeout=10)
    except AssertionError:
        raise AssertionError(f'{what}: another program keeps the file open') from None


def publish(path, sequence, action):
    """Replace the scenario file with this action, so that vdev never reads half a line."""
    path = Path(path)
    replacement = Path(f'{path}.new')
    replacement.write_text(f'{sequence} {action}\n', encoding='ascii')
    _while_shared(lambda: replacement.replace(path), f'publishing scenario {sequence} {action}')


def _answer(path, sequence):
    """vdev's whole answer line to this sequence, or None."""
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError:  # none yet, or Windows while vdev writes it
        return None
    if not text.endswith('\n') or text.split(' ')[1:2] != [str(sequence)]:
        return None
    return text.strip()


def send(path, action, timeout=10):
    """Run one action on the vdev that reads `path` and return its answer line.

    It works for a vdev that another program started, since the answer comes from the
    file beside `path`. The scenario file is gone afterwards, so the next vdev on this
    path doesn't run the action again. One sender at a time."""
    global _last_sequence
    path = Path(path)
    # Above any sequence an earlier process sent: vdev ignores a lower one.
    sequence = max(time.time_ns() // 1_000_000, _last_sequence + 1)
    if not action.strip() or not action.isascii() or not action.isprintable() or len(f'{sequence} {action}') > MAX_LINE:
        raise ValueError(f'a scenario action is one line of ASCII, at most {MAX_LINE} bytes with its number: {action!r}')
    _last_sequence = sequence
    if not path.parent.is_dir():
        raise ScenarioTimeout(f'no vdev reads the scenario file {path}: its folder does not exist')
    answer_file = Path(f'{path}.answer')

    def remove():
        _while_shared(lambda: path.unlink(missing_ok=True), f'removing {path}')

    try:
        publish(path, sequence, action)
        deadline = time.monotonic() + timeout
        while (answer := _answer(answer_file, sequence)) is None:
            if time.monotonic() >= deadline:
                raise ScenarioTimeout(f'no answer within {timeout:g} s: no vdev reads the scenario file {path}, '
                                      'or a debugger holds it and it may still run the action')
            time.sleep(.02)
        if not answer.startswith('SCENARIO '):
            raise ScenarioRefused(action, answer)
    except BaseException as error:
        try:
            remove()
        except (AssertionError, OSError) as left:
            error.add_note(str(left))
        raise
    remove()
    return answer
