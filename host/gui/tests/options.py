"""What drivelink-gui refuses on its command line: each message, its order and exit code 2, without a device."""
import argparse
import os
import subprocess
import tempfile

IMAGE = '--screen {} needs --image'
AGENT = '--screen {} needs --agent'
LEASE = '--screen {} needs --take-lease'
LIVE_EDIT = '--screen live-edit needs --live-edit KEY=VALUE'
UNKNOWN = 'Unknown screen'
NUMBERS = 'Invalid --baud or --settle'
AGENT_LINK = '--agent needs --device and --token (or DRIVELINK_AGENT_TOKEN), and no --endpoint'
NO_DEVICE = 'This screen needs --endpoint or --agent; use host/gui/tests/scenarios.py for isolated vdev fixtures'
CHANGES = '--screen {} changes the device; use a vdev tcp:// endpoint'
COMMAND_VALUE = 'Invalid --command value'
COMMAND_ARMS = '--command with a value arms the device; use a vdev tcp:// endpoint'
TUNE_ARMS = ('--tune-runs, --identify and the tune-running/tune-disarm/tune-identify screens arm the device; '
             'use a vdev tcp:// endpoint')

# Nothing answers at either: a refused start doesn't connect.
VDEV = ('--endpoint', 'tcp://127.0.0.1:1')
BOARD = ('--endpoint', 'serial://drivelink-no-such-port')
REMOTE = ('--agent', '127.0.0.1:1', '--token', 't', '--device', 'base')

# (arguments, the message).
START = (
    (('--expect-state', 'x'), ''),
    (('--screen', 'update'), IMAGE.format('update')),
    (('--screen', 'update-writing'), IMAGE.format('update-writing')),
    (('--screen', 'aux-update'), IMAGE.format('aux-update')),
    (('--screen', 'restore'), IMAGE.format('restore')),
    (('--screen', 'lease-take'), AGENT.format('lease-take')),
    (('--screen', 'agent-failure'), AGENT.format('agent-failure')),
    (('--screen', 'live-edit', '--live-edit', '5:0:1=2'), AGENT.format('live-edit')),
    (('--screen', 'revoked', '--agent', 'x'), LEASE.format('revoked')),
    (('--screen', 'lease-release', '--agent', 'x'), LEASE.format('lease-release')),
    (('--screen', 'live-edit', '--agent', 'x'), LIVE_EDIT),
    (('--screen', 'live-edit', '--agent', 'x', '--live-edit', '5:0:1'), LIVE_EDIT),
    (('--screen', 'x'), UNKNOWN),
    (('--baud', 'x'), NUMBERS),
    (('--baud', '-1'), NUMBERS),
    (('--baud', '4000001'), NUMBERS),
    (('--settle', '-1'), NUMBERS),
    (('--agent', 'x', '--token', 't'), AGENT_LINK),
    (('--agent', 'x', '--device', 'base'), AGENT_LINK),
    ((*REMOTE, *VDEV), AGENT_LINK),
    (('--screen', 'agent-connect', '--agent', 'x', *VDEV), AGENT_LINK),
    # The first refusal in this order is the one shown.
    (('--expect-state', 'x', '--screen', 'update'), ''),
    (('--screen', 'update-x', '--baud', 'x'), IMAGE.format('update-x')),
    (('--screen', 'revoked', '--settle', '-1'), AGENT.format('revoked')),
    (('--screen', 'x', '--baud', 'x'), UNKNOWN),
    (('--baud', 'x', '--agent', 'x'), NUMBERS),
)
# Only with --out: these screens need a device, or a vdev.
SCREENSHOTS = (
    (('--screen', 'device'), NO_DEVICE),
    (('--screen', 'monitor', '--command', '32:0:512=x'), NO_DEVICE),
    (('--screen', 'agent-connect', '--agent', 'x', '--endpoint', 'x'), AGENT_LINK),
    (('--screen', 'notice', *BOARD), CHANGES.format('notice')),
    (('--screen', 'unsaved', *REMOTE), CHANGES.format('unsaved')),
    (('--screen', 'update-writing', '--image', 'x', *BOARD), CHANGES.format('update-writing')),
    (('--screen', 'aux-update-writing', '--image', 'x', *BOARD), CHANGES.format('aux-update-writing')),
    (('--screen', 'monitor', '--command', '32:0:512=x', *VDEV), COMMAND_VALUE),
    (('--screen', 'monitor', '--command', '32:0:512,32:0:514@2=:latch', *VDEV), COMMAND_VALUE),
    (('--screen', 'monitor', '--command', '32:0:512=1', *BOARD), COMMAND_ARMS),
    (('--screen', 'monitor', '--command', '32:0:512@2.5=1.5:latch', *REMOTE), COMMAND_ARMS),
    (('--screen', 'tune-running', *BOARD), TUNE_ARMS),
    (('--screen', 'tune-disarm', *BOARD), TUNE_ARMS),
    (('--screen', 'tune-identify', *BOARD), TUNE_ARMS),
    (('--screen', 'tune', '--identify', *BOARD), TUNE_ARMS),
    (('--screen', 'tune', '--tune-runs', '32:0:32=0.04', *REMOTE), TUNE_ARMS),
    (('--screen', 'tune-running', '--command', '32:0:512=1', *BOARD), COMMAND_ARMS),
)


def refused(gui, work, arguments, message):
    env = {name: value for name, value in os.environ.items() if name != 'DRIVELINK_AGENT_TOKEN'}
    done = subprocess.run([gui, '--settings', os.path.join(work, 'gui.ini'), *arguments], env=env,
                          capture_output=True, text=True, encoding='utf-8', timeout=60)
    # Qt's own notes, such as the one on missing fonts, can stand before the message.
    last = (done.stderr.splitlines() or [''])[-1]
    assert done.returncode == 2, (arguments, done.returncode, done.stdout, done.stderr)
    assert last == message or (not message and '--' not in last), (arguments, message, done.stderr)
    assert 'GUI READY' not in done.stdout, (arguments, done.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--gui', required=True)
    gui = parser.parse_args().gui
    # Also when it is run by hand: a start that isn't refused opens no window on a screen.
    os.environ.setdefault('QT_QPA_PLATFORM', 'offscreen')
    os.environ.setdefault('QT_QUICK_BACKEND', 'software')
    with tempfile.TemporaryDirectory(prefix='drivelink-gui-options-') as work:
        for arguments, message in START:
            refused(gui, work, arguments, message)
        for arguments, message in SCREENSHOTS:
            refused(gui, work, ('--out', os.path.join(work, 'shots'), *arguments), message)
        # The options are checked before anything is made (static_analysis/D-74).
        assert not os.path.exists(os.path.join(work, 'shots'))
    print(f'PASS {len(START) + len(SCREENSHOTS)} refused command lines')


if __name__ == '__main__':
    main()
