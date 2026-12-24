"""Exercise offline and connected planning through the CLI and virtual device."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from config_apply_integration import vdev


def save(path, **configuration):
    path.write_text(json.dumps({'version': 1, **configuration}), encoding='utf-8')
    return path


def servo(pin='auto', unit='auto', timer='auto'):
    return {'type': 'actuator.servo_pwm', 'loop': 'control',
            'params': {'pwm_pin': pin, 'unit': unit, 'ledc_timer': timer, 'min_pulse_us': 960}}


def cli(args, root, *words, endpoint=None, code=0, text=False):
    argv = [args.cli]
    if endpoint:
        argv.extend(['--endpoint', endpoint])
    if not text:
        argv.append('--json')
    proc = subprocess.run([*argv, *words], cwd=root, capture_output=True, encoding='utf-8', timeout=20)
    assert proc.returncode == code, (argv, words, code, proc.returncode, proc.stdout, proc.stderr)
    if text:
        return proc.stdout if code == 0 else proc.stderr
    envelope = json.loads(proc.stdout)
    assert envelope['ok'] == (code == 0), envelope
    if code:
        assert envelope['exit_code'] == code, envelope
    return envelope


def offline(args, root):
    def plan(*words, **options):
        return cli(args, root, 'config', 'plan', *words, **options)

    s3 = 'esp32s3_devkit'
    source = root / 'unresolved.yaml'
    source.write_text('''version: 1
planning: {board: esp32s3_devkit}
loops: {control: {}}
instances:
  drive:
    type: actuator.servo_pwm
    loop: control
    params: {pwm_pin: auto, unit: auto, ledc_timer: auto}
''', encoding='utf-8')
    solved = root / 'resolved-β.yaml'
    report = plan(source)['data']
    assert report['status'] == 'optimal' and 'output' not in report and not solved.exists(), report
    assignments = report['assignments']
    assert {row['path'] for row in assignments} == {f'instances.drive.params.{name}' for name in
                                                    ('pwm_pin', 'unit', 'ledc_timer')}, report
    preview = plan(source, text=True)
    assert 'Allocation status: optimal' in preview and 'instances.drive.params.pwm_pin = ' in preview, preview
    override = root / 'custom catalogue.json'
    override.write_bytes(Path(args.cli).with_name('planning.json').read_bytes())
    solved.write_text('old output', encoding='utf-8')
    written = plan(source, '--planning-data', override, '--output', solved)['data']
    assert written['assignments'] == assignments and Path(written['output']) == solved, written
    contents = solved.read_text(encoding='utf-8')
    assert 'planning:' not in contents and 'auto' not in contents, contents
    original = source.read_bytes()
    plan(source, '--output', source, code=2)
    assert source.read_bytes() == original

    missing = save(root / 'missing-board.json', loops={'control': {}}, instances={'drive': servo()})
    assert plan(missing, code=2)['data']['issues'][0]['path'] == 'planning.board'
    conflict = save(root / 'conflict.json', loops={'control': {}},
                    instances={'drive': servo(1, 0, 0), 'other': servo(1, 1, 0)})
    failed = plan(conflict, '--board', s3, '--output', solved, code=2)['data']
    assert failed['status'] == 'infeasible' and not failed['assignments'], failed
    assert solved.read_text(encoding='utf-8') == contents
    assert 'conflicts with' in plan(conflict, '--board', s3, code=2, text=True)
    fixed = save(root / 'fixed.json', planning={'board': 'bogus'}, loops={'control': {}},
                 instances={'drive': servo(1, 0, 0)})
    assert plan(fixed, '--board', s3)['data']['status'] == 'optimal'
    weact = plan(source, '--board', 'weact_mini_stm32h723')['data']
    assert weact['status'] == 'optimal', weact
    assert {'path': 'instances.drive.params.ledc_timer', 'value': None} in weact['assignments'], weact
    pinned = plan(fixed, '--board', s3, '--uart-link-pins', '1,2', code=2)['data']
    assert pinned['status'] == 'infeasible' and pinned['diagnostics'][0]['resource']['pin'] == 1, pinned
    wrong_transport = plan(source, '--board', 'weact_mini_stm32h723', '--uart-link-pins', '1,2', code=2)['data']
    assert wrong_transport['issues'][0]['path'] == 'planning.offline_link_pins', wrong_transport

    patch = save(root / 'overlay.json', instances={'second': servo()})
    plan(patch, '--board', s3, '--patch', code=2)
    plan(patch, '--board', s3, '--expand', code=2)
    for expand in (False, True):
        dest = root / ('expanded.yaml' if expand else 'patch.yaml')
        options = ['--board', s3, '--patch', '--baseline', solved, '--output', dest]
        if expand:
            options.append('--expand')
        overlay = plan(patch, *options)['data']
        old_pin = next(row['value'] for row in assignments if row['path'].endswith('.pwm_pin'))
        new_pin = next(row['value'] for row in overlay['assignments'] if row['path'].endswith('.pwm_pin'))
        assert old_pin != new_pin, overlay
        layout = dest.read_text(encoding='utf-8')
        assert ('drive:' in layout) == expand and ('loops:' in layout) == expand, layout
        assert 'second:' in layout and 'auto' not in layout, layout
    # A baseline pin is kept, unless the plan may reassign it.
    moved = save(root / 'moved.json', loops={'control': {}}, instances={'drive': servo(17, 5, 3)})
    options = ['--board', s3, '--baseline', moved]
    kept = plan(source, *options)['data']['assignments']
    assert {'path': 'instances.drive.params.pwm_pin', 'value': 17} in kept, kept
    assert plan(source, *options, '--reassign')['data']['assignments'] == assignments
    return source, solved


def connected(args, root, endpoint, source, solved):
    def command(*words, **options):
        return cli(args, root, *words, endpoint=endpoint, **options)

    initial = command('config', 'export', '--pending', '--all-params')['data']['config']
    groups = command('groups')['data']
    command('config', 'plan', source, '--baseline', solved, code=2)
    command('config', 'plan', source, '--uart-link-pins', '1,2', code=2)
    wrong_id = save(root / 'wrong-id.json', device={'id': '11'}, loops={}, instances={})
    refusal = command('config', 'plan', wrong_id, code=2)['data']
    assert refusal['issues'][0]['path'] == 'device.id', refusal
    command('config', 'validate', source, code=2)
    unresolved = save(root / 'without-planning-metadata.json', loops={'control': {}}, instances={'drive': servo()})
    for verb in ('validate', 'diff', 'apply'):
        command('config', verb, unresolved, code=2)

    resolved = root / 'connected.yaml'
    command('config', 'plan', source, '--output', resolved)
    assert command('config', 'export', '--pending', '--all-params')['data']['config'] == initial
    assert command('groups')['data'] == groups
    for verb in ('validate', 'diff', 'apply'):
        options = ['--reboot', '--wait'] if verb == 'apply' else []
        command('config', verb, resolved, *options)

    command('config', 'apply', root / 'patch.yaml', '--patch', '--no-save')
    patch = save(root / 'connected-patch.json', instances={'second': servo()})
    snapshot = command('config', 'export', '--pending', '--all-params')['data']['config']
    patch_dest = root / 'connected-patch.yaml'
    planned = command('config', 'plan', patch, '--patch', '--output', patch_dest)['data']
    pending_pin = snapshot['instances']['second']['params']['pwm_pin']
    assert {'path': 'instances.second.params.pwm_pin', 'value': pending_pin} in planned['assignments'], planned
    expand_dest = root / 'connected-expanded.yaml'
    command('config', 'plan', patch, '--patch', '--expand', '--output', expand_dest)
    assert command('config', 'export', '--pending', '--all-params')['data']['config'] == snapshot
    for verb in ('validate', 'diff'):
        command('config', verb, expand_dest)
        command('config', verb, patch_dest, '--patch')
    aux = save(root / 'aux-patch.json', instances={
        'sim': {'type': 'bus.sim', 'loop': 'control'},
        'node': {'type': 'link.aux', 'loop': 'control', 'params': {'bus': 'sim', 'node_id': 0, 'nrst': None}},
        'remote': {'type': 'actuator.aux_servo_pwm', 'loop': 'control',
                   'params': {'node': 'node', 'pwm_pin': 'auto', 'unit': 'auto', 'ledc_timer': 'auto'}},
    })
    missing = command('config', 'plan', aux, '--patch', code=2)['data']
    assert missing['issues'][0]['path'] == 'planning.aux_boards.node', missing
    options = ['--patch', '--aux-board', 'node=esp32s3_aux_devkit_spi']
    planned = command('config', 'plan', aux, *options)['data']
    warning = planned['diagnostics']
    assert len(warning) == 1 and warning[0]['severity'] == 'warning' and warning[0]['domain'] == 'node', warning
    assert any(row['path'] == 'instances.remote.params.pwm_pin' for row in planned['assignments']), planned
    assert 'Warning: [node]' in command('config', 'plan', aux, *options, text=True)
    assert command('groups')['data'] == groups
    return resolved, patch_dest, expand_dest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cli', required=True)
    parser.add_argument('--vdev', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='drivelink-config-plan-') as scratch:
        root = Path(scratch)
        source, solved = offline(args, root)
        with vdev(args, root / 's3') as endpoint:
            full, patch, expanded = connected(args, root, endpoint, source, solved)
        with vdev(args, root / 'clean-s3') as endpoint:
            cli(args, root, 'config', 'apply', full, '--reboot', '--wait', endpoint=endpoint)
            cli(args, root, 'config', 'apply', patch, '--patch', '--reboot', '--wait', endpoint=endpoint)
            diff = cli(args, root, 'config', 'diff', expanded, endpoint=endpoint)['data']
            assert not diff['has_changes'], diff
            cli(args, root, 'config', 'apply', expanded, endpoint=endpoint)
        with vdev(args, root / 'weact', '--board', 'weact_mini_stm32h723') as endpoint:
            report = cli(args, root, 'config', 'plan', source, endpoint=endpoint, code=2)['data']
            assert report['issues'][0]['path'] == 'planning.board', report
        with vdev(args, root / 'registry', '--test-setting') as endpoint:
            report = cli(args, root, 'config', 'plan', source, endpoint=endpoint, code=2)['data']
            assert report['issues'][0]['path'] in ('device.types', 'device.descriptor_hash'), report
    print('PASS offline and connected config planning and resolved config round trips')


if __name__ == '__main__':
    main()
