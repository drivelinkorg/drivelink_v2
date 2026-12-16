"""Run one command with a DriveLink toolchain environment."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys

from validation import config, toolchains


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, usage='%(prog)s profile -- command [args ...]')
    parser.add_argument('profile', choices=toolchains.PROFILES)
    argv = list(sys.argv[1:] if argv is None else argv)
    args = parser.parse_args(argv[:1])
    command = argv[1:]
    if command[:1] != ['--'] or len(command) < 2:
        parser.error('supply a command after --')
    try:
        env = toolchains.PROFILES[args.profile]()
        executable = shutil.which(command[1], path=env.get('PATH', ''))
        if not executable:
            raise config.Unavailable(f'{command[1]} was not found in the {args.profile} environment')
        if Path(executable).suffix.casefold() == '.py':
            python = shutil.which('python', path=env.get('PATH', '')) or sys.executable
            return subprocess.call([python, executable, *command[2:]], env=env)
        return subprocess.call([executable, *command[2:]], env=env)
    except (config.Unavailable, OSError) as error:
        print(f'devenv: {error}', file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130


if __name__ == '__main__':
    sys.exit(main())
