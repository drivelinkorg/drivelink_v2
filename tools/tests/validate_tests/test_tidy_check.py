"""The checks clang-tidy, clang-tidy-host and clang-tidy-ros: plans, what selects them, the CI jobs and images. tools/tests/test_tidy.py tests tools/tidy.py."""
import os
from pathlib import Path
import re
import tempfile
import unittest
from unittest import mock

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import lint
import tidy
from validation import checks, ci_affected, ci_images, config, containers, pathspecs, plans, toolchains

CHECK = next(check for check in checks.CHECKS if check.name == 'clang-tidy')
HOST, ROS = (next(check for check in checks.CHECKS if check.name == name) for name in ('clang-tidy-host', 'clang-tidy-ros'))
AREAS = {'firmware': CHECK, 'host': HOST, 'ros': ROS}


class PlanTest(unittest.TestCase):
    def test_it_needs_both_compilers(self):
        with mock.patch.object(toolchains, 'native_env', return_value={}) as native, \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value={}) as arm:
            step, = CHECK.plan('3')
            self.assertEqual(step.argv[1:], ['tools/tidy.py', '--jobs', '3'])
            for tool in (native, arm):
                tool.side_effect = config.Unavailable('no compiler')
                with self.assertRaisesRegex(config.Unavailable, 'no compiler'):
                    CHECK.plan('3')
                tool.side_effect = None

    def test_the_builds_are_those_of_the_checks_in_folders_of_their_own(self):
        with mock.patch.object(toolchains, 'native_env', return_value=dict(os.environ)), \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value=dict(os.environ)), \
                mock.patch.object(config, 'WINDOWS', False):
            known = [step.argv for plan in (plans.plan_native, plans.plan_aux_native, plans.plan_fw_h723, plans.plan_aux_f411)
                     for step in plan('1') if step.title.startswith('configure')]
            for name, build in tidy.AREAS['firmware'].builds.items():
                argv = build(f'build/tidy/{name}')[0].argv
                folder = argv.index('-B') + 1
                self.assertEqual(argv[folder], f'build/tidy/{name}')
                self.assertIn([*argv[:folder], *argv[folder + 1:]],
                              [[*other[:folder], *other[folder + 1:]] for other in known], name)


    def test_the_host_is_configured_as_its_own_check_does(self):
        env = {'DRIVELINK_DEPS_CACHE': '/deps'}
        with mock.patch.object(toolchains, 'linux_probe', return_value=None), mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'ccache_env', return_value=env):
            known = plans.plan_host_linux('1')[0].argv
            ours = plans.host_configure('linux', env, folder='build/tidy/host').argv
        self.assertEqual([word for word in ours if word not in ('-S', plans.HOST_SUPERBUILD, '-B', 'build/tidy/host')], known)

    def test_the_other_areas_run_here_on_linux(self):
        with mock.patch.object(toolchains, 'linux_probe', return_value=None) as probe:
            for area, check in (('host', HOST), ('ros', ROS)):
                step, = check.plan('3')
                self.assertEqual(step.argv[1:], ['tools/tidy.py', '--area', area, '--jobs', '3'])
                probe.assert_called_with(area)   # setup_linux.sh's profile has the same name

    def test_the_other_areas_run_in_wsl_from_windows(self):
        inside = (['wsl.exe'], {}, '/home/x', '/home/x/.cache/drivelink/key', 'ccache')
        with mock.patch.object(toolchains, 'linux_probe', return_value=inside):
            listing, step = ROS.plan('3')
        self.assertEqual(listing.argv[1:3], ['tools/tidy.py', '--write-list'])
        self.assertEqual(step.argv[step.argv.index('--exec') + 1:],
                         ['python3', 'tools/tidy.py', '--area', 'ros', '--jobs', '3', '--list', listing.argv[3],
                          '--build', '/home/x/.cache/drivelink/key/tidy'])
        self.assertIn('DRIVELINK_VERSION_FULL', step.env['WSLENV'])   # git can't be asked there

    def test_a_missing_package_makes_it_unavailable(self):
        with mock.patch.object(toolchains, 'linux_probe', side_effect=config.Unavailable('no ROS')), \
                self.assertRaisesRegex(config.Unavailable, 'no ROS'):
            ROS.plan('3')


