"""Exercise the public config apply API on isolated virtual devices."""
import argparse
from contextlib import contextmanager
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from bench import Vdev


@contextmanager
def vdev(args, state, *options, pty=False):
    transport = ('--pty',) if pty else ()
    with Vdev(args.vdev, *transport, *options, state=state) as process:
        yield process.endpoint


def main():
    parser = argparse.ArgumentParser()
    for option in ('--probe', '--cli', '--vdev'):
        parser.add_argument(option, required=True)
    args = parser.parse_args()

    def probe(endpoint, scenario):
        completed = subprocess.run([args.probe, endpoint, scenario], capture_output=True, text=True, timeout=20)
        assert completed.returncode == 0, (scenario, completed.stdout, completed.stderr)
        print(completed.stdout.strip(), flush=True)

    def cli(endpoint, *command):
        return subprocess.run([args.cli, '--endpoint', endpoint, '--json', *command],
                              capture_output=True, text=True, timeout=10)

    def setup(endpoint, *command):
        completed = cli(endpoint, *command)
        assert completed.returncode == 0, (command, completed.stdout, completed.stderr)

    def reboot(endpoint):
        setup(endpoint, 'reboot')
        deadline = time.monotonic() + 5
        while True:
            completed = cli(endpoint, 'info')
            if completed.returncode == 0:
                return
            assert time.monotonic() < deadline, (completed.stdout, completed.stderr)
            time.sleep(0.05)

    with tempfile.TemporaryDirectory(prefix='drivelink-config-') as directory:
        root = Path(directory)
        with vdev(args, root / 'layout') as endpoint:
            probe(endpoint, 'stage-layout')
            reboot(endpoint)
            probe(endpoint, 'change-layout')
        with vdev(args, root / 'armed-guard') as endpoint:
            probe(endpoint, 'armed-guard')
        with vdev(args, root / 'stage-batches') as endpoint:
            probe(endpoint, 'stage-batches')
        with vdev(args, root / 'dirty-guard') as endpoint:
            probe(endpoint, 'dirty-guard')
        with vdev(args, root / 'no-saved-discard') as endpoint:
            probe(endpoint, 'no-saved-discard')
        with vdev(args, root / 'safe-mode', '--safe-mode', '--test-setting') as endpoint:
            probe(endpoint, 'safe-mode')
        with vdev(args, root / 'link', '--link-trial-ms', '15000') as endpoint:
            setup(endpoint, 'set', '0:0:48=2')
            setup(endpoint, 'save')
            reboot(endpoint)
            probe(endpoint, 'link-trial')
        with vdev(args, root / 'first-save', '--test-setting', '--fail-writes-after', '1') as endpoint:
            probe(endpoint, 'first-save-refused')
        state = root / 'existing-save'
        with vdev(args, state, '--test-setting') as endpoint:
            setup(endpoint, 'name', 'baseline')
            setup(endpoint, 'save')
        with vdev(args, state, '--test-setting', '--fail-writes-after', '1') as endpoint:
            probe(endpoint, 'save-refused')
        with vdev(args, root / 'saved-pending', '--test-setting') as endpoint:
            probe(endpoint, 'saved-pending-rollback')
            reboot(endpoint)
            probe(endpoint, 'saved-pending-boot')
        with vdev(args, root / 'failed-servo') as endpoint:
            probe(endpoint, 'failed-servo')
            reboot(endpoint)
            probe(endpoint, 'verify-failed-servo')
        if sys.platform.startswith('linux'):
            with vdev(args, root / 'serial', pty=True) as endpoint:
                probe(endpoint, 'stage-layout')
                reboot(endpoint)
                probe(endpoint, 'change-layout')


if __name__ == '__main__':
    main()
