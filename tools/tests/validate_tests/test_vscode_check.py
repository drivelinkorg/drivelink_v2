"""The vscode check: its plan, its inputs and its CI job. The extension's own tests are beside it."""
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from ._helpers import parse_yaml_subset
from validation import checks, ci_affected, config, pathspecs, plans, toolchains

EXTENSION = config.ROOT / plans.VSCODE_EXTENSION


def plan(*, windows=False, screen='', modules=True, missing=()):
    """The commands of the check on such a machine."""
    def need(*tools):
        if set(tools) & set(missing):
            raise config.Unavailable(f'not on PATH: {", ".join(tools)}')

    with tempfile.TemporaryDirectory() as folder:
        if modules:
            (Path(folder) / plans.VSCODE_EXTENSION / 'node_modules').mkdir(parents=True)
        with mock.patch.object(config, 'ROOT', Path(folder)), mock.patch.object(config, 'WINDOWS', windows), \
                mock.patch.object(plans.sys, 'platform', 'win32' if windows else 'linux'), \
                mock.patch.object(toolchains, 'need', side_effect=need), mock.patch.dict(os.environ, {'DISPLAY': screen}):
            return [step.argv for step in plans.plan_vscode(1)]


class VscodePlanTest(unittest.TestCase):
    def test_types_then_node_then_a_real_vscode(self):
        types, node, vscode = plan(screen=':0')
        self.assertEqual(types, ['node', 'node_modules/typescript/bin/tsc'])
        self.assertEqual(node, ['node', '--test', 'test/*.test.ts'])
        self.assertEqual(vscode, ['node', 'test/vscode/launch.ts'])
        for path in (types[1], node[2], vscode[1]):
            if not path.startswith('node_modules/'):
                self.assertTrue(list(EXTENSION.glob(path)), path)

    def test_without_a_screen_it_gets_a_virtual_one(self):
        self.assertEqual(plan()[-1], ['xvfb-run', '-a', 'node', 'test/vscode/launch.ts'])
        self.assertEqual(plan(windows=True)[-1], ['node', 'test/vscode/launch.ts'])
        with self.assertRaisesRegex(config.Unavailable, 'xvfb-run'):
            plan(missing=['xvfb-run'])
        plan(screen=':0', missing=['xvfb-run'])

    def test_without_its_packages_it_is_unavailable_and_names_the_command(self):
        with self.assertRaisesRegex(config.Unavailable, 'run: npm --prefix .vscode/extensions/drivelink-tests ci$'):
            plan(modules=False)
        with self.assertRaisesRegex(config.Unavailable, 'node'):
            plan(missing=['node'])


class VscodeCheckTest(unittest.TestCase):
    def test_what_selects_it(self):
        spec = checks.check_pathspec({check.name: check for check in checks.CHECKS}['vscode'])
        extension = plans.VSCODE_EXTENSION
        for path, selected in {
                f'{extension}/src/panel.ts': True, f'{extension}/package-lock.json': True,
                f'{extension}/test/vscode/fake/hil.py': True, 'tools/tests/hil/events.jsonl': True,
                'tools/tests/hil/list.json': True, 'tools/validation/plans.py': True,
                f'{extension}/README.md': False, '.vscode/tasks.json': False, 'tools/hil.py': False}.items():
            with self.subTest(path):
                self.assertEqual(pathspecs.matches(path, spec), selected)

    def test_the_ci_job_runs_on_drafts_and_keys_its_download_on_the_pinned_version(self):
        self.assertEqual(ci_affected.CI_JOBS['vscode'], config.CiJob(('vscode',)))  # `draft` is on by default
        job = parse_yaml_subset((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))['jobs']['vscode']
        commands = [step.get('run', '') for step in job['steps']]
        self.assertIn(plans.VSCODE_SETUP, commands)
        self.assertIn('python tools/validate.py --only vscode', commands)
        caches = [step['with'] for step in job['steps'] if 'actions/cache/' in str(step.get('uses'))]
        self.assertEqual(caches, [{'path': 'build/vscode-test', 'key': 'vscode-linux-x64-${{ steps.version.outputs.vscode }}'}] * 2)
        self.assertIn('jq -er .config.vscode', '\n'.join(commands))

    def test_the_pinned_vscode_meets_the_extensions_engine_and_nothing_is_a_runtime_dependency(self):
        package = json.loads((EXTENSION / 'package.json').read_text(encoding='utf-8'))
        engine = [int(part) for part in package['engines']['vscode'].removeprefix('^').split('.')]
        self.assertGreaterEqual([int(part) for part in package['config']['vscode'].split('.')], engine)
        self.assertNotIn('dependencies', package)
        for name, version in package['devDependencies'].items():
            self.assertRegex(version, r'^\d+\.\d+\.\d+$', name)
        locked = json.loads((EXTENSION / 'package-lock.json').read_text(encoding='utf-8'))['packages']['']
        self.assertEqual(locked['devDependencies'], package['devDependencies'])


if __name__ == '__main__':
    unittest.main()