class SelectionTest(unittest.TestCase):
    def setUp(self):
        self.spec = checks.check_pathspec(CHECK)

    def test_every_file_it_analyses_is_an_input(self):
        listed = lint.listed_files(config.ROOT)
        for area, check in AREAS.items():
            files = [name for name in listed if tidy.ours(name) and tidy.area_of(name) == area
                     and not (area == 'firmware' and name.startswith(tidy.AREAS[area].not_built))
                     and name.endswith((*tidy.SOURCES, '.h', '.hpp'))]
            with self.subTest(area):
                self.assertGreater(len(files), {'firmware': 300, 'host': 150, 'ros': 5}[area])
                self.assertEqual(sorted(set(files) - set(pathspecs.select(files, checks.check_pathspec(check)))), [])

    def test_what_the_native_builds_need_from_other_folders_is_an_input(self):
        # CMake fails when a source or a folder it adds is missing.
        files, needed = lint.listed_files(config.ROOT), set()
        for project in ('firmware/test/native', 'aux_controller/test/native'):
            text = (config.ROOT / project / 'CMakeLists.txt').read_text(encoding='utf-8')
            folders = {name: os.path.normpath(f'{project}/{path}')
                       for name, path in re.findall(r'set\((\w+_DIR) \$\{CMAKE_CURRENT_LIST_DIR\}/([\w./]+)\)', text)}
            for name, path in re.findall(r'\$\{(\w+_DIR)\}/([\w./-]+)', text):
                if name in folders and (path.endswith(('.cpp', '.c')) or f'add_subdirectory(${{{name}}}/{path}' in text):
                    place = Path(folders[name], path).as_posix()
                    needed |= {file for file in files if file == place or file.startswith(place + '/')}
        self.assertLessEqual({'fixture/common/src/cobs.cpp', 'host/test/test_allocation_solver.cpp'}, needed)
        self.assertEqual(sorted(name for name in needed - set(pathspecs.select(sorted(needed), self.spec))
                                if not name.endswith('.md') and not name.startswith(tidy.AREAS['firmware'].not_built)), [])

    def test_what_selects_it(self):
        for path in ('.clang-tidy', 'tools/tidy.py', 'tools/tidy.json', 'tools/pinned_download.py', 'tools/validation/plans.py',
                     'firmware/platforms/new/src/x.cpp', 'firmware/targets/stm32h723/CMakeLists.txt', 'vendor/tinyusb/x.h',
                     'aux_controller/targets/esp32s3/include/x.hpp', 'fixture/common/src/x.cpp', 'cmake/DriveLinkWarnings.cmake', 'protocol/include/x.hpp'):
            self.assertTrue(pathspecs.matches(path, self.spec), path)
        for path in ('host/cli/main.cpp', 'firmware/platforms/esp_idf/core/src/x.cpp', 'firmware/targets/esp32s3/main/x.cpp',
                     'aux_controller/targets/esp32s3/main/x.cpp', 'aux_controller/targets/esp32s3/sdkconfig.defaults',
                     'fixture/src/main.cpp', 'firmware/README.md', 'docs/x.md', 'plans/x.md'):
            self.assertFalse(pathspecs.matches(path, self.spec), path)

    def test_what_selects_the_host_and_ros(self):
        both = ('.clang-tidy', 'tools/tidy.py', 'tools/validation/plans.py', 'host/libdrivelink/src/x.cpp', 'protocol/include/x.hpp')
        for check, chosen, others in (
                (HOST, (*both, 'host/agent/src/x.cpp', 'host/config_yaml/src/x.cpp', 'firmware/components/core/include/x.hpp',
                        'vendor/xio_fusion/x.h', 'host/superbuild/CMakePresets.json'),
                 ('host/ros/x/src/x.cpp', 'host/test/test_x.cpp', 'host/gui/tests/x.cpp', 'host/gui/qml/X.qml', 'tools/tidy_ros.cmake',
                  'firmware/targets/stm32h723/x.cpp', 'docs/x.md')),
                (ROS, (*both, 'host/ros/x/src/x.cpp', 'host/ros/x/package.xml', 'tools/tidy_ros.cmake'),
                 ('host/ros/x/test/x.cpp', 'host/gui/backend/x.cpp', 'host/agent/src/x.cpp', 'firmware/components/core/src/x.cpp'))):
            for expected, paths in ((True, chosen), (False, others)):
                for path in paths:
                    self.assertEqual(pathspecs.matches(path, checks.check_pathspec(check)), expected, f'{check.name}: {path}')

    def test_each_has_a_job_of_its_own_also_on_drafts_and_is_not_in_quick(self):
        for check in AREAS.values():
            self.assertEqual(ci_affected.CI_JOBS[check.name], config.CiJob((check.name,)))   # `draft` is on by default
            self.assertNotIn(check.name, checks.QUICK)

    def test_each_ci_job_runs_in_the_image_of_the_builds(self):
        jobs = yaml.safe_load((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))['jobs']
        for name, build in (('clang-tidy', 'fw-h723'), ('clang-tidy-host', 'host-linux-tests'), ('clang-tidy-ros', 'ros')):
            with self.subTest(name):
                job = jobs[name]
                self.assertIn(f'needs.changes.outputs.{containers.IMAGES[name]} ', job['container'])
                self.assertIn(build, next(image.jobs for image in ci_images.CI_IMAGES if image.key == containers.IMAGES[name]))
                self.assertTrue(job['steps'][-1]['run'].endswith(f'python3 tools/validate.py --only {name}\n'))
                self.assertIn(name, jobs['ci-passed']['needs'])


class SuppressionTest(unittest.TestCase):
    def test_lint_reads_the_markers_in_every_file_it_analyses(self):
        with tempfile.TemporaryDirectory() as folder:
            for suffix in (*tidy.SOURCES, '.h', '.hpp'):
                self.assertEqual(lint.language(Path(folder), f'a{suffix}'), 'c')


if __name__ == '__main__':
    unittest.main()
