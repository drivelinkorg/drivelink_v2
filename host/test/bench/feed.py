"""Name a disarm that a test's command loop suffered.

Each command is a CLI process of its own, normally 0.3 to 0.5 s after the last. The
command watchdog allows 1 s, so a paused PC makes the board disarm, correctly. The
test then fails with the disarm reason and the longest time without a command,
not with the first signal that looks wrong (hw_tests/D-59). The last calls show the
kind of pause: one slow call is a lost frame, several in a row are a busy PC.
"""
from contextlib import contextmanager
import time

from .cli import LOOP_REQUEST_TIMEOUT_MS
from .endpoints import is_serial

WATCHDOG_S = 1.  # the smokes set watchdog_ms to 1000
DISARM_REASONS = ('Boot', 'Explicit', 'Watchdog', 'Fault', 'LoopStalled', 'Shutdown')  # core/arm_state.hpp


class Disarmed(AssertionError):
    """The board disarmed while a test commanded it."""


class CommandFeed:
    """The times between the commands of a test, and the check whether the board is still armed."""

    def __init__(self, cli):
        self.cli = cli
        self.last = None  # when the last command was sent
        self._armed_at = getattr(cli, 'armed_at', None)
        self.longest = 0.  # seconds between two commands of the current arming

    def _sync_arm(self):
        armed_at = getattr(self.cli, 'armed_at', None)
        if armed_at != self._armed_at:
            self._armed_at = armed_at
            self.longest = 0.

    def gap(self):
        """Seconds since the last command, or since ARM if that came later: the watchdog starts there too."""
        self._sync_arm()
        starts = [start for start in (self.last, self._armed_at) if start is not None]
        return time.monotonic() - max(starts) if starts else 0.

    def sent(self):
        gap = self.gap()
        self.longest = max(self.longest, gap)
        self.last = time.monotonic()

    def disarm(self):
        """None while the board is armed, else its disarm and whether the watchdog had cause for it."""
        gap = self.gap()  # before the CLI call below adds to it
        longest = max(self.longest, gap)
        recent = list(getattr(self.cli, 'recent', ()))
        short = is_serial(getattr(self.cli, 'endpoint', None) or '')
        status = self.cli(*(('--timeout-ms', LOOP_REQUEST_TIMEOUT_MS) if short else ()), 'status')
        if status['arm_state'] == 1:
            return None
        reason = status['last_disarm_reason']
        name = DISARM_REASONS[reason] if reason < len(DISARM_REASONS) else reason
        return longest >= WATCHDOG_S, (f'the board disarmed in the command loop: {name}; longest time without '
                                       f'a command {longest:.2f} s', {'last_calls': recent}, status)

    def require_armed(self):
        """Raise Disarmed if the board has disarmed. It is a CLI call, so only for a suspicious sample."""
        if found := self.disarm():
            raise Disarmed(found[1])

    @contextmanager
    def loop(self):
        """Around commands to an armed board: name a disarm that a failure there comes from.

        That is one after more than the watchdog's time without a command. Any other
        failure stays what it is, with a disarm as a note.
        """
        self._sync_arm()
        try:
            yield
        except Disarmed:
            raise
        except AssertionError as error:
            try:
                found = self.disarm()
            except AssertionError as unread:
                error.add_note(f'The arm state after this could not be read: {unread}')
                raise error from None
            if found and found[0]:
                raise Disarmed((*found[1], f'the test had failed with: {error}')) from error
            if found:
                error.add_note(f'After this: {found[1]}')
            raise
