"""The nightly check renode-h723: its plan, what never selects it, what it reads, and .github/workflows/renode.yml.
tools/tests/test_renode_h723.py tests tools/renode_h723.py."""
import subprocess
import unittest
from unittest import mock

import yaml

from ._helpers import files_without_effect, loaded_files, missing_inputs
import renode_h723
from validation import checks, ci_affected, ci_images, config, containers, pathspecs, plans, state, toolchains

IMAGES, RENODE = (next(check for check in checks.CHECKS if check.name == name) for name in ('fw-h723', 'renode-h723'))
OWN_FILES = ('.github/workflows/renode.yml', 'firmware/test/native/h723_kv_seed/main.cpp', 'tools/emulator_run.py',
             'tools/renode_h723.json', 'tools/renode_h723.py', 'tools/renode_h723/Flash.cs', 'tools/renode_h723_rules.py')


class PlanTest(unittest.TestCase):
    def plan(self, windows, code=0, stderr=''):
        inside = (['wsl.exe'], {}, '/home/x', '/home/x/.cache/drivelink/key', 'ccache')
        system = subprocess.CompletedProcess([], code, stdout='', stderr=stderr)
        with mock.patch.object(config, 'WINDOWS', windows), mock.patch.object(toolchains, 'need'), \
                mock.patch.object(toolchains, 'ccache_env', return_value={}), \
                mock.patch.object(toolchains, 'linux_probe', return_value=inside), \
                mock.patch.object(plans.subprocess, 'run', return_value=system) as run:
            return RENODE.plan('3'), run.call_args.args[0]

    def test_it_builds_the_cli_and_the_seed_then_tests_the_models_and_runs_the_scenarios(self):
        (configure, build, seed, seed_build, models, scenarios), system = self.plan(False)
        self.assertEqual(system, [config.python(), 'tools/renode_h723.py', '--check'])
        self.assertEqual(configure.argv[:3], ['cmake', '--preset', 'linux-no-gui'])
        self.assertEqual(build.argv[-4:], ['--parallel', '3', '--target', 'drivelink-cli'])
        folder = build.argv[build.argv.index('--build') + 1]
        self.assertEqual(seed.argv, ['cmake', '-S', 'firmware/test/native', '-B', f'{folder}/h723-kv-seed', '-G', 'Ninja'])
        self.assertEqual(seed_build.argv, ['cmake', '--build', f'{folder}/h723-kv-seed', '--parallel', '3', '--target', 'h723_kv_seed'])
        self.assertEqual(models.argv, [config.python(), 'tools/renode_h723.py', '--models'])
        self.assertEqual(scenarios.argv, [config.python(), 'tools/renode_h723.py', '--cli', f'{folder}/cli/drivelink-cli',
                                          '--seed', f'{folder}/h723-kv-seed/h723_kv_seed'])
        self.assertEqual([step.kind for step in (seed, seed_build, models, scenarios)], ['build', 'build', 'test', 'test'])

    def test_from_windows_it_runs_in_wsl(self):
        steps, system = self.plan(True)
        wsl = ['wsl.exe', '--cd', str(config.ROOT), '--exec']
        self.assertEqual(system, [*wsl, 'python3', 'tools/renode_h723.py', '--check'])
        self.assertEqual(steps[-1].argv, [*wsl, 'python3', 'tools/renode_h723.py', '--cli',
                                          '/home/x/.cache/drivelink/key/agent/cli/drivelink-cli', '--seed',
                                          '/home/x/.cache/drivelink/key/agent/h723-kv-seed/h723_kv_seed'])

    def test_a_system_that_cannot_run_renode_makes_it_unavailable(self):
        with self.assertRaisesRegex(config.Unavailable, r'\Arenode_h723: the pinned Renode'):
            self.plan(False, 2, 'renode_h723: the pinned Renode is for Linux on x86-64\n')

    def test_without_its_toolchain_it_runs_in_the_image_of_the_host_job(self):
        image = next(spec.key for spec in ci_images.CI_IMAGES if 'host-linux-tests' in spec.jobs)
        self.assertEqual(containers.IMAGES['renode-h723'], image)

    def test_it_follows_the_build_of_its_images_and_a_changed_image_runs_it_again(self):
        self.assertEqual(RENODE.after, ('fw-h723',))
        self.assertLessEqual({'off', 'variant', 'fault', 'hang'}, set(config.H723_STARTUP_TESTS))
        self.assertEqual(files_without_effect(IMAGES, (
            'drivelink_h723_loader.bin', 'drivelink_h723_app.bin', 'drivelink_h723_app.bin.mode', 'CMakeCache.txt',
            'startup-hang/drivelink_h723_app.bin', 'startup-hang/drivelink_h723_app.bin.mode', 'startup-hang/CMakeCache.txt')), [])


