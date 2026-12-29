"""Tests for step kinds, check DAG invariants, and concurrency modes (serial, builds, full)."""
import os
from pathlib import Path
import sys
import threading
import unittest
from unittest import mock

from ._helpers import Output, REAL_RUN_STEP, SchedulerHarnessMixin, windows_toolchains
from validation import checks, config, plans, toolchains


class SchedulerModesTest(SchedulerHarnessMixin, unittest.TestCase):
    """Fake-step scheduler tests for step kinds, real CHECKS wiring, and concurrency modes."""

    def test_step_kind_defaults_to_test_and_validates(self):
        self.assertEqual(config.Step('s', ['x']).kind, 'test')
        self.assertEqual(config.Step('s', ['x'], kind='build').kind, 'build')
        with self.assertRaises(ValueError):
            config.Step('s', ['x'], kind='invalid')

    def test_real_checks_after_locks_and_step_kinds(self):
        by_name = {c.name: c for c in checks.CHECKS}
        self.assertEqual(by_name['apt-repo'].after, ('deb',))
        self.assertEqual(by_name['ros-deb-install'].after, ('deb', 'ros-deb'))
        self.assertIn('firmware/targets/esp32s3/build', by_name['fw-s3'].locks)
        for build in ('build', 'build_r8-xip', 'build_r2-xip'):
            self.assertIn(f'firmware/targets/esp32s3/{build}', by_name['fw-s3-package'].locks)
        for image in ('r8-xip', 'r2-xip'):
            self.assertIn(f'firmware/targets/esp32s3/build_{image}', by_name[f'fw-s3-{image}'].locks)
        for linux_check in ('host-linux', 'agent', 'deb', 'ros'):
            self.assertIn('linux-deps', by_name[linux_check].locks)
        self.assertIn('docker-ros-jazzy', by_name['ros-jazzy'].locks)
        self.assertIn('docker-ros-jazzy', by_name['ros-deb-install'].locks)

        # Dependency graph in CHECKS must reference valid checks and be acyclic.
        visiting, visited = set(), set()

        def visit(name):
            if name in visited:
                return
            self.assertNotIn(name, visiting)
            visiting.add(name)
            for dep in by_name[name].after:
                self.assertIn(dep, by_name)
                visit(dep)
            visiting.remove(name)
            visited.add(name)

        for check in checks.CHECKS:
            visit(check.name)

        with mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need'), \
                mock.patch.object(toolchains, 'need_docker'), \
                mock.patch.object(toolchains, 'need_guide_chromium'), \
                mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(config, 'CI', False), \
                mock.patch.object(toolchains, 'linux_probe', return_value=None), \
                mock.patch.object(toolchains, 'find_ccache', return_value=None), \
                mock.patch.object(toolchains, 'idf_env', return_value={'IDF_PATH': '/idf'}), \
                mock.patch.object(plans, 'fw_version_matches', return_value=True), \
                mock.patch.object(Path, 'is_dir', return_value=True), \
                mock.patch.dict(sys.modules, {'package_linux': mock.Mock(
                    os_release=mock.Mock(return_value=('ubuntu', '26.04')),
                    gui_supported=mock.Mock(return_value=True))}), \
                mock.patch.dict(sys.modules, {'version': mock.Mock(full=mock.Mock(return_value='0.3.2'))}):
            self.assertTrue(all(s.kind == 'test' for s in plans.plan_gen('4')))
            self.assertEqual([s.kind for s in plans.plan_native('4')], ['build', 'build', 'test'])
            self.assertEqual([s.kind for s in plans.plan_host('linux', 'linux', '4')],
                             ['build', 'build', 'test', 'test'])
            self.assertEqual([s.kind for s in plans.plan_agent('4')], ['build', 'build', 'test'])
            self.assertEqual([s.kind for s in plans.plan_deb('4')], ['build', 'test', 'build'])
            self.assertEqual([s.kind for s in plans.plan_apt_repo('4')], ['build', 'test'])
            self.assertEqual([s.kind for s in plans.plan_ros('4')], ['build', 'build', 'test'])
            self.assertEqual([s.kind for s in plans.plan_ros_jazzy('4')],
                             ['build', 'build', 'build', 'test'])
            self.assertEqual([s.kind for s in plans.plan_ros_deb('4')],
                             ['build', 'build', 'build', 'build'])
            self.assertEqual([s.kind for s in plans.plan_ros_deb_install('4')],
                             ['build', 'test', 'build', 'build', 'test', 'test'])
            self.assertEqual([s.kind for s in plans.idf_build('firmware/targets/esp32s3')('4')], ['build'])
            package = plans.plan_fw_package('4')
            self.assertEqual([s.kind for s in package],
                             ['build', 'test', 'test', 'build', *(['build', 'build', 'test', 'test', 'build'] * 2)])
            # Each image: (fresh sdkconfig,) its own build directory, its settings check, its paths check,
            # its package.
            self.assertEqual([s.argv[-2:] for s in package if s.argv[-2:][0] == '--image'],
                             [['--image', 'generic'], ['--image', 'r8-xip'], ['--image', 'r2-xip']])
            self.assertEqual([s.argv[-2:] for s in package if 'fresh' in s.argv], [['fresh', 'r8-xip'],
                                                                                 ['fresh', 'r2-xip']])
            builds = [s.argv for s in package if s.title.endswith('idf.py build')]
            self.assertEqual(len(builds), 3)
            self.assertNotIn('-B', builds[0])
            self.assertEqual(builds[1][builds[1].index('-B') + 1], 'build_r8-xip')
            self.assertEqual(builds[2][builds[2].index('-B') + 1], 'build_r2-xip')
            self.assertIn('SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.r2-xip', builds[2])
            # The version is read at configure time: every image reconfigures unless its build has it.
            with mock.patch.object(plans, 'fw_version_matches', return_value=False):
                self.assertEqual([s.argv[-2:] for s in plans.plan_fw_package('4') if s.title.endswith('idf.py build')],
                                 [['reconfigure', 'build']] * 3)
            self.assertEqual([s.argv[-1] for s in package if 'check' in s.argv],
                             [f'firmware/targets/esp32s3/{b}/config/sdkconfig.h'
                              for b in ('build', 'build_r8-xip', 'build_r2-xip')])
            self.assertEqual([s.argv[-1] for s in (*package, *plans.plan_aux_s3('4'), *plans.plan_fw_s3_hil_app('4'))
                              if 'paths' in s.argv],
                             [*(f'firmware/targets/esp32s3/{b}/drivelink_v2.bin'
                                for b in ('build', 'build_r8-xip', 'build_r2-xip')),
                              *(f'aux_controller/targets/esp32s3/build/{b}/drivelink_aux_s3.bin'
                                for b in ('spi', 'i2c', 'i2c_100khz')),
                              'firmware/test/uart_comm/build/uart_comm_test.bin'])
            for image in ('generic', 'r8-xip', 'r2-xip'):
                *steps, paths = plans.plan_fw_image(image)('4')
                self.assertEqual(paths.argv[-2], 'paths')
                self.assertEqual([s.kind for s in steps], ['build', 'test'] if image == 'generic'
                                 else ['build', 'build', 'test'])
                if image != 'generic':
                    self.assertEqual(steps[0].argv[-2:], ['fresh', image])
                self.assertEqual(steps[-1].argv[-2:],
                                 [image, f"firmware/targets/esp32s3/{'build' if image == 'generic' else 'build_' + image}"
                                         '/config/sdkconfig.h'])
            self.assertEqual([s.kind for s in plans.plan_guide('4')], ['test', 'build', 'test'])

        with mock.patch.object(config, 'WINDOWS', True), \
                mock.patch.object(plans, 'qt_kit_env', return_value={'PATH': ''}), \
                windows_toolchains(windows_iscc=Path('C:/ISCC.exe')), \
                mock.patch.object(toolchains, 'find_ccache', return_value=None), \
                mock.patch.dict(os.environ, {'PATH': ''}, clear=True):
            self.assertEqual([s.kind for s in plans.plan_installer('4')], ['build', 'test', 'build'])

        with mock.patch.object(config, 'CI', True), \
                mock.patch.object(toolchains, 'need_docker'):
            self.assertEqual([s.kind for s in plans.plan_ros_deb('4')], ['build'])
            self.assertEqual([s.kind for s in plans.plan_ros_deb_install('4')], ['test'])

    @staticmethod
    def meeting_run_step(kind):
        """A run_step whose first two steps of `kind` wait for each other, and the peak of running steps per kind."""
        lock = threading.Lock()
        barrier = threading.Barrier(2, timeout=5)
        active = {'build': 0, 'test': 0}
        peaks = {'build': 0, 'test': 0}
        entered = 0

        def run_step(name, step, log, verbose, *, line_prefix=None, console_lock=None):
            nonlocal entered
            wait = False
            with lock:
                active[step.kind] += 1
                peaks[step.kind] = max(peaks[step.kind], active[step.kind])
                if step.kind == kind and entered < 2:
                    entered += 1
                    wait = True
            try:
                if wait:
                    barrier.wait()
                return REAL_RUN_STEP(name, step, log, verbose, line_prefix=line_prefix, console_lock=console_lock)
            finally:
                with lock:
                    active[step.kind] -= 1

        return run_step, peaks

    def test_builds_mode_overlaps_builds_up_to_max_and_never_overlaps_tests(self):
        fake_checks = [
            config.Check(name, '', lambda _jobs, n=name: [
                self.py_step('build', "import time; time.sleep(0.05)", kind='build'),
                self.py_step('test', "import time; time.sleep(0.05)", kind='test'),
            ])
            for name in ('a', 'b', 'c')
        ]
        run_step, peaks = self.meeting_run_step('build')
        code, report = self.run_cli(fake_checks, ['full', '--concurrency', 'builds', '--max-builds', '2'],
                                    run_step=run_step)

        self.assertEqual(code, 0)
        self.assertEqual(peaks['build'], 2)
        self.assertEqual(peaks['test'], 1)
        self.assertEqual(report['concurrency'], 'builds')
        self.assert_no_test_overlaps(self, report)

    def test_test_steps_record_their_wait_for_the_test_lock(self):
        hold = 0.3
        fake_checks = [
            config.Check('holder', '', lambda _j: [self.py_step('test', f'import time; time.sleep({hold})', kind='test')]),
            config.Check('starts-late', '', lambda _j: [self.py_step('test', kind='test')]),
            config.Check('builds-first', '', lambda _j: [self.py_step('build', kind='build'),
                                                         self.py_step('test', kind='test')]),
        ]
        for mode, waits in (('builds', True), ('full', False), ('serial', False)):
            with self.subTest(mode=mode):
                code, report, _, _ = self.run_scheduler(fake_checks, ['full', '--force', '--concurrency', mode])
                self.assertEqual(code, 0)
                steps = {record['name']: record['steps'] for record in report['checks']}
                self.assertEqual(steps['holder'][0]['lock_wait_seconds'], 0)
                self.assertNotIn('lock_wait_seconds', steps['builds-first'][0])
                late = steps['starts-late'][0]['lock_wait_seconds']  # waited before its check was started
                if waits:
                    self.assertGreaterEqual(late, hold / 2)
                    self.assertIn('lock_wait_seconds', steps['builds-first'][1])
                else:
                    self.assertLess(late, hold / 2)

    def test_full_mode_overlaps_tests_while_capping_builds(self):
        fake_checks = [
            config.Check(name, '', lambda _jobs: [
                self.py_step('build', kind='build'),
                self.py_step('test', kind='test'),
            ])
            for name in ('a', 'b', 'c')
        ]
        run_step, peaks = self.meeting_run_step('test')
        code, report = self.run_cli(fake_checks, ['full', '--concurrency', 'full', '--max-builds', '2'],
                                    run_step=run_step)

        self.assertEqual(code, 0)
        self.assertLessEqual(peaks['build'], 2)
        self.assertGreaterEqual(peaks['test'], 2)
        self.assertEqual(report['concurrency'], 'full')

    def test_serial_mode_never_overlaps_and_keeps_order(self):
        fake_checks = [
            config.Check(name, '', lambda _jobs: [
                self.py_step('build', kind='build'),
                self.py_step('test', kind='test'),
            ])
            for name in ('first', 'second', 'third')
        ]
        lock = threading.Lock()
        active = 0
        peak = 0
        seen = []

        def counting_run_step(name, step, log, verbose, *, line_prefix=None, console_lock=None):
            nonlocal active, peak
            with lock:
                active += 1
                peak = max(peak, active)
                seen.append((name, step.title))
            try:
                return REAL_RUN_STEP(name, step, log, verbose, line_prefix=line_prefix, console_lock=console_lock)
            finally:
                with lock:
                    active -= 1

        code, _ = self.run_cli(fake_checks, ['full', '--concurrency', 'serial'],
                               run_step=counting_run_step)

        self.assertEqual(code, 0)
        self.assertEqual(peak, 1)
        self.assertEqual(seen, [
            ('first', 'build'), ('first', 'test'),
            ('second', 'build'), ('second', 'test'),
            ('third', 'build'), ('third', 'test'),
        ])

    def test_ci_defaults_to_serial_and_cli_overrides_work(self):
        fake_checks = [config.Check('gen', '', lambda _j: [self.py_step('s')])]
        with mock.patch.object(config, 'CI', False):
            self.assertEqual(config.default_concurrency(), 'builds')
        with mock.patch.object(config, 'CI', True):
            self.assertEqual(config.default_concurrency(), 'serial')

        _, rep_ci, _, _ = self.run_scheduler(fake_checks, ['full'], ci=True)
        self.assertEqual(rep_ci['concurrency'], 'serial')
        self.assertEqual(rep_ci['checks'][0]['concurrency'], 'serial')

        _, rep_override, _, _ = self.run_scheduler(fake_checks, ['full', '--concurrency', 'full', '--force'], ci=True)
        self.assertEqual(rep_override['concurrency'], 'full')
        self.assertEqual(rep_override['checks'][0]['concurrency'], 'full')

        with mock.patch('sys.stderr', Output()), self.assertRaises(SystemExit):
            self.run_scheduler(fake_checks, ['full', '--max-builds', '0'])
