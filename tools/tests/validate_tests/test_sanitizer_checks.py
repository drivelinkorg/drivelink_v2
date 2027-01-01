"""The nightly sanitizer checks: what selects them, their steps, and .github/workflows/sanitizers.yml."""
import unittest
from unittest import mock

from ._nightly import NightlyWorkflowTests
from validation import checks, ci_affected, ci_images, config, plans, state, toolchains

NIGHTLY = ['san-native', 'san-host', 'san-thread']
BEFORE = ['codeql-cpp']    # weekly, in codeql.yml: test_codeql_checks.py
AFTER = ['faults-all', 'renode-h723']     # in faults.yml and renode.yml: test_faults_checks.py, test_renode_h723_check.py
FILES = ('.github/workflows/sanitizers.yml', 'cmake/DriveLinkSanitize.cmake', 'cmake/sanitizer_control.cpp',
         'cmake/thread_sanitizer.supp', 'tools/sanitizers.py')


class SelectionTest(unittest.TestCase):
    def test_only_a_request_by_name_runs_a_nightly_check(self):
        self.assertEqual([check.name for check in checks.CHECKS if check.nightly], BEFORE + NIGHTLY + AFTER)
        for mode in ('quick', 'full'):
            chosen, left_out = checks.select(mode, None, None)
            self.assertEqual(set(NIGHTLY) & {*chosen, *left_out}, set(), mode)  # a full run stays the full gate
        self.assertEqual(checks.select('quick', ['san-host'], None)[0], ['san-host'])

    def test_no_change_and_no_job_of_ci_yml_selects_one(self):
        self.assertEqual({name for job in ci_affected.CI_JOBS.values() for name in job.checks} & set(NIGHTLY), set())
        self.assertEqual(set(ci_affected.affected(None)[0]) & set(NIGHTLY), set())
        for name in (*FILES, 'firmware/components/core/src/core.cpp', 'tools/validation/plans.py'):
            for local in (True, False):
                with self.subTest(name, local=local), \
                        mock.patch.object(state, 'git', side_effect=lambda *args, name=name: name.encode() * ('...' in str(args))):
                    selected, _, reason = ci_affected.affected('base', local=local)
                    self.assertNotIn('git diff failed', reason)
                    self.assertEqual(set(selected) & set(NIGHTLY), set())

    def test_the_files_of_a_build_are_inputs(self):
        for check in checks.CHECKS:
            if check.name in NIGHTLY:
                for path in ('cmake/DriveLinkSanitize.cmake', 'tools/sanitizers.py', 'protocol/src/crc.cpp',
                             'firmware/components/core/src/core.cpp'):
                    self.assertTrue(checks_input(check, path), (check.name, path))


def checks_input(check, path):
    return ci_affected.pathspecs.matches(path, checks.check_pathspec(check))


class PlanTest(unittest.TestCase):
    def steps(self, plan, probe=None):
        with mock.patch.object(toolchains, 'linux_probe', return_value=probe) as linux_probe, \
                mock.patch.object(toolchains, 'ccache_env', return_value={'DRIVELINK_DEPS_CACHE': '/deps'}):
            return plan('8'), linux_probe.call_args.args[0]

    def test_each_build_is_configured_built_and_run_by_the_runner(self):
        steps, _ = self.steps(plans.plan_san_native)
        self.assertEqual([step.title for step in steps], [f'{name}: {what}' for name in ('aux-native', 'native')
                                                          for what in ('configure', 'build', 'test')])
        for configure, build, test in (steps[:3], steps[3:]):
            folder = configure.argv[configure.argv.index('-B') + 1]
            self.assertIn('-DDRIVELINK_SANITIZE=address', configure.argv)
            self.assertIn(folder, build.argv)
            self.assertEqual(test.argv, ['python3', 'tools/sanitizers.py', folder, '--parallel', '4'])
            self.assertEqual([step.kind for step in (configure, build, test)], ['build', 'build', 'test'])

    def test_the_host_runs_every_test_with_pytest_installed(self):
        (configure, _, test), profile = self.steps(plans.plan_san_host)
        self.assertEqual(profile, 'host')
        for option in ('-DDRIVELINK_BUILD_GUI=OFF', '-DFETCHCONTENT_BASE_DIR=/deps', '-DDRIVELINK_SANITIZE=address'):
            self.assertIn(option, configure.argv)
        self.assertNotIn('--', test.argv)

    def test_the_thread_build_makes_the_control_and_what_it_runs(self):
        (configure, build, test), _ = self.steps(plans.plan_san_thread)
        self.assertIn('-DDRIVELINK_SANITIZE=thread', configure.argv)
        self.assertEqual(build.argv[-6:], ['--target', 'sanitizer_control', 'host_tests', 'host_concurrency_tests',
                                           'vdev_tests', 'vdev_model_tests'])
        self.assertEqual(test.argv[-3:],
                         ['--', '-R', '^(host-unit|host-concurrency|host-vdev-unit|host-vdev-models)$'])
        # A renamed test would drop out of the pattern unseen.
        cmake = (config.ROOT / 'host/test/CMakeLists.txt').read_text(encoding='utf-8')
        for name, program in (('host-unit', 'host_tests'), ('host-concurrency', 'host_concurrency_tests'),
                              ('host-vdev-unit', 'vdev_tests'), ('host-vdev-models', 'vdev_model_tests')):
            self.assertIn(f'add_test(NAME {name} COMMAND {program})', cmake)

    def test_on_windows_everything_runs_in_wsl_on_its_file_system(self):
        probe = (['wsl.exe'], {}, '/home/u', '/home/u/.cache/drivelink/wt', '/usr/bin/ccache')
        for plan in (plans.plan_san_native, plans.plan_san_host, plans.plan_san_thread):
            for step in self.steps(plan, probe)[0]:
                self.assertEqual(step.argv[:4], ['wsl.exe', '--cd', str(config.ROOT), '--exec'])
                self.assertTrue(any(str(word).startswith('/home/u/.cache/drivelink/wt/san-') for word in step.argv))


class WorkflowTest(NightlyWorkflowTests, unittest.TestCase):
    FILES = FILES

    def test_it_runs_every_nightly_check_in_an_image_with_its_packages(self):
        cells = {cell['check']: cell for cell in self.jobs['sanitize']['strategy']['matrix']['include']}
        self.assertEqual(list(cells), NIGHTLY)
        images = {spec.key: spec for spec in ci_images.CI_IMAGES}
        profiles = {}
        def probe(profile):
            profiles[name] = profile
        for check in checks.CHECKS:
            if check.name in NIGHTLY:
                name = check.name
                with mock.patch.object(toolchains, 'linux_probe', side_effect=probe):
                    check.plan('4')
                self.assertEqual(images[cells[name]['image']].profile, cells[name]['profile'])
                # `agent` and `base` are the same packages.
                self.assertEqual(cells[name]['profile'], profiles[name].replace('agent', 'base'))


if __name__ == '__main__':
    unittest.main()