class SelectionTest(unittest.TestCase):
    def test_no_change_selects_it(self):
        self.assertTrue(RENODE.nightly)
        self.assertNotIn('renode-h723', {name for job in ci_affected.CI_JOBS.values() for name in job.checks})
        for path in (*OWN_FILES, 'firmware/targets/stm32h723/app/main.cpp'):
            for local, answers in ((False, [path.encode()]), (True, [path.encode(), b'', b''])):
                with self.subTest(path, local=local), mock.patch.object(state, 'git', side_effect=answers):
                    self.assertNotIn('renode-h723', ci_affected.affected('base', local=local)[0])

    def test_everything_it_reads_is_an_input(self):
        spec = checks.check_pathspec(RENODE)
        read = loaded_files('tools/renode_h723.py') | {'tools/renode_h723.py'}
        read |= {path.relative_to(config.ROOT).as_posix() for path in renode_h723.MODELS.iterdir()}
        read |= {'firmware/platforms/stm32/octospi/src/indirect.cpp', 'firmware/targets/stm32h723/memory_map.json',
                 'firmware/components/core/src/link_settings.cpp', 'firmware/test/native/h723_kv_seed/kv_region.cpp'}
        self.assertEqual({path for path in read if not pathspecs.matches(path, spec)}, set())
        self.assertEqual(missing_inputs(checks.RENODE_H723_INPUTS), [])


class WorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflow = yaml.safe_load((config.ROOT / OWN_FILES[0]).read_text(encoding='utf-8'))
        cls.on, cls.jobs = cls.workflow[True], cls.workflow['jobs']    # YAML 1.1 reads the key `on` as true

    def step(self, job, text):
        return next(step for step in self.jobs[job]['steps'] if text in f'{step.get("uses", "")} {step.get("run", "")}')

    def test_it_runs_each_night_by_hand_and_for_its_own_files(self):
        self.assertEqual(set(self.on), {'schedule', 'workflow_dispatch', 'pull_request'})
        paths = self.on['pull_request']['paths']
        for file in OWN_FILES:
            self.assertTrue(any(file == path or (path.endswith('/**') and file.startswith(path[:-2])) for path in paths), file)
        for path in paths:
            self.assertTrue((config.ROOT / path.removesuffix('/**')).exists(), path)

    def test_nothing_in_it_can_write(self):
        for scopes in (self.workflow['permissions'], *(job.get('permissions', {}) for job in self.jobs.values())):
            self.assertEqual({access for access in scopes.values()}, {'read'} if scopes else set())

    def test_each_job_has_the_image_of_its_toolchain(self):
        self.assertEqual(self.jobs['firmware']['container'], '${{ needs.images.outputs.image-arm }}')
        self.assertEqual(self.jobs['renode']['container'], '${{ needs.images.outputs.image-host }}')
        self.assertIn('--only fw-h723\n', self.step('firmware', 'validate.py')['run'])
        self.assertIn('--only renode-h723\n', self.step('renode', 'validate.py')['run'])

    def test_the_images_it_hands_on_are_the_ones_the_runner_reads(self):
        sent, taken = self.step('firmware', 'upload-artifact')['with'], self.step('renode', 'download-artifact')['with']
        self.assertEqual((sent['name'], IMAGES.artifacts_dir), (taken['name'], taken['path']))
        self.assertEqual(sent['path'].split(), [f'{IMAGES.artifacts_dir}/{pattern}' for pattern in IMAGES.artifacts_glob])

    def test_the_files_of_a_failure_are_kept(self):
        kept = self.step('renode', 'upload-artifact')
        self.assertEqual(kept['if'], 'failure()')
        self.assertLess(self.step('renode', 'validate.py')['timeout-minutes'] + 5, self.jobs['renode']['timeout-minutes'])
        self.assertIn(renode_h723.OUT.relative_to(config.ROOT).as_posix(), kept['with']['path'])


if __name__ == '__main__':
    unittest.main()
