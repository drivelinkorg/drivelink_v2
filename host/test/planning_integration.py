"""Check the shipped planning catalogue against real vdev discovery."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from config_apply_integration import vdev


def main():
    parser = argparse.ArgumentParser()
    for option in ('cli', 'vdev', 'probe'):
        parser.add_argument(f'--{option}', required=True)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix='drivelink-planning-') as scratch:
        root = Path(scratch)

        def run(command, expected=0):
            result = subprocess.run(command, cwd=root, capture_output=True, encoding='utf-8', timeout=20)
            assert result.returncode == expected, (command, result.returncode, result.stdout, result.stderr)
            return result

        def probe(endpoint='', override=None, expected=0):
            command = [args.probe, args.cli, endpoint]
            if override is not None:
                command.append(override)
            return run(command, expected)

        probe()
        assert 'cannot open' in probe(override='missing.json', expected=3).stderr
        data = json.loads(Path(args.cli).with_name('planning.json').read_text(encoding='utf-8'))
        override = root / 'custom catalogue.json'
        # Reordering input types must not change the hash for the discovered registry.
        data['types'].reverse()
        override.write_text(json.dumps(data), encoding='utf-8')
        for board in ('esp32s3_devkit', 'weact_mini_stm32h723'):
            with vdev(args, root / board, '--board', board) as endpoint:
                assert probe(endpoint).stdout.strip() == board
                assert probe(endpoint, override).stdout.strip() == board
        with vdev(args, root / 'override', '--test-setting') as endpoint:
            assert 'registry' in probe(endpoint, expected=4).stderr
            cli = [args.cli, '--endpoint', endpoint, '--json']
            destination = root / 'explicit.yaml'
            run([*cli, 'config', 'export', destination])
            run([*cli, 'config', 'validate', destination])
    print('PASS planning catalogue, live registry checks and explicit configuration')


if __name__ == '__main__':
    main()
