"""Name a disarm that a test's command loop suffered.

Each command is a CLI process of its own, normally 0.3 to 0.5 s after the last. The
command watchdog allows 1 s, so a paused PC makes the board disarm, correctly. The
test then fails with the disarm reason and the longest time between two commands,
not with the first signal that looks wrong (hw_tests/D-58). The last calls show the
kind of pause: one slow call is a lost frame, several in a row are a busy PC.
"""
from contextlib import contextmanager
import time

DISARM_REASONS = ('Boot', 'Explicit', 'Watchdog', 'Fault', 'LoopStalled', 'Shutdown')  # core/arm_state.hpp


class Disarmed(AssertionError):
    """The board disarmed while a test commanded it."""


class CommandFeed:
    """The times between the commands of a test, and the check whether the board is still armed."""

    def __init__(self, cli):
        self.cli = cli
        self.last = None  # when the last command was sent
        self.longest = 0.  # seconds between two commands of the current loop

    def sent(self):
        now = time.monotonic()
        if self.last is not None:
            self.longest = max(self.longest, now - self.last)
        self.last = now

    def require_armed(self):
        """Raise Disarmed if the board has disarmed. It is a CLI call, so only for a suspicious sample."""
        recent = list(getattr(self.cli, 'recent', ()))
        status = self.cli('status')
        if status['arm_state'] != 1:
            reason = status['last_disarm_reason']
            name = DISARM_REASONS[reason] if reason < len(DISARM_REASONS) else reason
            raise Disarmed((f'the board disarmed in the command loop: {name}', 'longest time between two '
                            f'commands {self.longest:.2f} s', {'last_calls': recent}, status))

    @contextmanager
    def loop(self):
        """Around commands to an armed board: a failure there names the disarm, if there was one."""
        self.longest = 0.
        try:
            yield
        except Disarmed:
            raise
        except AssertionError as error:
            try:
                self.require_armed()
            except Disarmed as disarmed:
                raise disarmed from error
            except AssertionError as unread:
                error.add_note(f'The arm state after this could not be read: {unread}')
            raise
