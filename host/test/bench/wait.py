"""Bounded polling for a state or value observed on the device."""
import time


def wait_until(predicate, what, timeout=5.0, interval=.05):
    deadline = time.monotonic() + timeout
    while True:
        value = predicate()
        if value:
            return value
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise AssertionError(('timed out waiting for', what))
        time.sleep(min(interval, remaining))


def wait_watchdog(cli):
    """After stopping command traffic, observe the watchdog disarm in STATUS."""
    status = None

    def stopped():
        nonlocal status
        status = cli('status')
        if status['arm_state'] == 2:
            raise AssertionError(('fault before watchdog disarm', status))
        return status['arm_state'] == 0 and status['last_disarm_reason'] == 2

    try:
        wait_until(stopped, 'a command watchdog disarm', timeout=10)
    except AssertionError as error:
        error.add_note(f'Last status: {status}')
        raise
