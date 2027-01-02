"""Tests for check selection, env parsing, and toolchain planners."""
import contextlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

from ._helpers import QT_DIRS, UCRT_BIN, windows_toolchains
from validation import checks, config, plans, runner, toolchains, workspace


class SelectTest(unittest.TestCase):
    def test_quick_is_the_same_on_every_os_and_compiles_nothing(self):
        by_name = {check.name: check for check in checks.CHECKS}
        for windows in (True, False):
            chosen = checks.select('quick', None, None, windows=windows)[0]
            self.assertEqual(chosen, ['gen', 'dup', 'lint', 'layers', 'docs'])
        with mock.patch.object(workspace, 'require', return_value='jscpd'), \
                mock.patch.object(workspace, 'jscpd_version', return_value=workspace.JSCPD_VERSION), \
                mock.patch.object(workspace, 'lint_program', return_value='lint'), \
                mock.patch.object(toolchains, 'need_yaml'):
            steps = [step for name in chosen for step in by_name[name].plan('4')]
        self.assertEqual({step.kind for step in steps}, {'test'})
        self.assertEqual({step.argv[0] for step in steps}, {config.python()})

    def test_full_is_every_check_of_this_os(self):
        chosen, left_out = checks.select('full', None, None, windows=True)
        self.assertEqual(chosen, [check.name for check in checks.CHECKS if not check.nightly])
        self.assertEqual(left_out, [])
        self.assertNotIn('host-win', checks.select('full', None, None, windows=False)[0])

    def test_only_and_skip_keep_the_run_order_and_report_the_rest(self):
        chosen, left_out = checks.select('quick', ['fw-s3', 'gen'], None, windows=True)
        self.assertEqual(chosen, ['gen', 'fw-s3'])
        self.assertIn('fw-s3-hil-app', left_out)
        chosen, left_out = checks.select('full', None, ['host-linux'], windows=True)
        self.assertNotIn('host-linux', chosen)
        self.assertEqual(left_out, ['host-linux'])

    def test_an_unknown_or_foreign_check_is_an_error(self):
        with self.assertRaises(SystemExit):
            checks.select('full', ['nope'], None)
        with self.assertRaises(SystemExit):
            checks.select('full', ['host-win'], None, windows=False)


class ParsingTest(unittest.TestCase):
    def test_warning_lines_match_what_ci_grepped(self):
        output = ('main.cpp:3:9: warning: unused variable [-Wunused-variable]\n'
                  'CMake Warning at CMakeLists.txt:4 (message):\n'
                  '[12/40] Building CXX object main.cpp.obj\n')
        self.assertEqual(runner.warning_lines(output),
                         ['main.cpp:3:9: warning: unused variable [-Wunused-variable]'])

    def test_parse_env_reads_only_what_follows_the_marker(self):
        env = toolchains.parse_env('noise=1\n--m--\nPath=C:\\a;C:\\b\nIDF_PATH=C:\\idf\nA=b=c\n', '--m--')
        self.assertEqual(env, {'PATH': 'C:\\a;C:\\b', 'IDF_PATH': 'C:\\idf', 'A': 'b=c'})


class HostWindowsToolchainTest(unittest.TestCase):
    def plan(self, version, **found):
        result = subprocess.CompletedProcess([], 0, stdout=version + '\n', stderr='')
        with mock.patch.object(Path, 'is_dir', return_value=True), windows_toolchains(**found), \
                mock.patch.object(toolchains.subprocess, 'run', return_value=result) as run, \
                mock.patch.dict(os.environ, {'PATH': 'C:/Strawberry/c/bin', 'DRIVELINK_DEPS_CACHE': 'C:/deps'}):
            steps = plans.plan_host_win('2')
            self.assertEqual(run.call_args.args[0][0], str(QT_DIRS[0] / 'g++.exe'))
            return steps

    def test_selected_qt_compiler_and_runtime_precede_runner_tools(self):
        steps = self.plan('13.1.0')
        path = steps[0].env['PATH'].split(';')
        self.assertEqual(path[:3], list(map(str, QT_DIRS)))
        self.assertEqual(steps[0].argv, ['cmake', '--preset', 'windows-mingw', '-DFETCHCONTENT_BASE_DIR=C:/deps'])
        self.assertEqual(steps[0].env['DRIVELINK_QT_LINKER'], 'BFD')
        self.assertEqual(steps[-1].title, 'installed packages')

    def test_lld_links_when_found_and_comes_last_on_path(self):
        lld = Path('C:/msys64/ucrt64/bin/ld.lld.exe')
        steps = self.plan('13.1.0', qt_lld=lld)
        self.assertEqual(steps[0].env['DRIVELINK_QT_LINKER'], 'LLD')
        path = steps[0].env['PATH'].split(';')
        self.assertEqual(path[-1], str(lld.parent))
        self.assertEqual(path[:3], list(map(str, QT_DIRS)))

    def test_ctest_jobs_is_capped_and_honors_low_jobs(self):
        self.assertEqual(toolchains.ctest_jobs('1'), '1')
        self.assertEqual(toolchains.ctest_jobs('3'), '3')
        self.assertEqual(toolchains.ctest_jobs('16'), '4')
        self.assertEqual(toolchains.ctest_jobs('16', cap=2), '2')

    def test_windows_ctest_uses_four_workers_with_parallel_build_jobs(self):
        result = subprocess.CompletedProcess([], 0, stdout='13.1.0\n', stderr='')
        with mock.patch.object(Path, 'is_dir', return_value=True), windows_toolchains(), \
                mock.patch.object(toolchains.subprocess, 'run', return_value=result):
            steps = plans.plan_host_win('16')
        self.assertEqual(steps[1].argv[-2:], ['--parallel', '16'])
        self.assertEqual(steps[2].argv[steps[2].argv.index('--parallel') + 1], '4')

    def test_other_mingw_versions_are_refused(self):
        for version in ('12.2.0', '15.1.0', ''):
            with self.subTest(version=version), self.assertRaises(config.Unavailable):
                self.plan(version)

    def test_a_missing_or_broken_compiler_reports_a_missing_prerequisite(self):
        for error in (FileNotFoundError('missing compiler'), subprocess.CalledProcessError(1, 'g++')):
            with self.subTest(error=error), \
                    mock.patch.object(Path, 'is_dir', return_value=True), windows_toolchains(), \
                    mock.patch.object(toolchains.subprocess, 'run', side_effect=error), \
                    self.assertRaises(config.Unavailable):
                plans.plan_host_win('2')


class NativeToolchainTest(unittest.TestCase):
    def linux_plan(self, plan, *options):
        with mock.patch.object(config, 'WINDOWS', False), mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need'):
            return plan(*options)

    def windows_plan(self, missing=None, options=('2',)):
        def exists(path):
            return path.name != missing

        with mock.patch.object(config, 'WINDOWS', True), windows_toolchains(), \
                mock.patch.object(workspace, 'gcc_version', return_value='16.2.0'), \
                mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(Path, 'is_file', exists), \
                mock.patch.dict(os.environ, {'PATH': 'C:/Strawberry/c/bin'}):
            return plans.plan_native(*options)

    def test_windows_ignores_strawberry_and_keeps_ucrt_runtime_first(self):
        steps = self.windows_plan()
        configure = steps[0]
        self.assertEqual(configure.argv[0], (QT_DIRS[1] / 'cmake.exe').as_posix())
        self.assertIn('-DCMAKE_C_COMPILER=' + (UCRT_BIN / 'gcc.exe').as_posix(),
                      configure.argv)
        self.assertIn('-DCMAKE_CXX_COMPILER=' + (UCRT_BIN / 'g++.exe').as_posix(),
                      configure.argv)
        self.assertIn('-DCMAKE_MAKE_PROGRAM=' + (QT_DIRS[2] / 'ninja.exe').as_posix(),
                      configure.argv)
        build = configure.argv[configure.argv.index('-B') + 1]
        self.assertEqual(build, 'firmware/test/native/build/ucrt64')
        for step in steps:
            self.assertIn(build, step.argv)
            self.assertEqual(step.env['PATH'].split(';')[0], str(UCRT_BIN))
        self.assertEqual(steps[2].argv[0], (QT_DIRS[1] / 'ctest.exe').as_posix())

    def test_missing_windows_tool_never_falls_back_to_path(self):
        for tool in ('gcc.exe', 'g++.exe', 'cmake.exe', 'ctest.exe', 'ninja.exe'):
            with self.subTest(tool=tool):
                with self.assertRaises(config.Unavailable) as error:
                    self.windows_plan(missing=tool)
                self.assertIn(tool, str(error.exception))

    def test_linux_keeps_native_tools_and_build_directory(self):
        with mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need') as need, \
                mock.patch.object(toolchains, 'find_ccache', return_value='/usr/bin/ccache'), \
                mock.patch.dict(os.environ, {'HOME': '/home/u', 'PATH': '/usr/bin'}, clear=True):
            steps = plans.plan_native('2')
        need.assert_called_once_with('cmake', 'ctest', 'ninja', 'gcc', 'g++')
        self.assertIn('firmware/test/native/build', steps[0].argv)
        for step in steps:
            self.assertEqual(step.env['CMAKE_CXX_COMPILER_LAUNCHER'], '/usr/bin/ccache')
            self.assertEqual(step.env['CCACHE_DIR'], '/home/u/.cache/drivelink/ccache')
            self.assertEqual(step.env['CCACHE_NOHASHDIR'], '1')

    def test_aux_native_builds_its_own_project_with_the_same_tools(self):
        configure = self.linux_plan(plans.plan_aux_native, '2')[0].argv
        self.assertEqual(configure[configure.index('-S') + 1], 'aux_controller/test/native')
        self.assertEqual(configure[configure.index('-B') + 1], 'aux_controller/test/native/build')

    def test_a_named_folder_is_used_as_it_is_on_both_systems(self):
        options = ('2', ['-DCMAKE_BUILD_TYPE=Debug'], 'build/debug')
        for steps in (self.windows_plan(options=options), self.linux_plan(plans.plan_native, *options),
                      self.linux_plan(plans.plan_aux_native, *options)):
            for step in steps:
                self.assertIn('build/debug', step.argv)
            self.assertIn('-DCMAKE_BUILD_TYPE=Debug', steps[0].argv)


class ArmToolchainTest(unittest.TestCase):
    def test_windows_requires_pinned_arm_toolchain_and_exact_gcc_version(self):
        with tempfile.TemporaryDirectory() as folder:
            local = Path(folder)
            arm_bin = local / 'drivelink' / 'tools' / f'arm-gnu-toolchain-{config.ARM_TOOLCHAIN_VERSION}' / 'bin'
            arm_bin.mkdir(parents=True)
            (arm_bin / 'arm-none-eabi-gcc.exe').write_bytes(b'')

            @contextlib.contextmanager
            def gcc_reports(version, path):
                proc = subprocess.CompletedProcess([], 0, stdout=version + '\n', stderr='')
                with mock.patch.object(config, 'WINDOWS', True), windows_toolchains(arm_bin=arm_bin), \
                        mock.patch.object(Path, 'is_file', return_value=True), \
                        mock.patch.object(toolchains.subprocess, 'run', return_value=proc), \
                        mock.patch.object(toolchains, 'ccache_env', side_effect=lambda env: env), \
                        mock.patch.dict(os.environ, {'LOCALAPPDATA': str(local), 'PATH': path}):
                    yield

            with gcc_reports(config.ARM_GCC_VERSION, 'C:/Strawberry/c/bin'):
                steps = plans.plan_fw_h723('4')
            path = steps[0].env['PATH'].split(';')
            self.assertEqual(path[0], str(arm_bin))
            self.assertEqual(path[1], str(QT_DIRS[1]))
            self.assertIn(f'-DCMAKE_TOOLCHAIN_FILE={(config.ROOT / "firmware/platforms/stm32/cmake/arm-none-eabi.cmake").as_posix()}',
                          steps[0].argv)
            self.assertTrue(steps[0].warning_free)
            self.assertTrue(steps[1].warning_free)

            with gcc_reports('13.2.1', ''):
                with self.assertRaisesRegex(config.Unavailable, config.ARM_GCC_VERSION):
                    toolchains.arm_toolchain_env()

    def test_aux_f411_builds_the_spi_hang_and_i2c_images_with_zero_warnings(self):
        env = {'PATH': '/opt/arm/bin'}
        with mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'arm_toolchain_env', return_value=env):
            steps = plans.plan_aux_f411('4')
        self.assertEqual([step.title for step in steps],
                         ['configure', 'build', 'configure (hang)', 'build (hang)',
                          'configure (i2c)', 'build (i2c)', 'configure (i2c_100khz)', 'build (i2c_100khz)',
                          'configure (hang, i2c)', 'build (hang, i2c)', 'packages'])
        self.assertTrue(all(step.warning_free and step.env is env for step in steps[:-1]))
        self.assertEqual(steps[0].argv[1:5], ['-S', config.AUX_F411, '-B', f'{config.AUX_F411}/build'])
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=off', steps[0].argv)
        self.assertIn('-DDRIVELINK_F411_LINK=spi', steps[0].argv)
        self.assertEqual(steps[2].argv[4], f'{config.AUX_F411}/build/startup-hang')
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=hang', steps[2].argv)
        self.assertIn('-DDRIVELINK_F411_LINK=spi', steps[2].argv)
        for index, link, folder in ((4, 'i2c', 'i2c'), (6, 'i2c_100khz', 'i2c-100khz')):
            self.assertEqual(steps[index].argv[4], f'{config.AUX_F411}/build/{folder}')
            self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=off', steps[index].argv)
            self.assertIn(f'-DDRIVELINK_F411_LINK={link}', steps[index].argv)
            self.assertEqual(steps[index + 1].argv[2], f'{config.AUX_F411}/build/{folder}')
        self.assertEqual(steps[8].argv[4], f'{config.AUX_F411}/build/startup-hang-i2c')
        self.assertIn('-DDRIVELINK_F411_BENCH_STARTUP=hang', steps[8].argv)
        self.assertIn('-DDRIVELINK_F411_LINK=i2c', steps[8].argv)

    def test_linux_requires_pinned_arm_toolchain(self):
        with mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'need') as need, \
                windows_toolchains(arm_bin=None):  # not found, also where it is installed
            with self.assertRaisesRegex(config.Unavailable, 'setup_linux.sh arm'):
                toolchains.arm_toolchain_env()
            need.assert_called_once_with('cmake', 'ninja')


class PicoSdkToolchainTest(unittest.TestCase):
    def test_windows_requires_pinned_pico_sdk_and_plans_fixture(self):
        with tempfile.TemporaryDirectory() as folder:
            local = Path(folder)
            sdk_dir = local / 'drivelink' / 'tools' / f'pico-sdk-{config.PICO_SDK_VERSION}'
            sdk_dir.mkdir(parents=True)
            major, minor, patch = config.PICO_SDK_VERSION.split('.')
            (sdk_dir / 'pico_sdk_version.cmake').write_text(
                f'set(PICO_SDK_VERSION_MAJOR {major})\n'
                f'set(PICO_SDK_VERSION_MINOR {minor})\n'
                f'set(PICO_SDK_VERSION_REVISION {patch})\n',
                encoding='utf-8',
            )
            with mock.patch.object(config, 'WINDOWS', True), windows_toolchains(pico_sdk=sdk_dir), \
                    mock.patch.object(toolchains, 'arm_toolchain_env',
                                      return_value={'PATH': 'arm', 'DRIVELINK_ARM_TOOLCHAIN_BIN': 'arm', 'LOCALAPPDATA': str(local)}), \
                    mock.patch.dict(os.environ, {'LOCALAPPDATA': str(local)}, clear=True):
                steps = plans.plan_fixture('4')
            self.assertEqual(steps[0].env['PICO_SDK_PATH'], sdk_dir.as_posix())
            self.assertEqual(steps[0].argv[:4], [(QT_DIRS[1] / 'cmake.exe').as_posix(), '-S', 'fixture', '-B'])
            self.assertTrue(steps[0].warning_free)
            self.assertTrue(steps[1].warning_free)

            (sdk_dir / 'pico_sdk_version.cmake').write_text('set(PICO_SDK_VERSION_MAJOR 1)\n', encoding='utf-8')
            with mock.patch.object(config, 'WINDOWS', True), windows_toolchains(pico_sdk=sdk_dir), \
                    mock.patch.object(toolchains, 'arm_toolchain_env', return_value={'PATH': 'arm', 'DRIVELINK_ARM_TOOLCHAIN_BIN': 'arm'}), \
                    mock.patch.dict(os.environ, {'LOCALAPPDATA': str(local)}, clear=True):
                with self.assertRaisesRegex(config.Unavailable, 'setup_windows.py pico'):
                    toolchains.pico_sdk_env()

    def test_the_version_file_must_name_all_three_pinned_parts(self):
        major, minor, patch = config.PICO_SDK_VERSION.split('.')
        lines = [f'set(PICO_SDK_VERSION_MAJOR {major})', f'set(PICO_SDK_VERSION_MINOR {minor})',
                 f'set(PICO_SDK_VERSION_REVISION {patch})']
        self.assertTrue(toolchains.pico_sdk_version_matches('\n'.join(lines)))
        for missing in range(3):
            with self.subTest(missing=missing):
                self.assertFalse(toolchains.pico_sdk_version_matches('\n'.join(lines[:missing] + lines[missing + 1:])))
        self.assertFalse(toolchains.pico_sdk_version_matches(''))


class GuideToolchainTest(unittest.TestCase):
    def test_guide_requires_node_npm_and_installed_modules(self):
        with mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need') as need, \
                mock.patch.object(toolchains, 'guide_chromium', return_value=Path('chrome')), \
                mock.patch.object(Path, 'is_dir', return_value=True), \
                mock.patch.dict(os.environ, {'GIT_CONFIG_COUNT': '1', 'GIT_CONFIG_KEY_0': 'safe.directory',
                                             'GIT_CONFIG_VALUE_0': ''}):
            steps = plans.plan_guide('2')
        need.assert_called_once_with('node', 'npm')
        self.assertEqual([step.title for step in steps], [
            'guide unit tests',
            'build Astro guide and search',
            'check the built guide',
        ])
        self.assertEqual([key for key in steps[0].env if key.startswith('GIT_CONFIG_')], [])

    def test_guide_reports_unavailable_when_node_modules_missing(self):
        with mock.patch.object(toolchains, 'need_yaml'), \
                mock.patch.object(toolchains, 'need'), \
                mock.patch.object(Path, 'is_dir', return_value=False):
            with self.assertRaisesRegex(config.Unavailable, 'run: python tools/dev.py guide setup$'):
                plans.plan_guide('2')

    def test_guide_reports_unavailable_without_chromium_with_the_doctor_fix(self):
        for windows, fix in ((True, 'python tools/dev.py guide setup$'),
                             (False, 'guide setup, and sudo sh tools/setup_linux.sh guide for its libraries$')):
            with self.subTest(windows=windows), \
                    mock.patch.object(config, 'WINDOWS', windows), \
                    mock.patch.object(toolchains, 'need_yaml'), \
                    mock.patch.object(toolchains, 'need'), \
                    mock.patch.object(toolchains, 'guide_chromium', return_value=None), \
                    mock.patch.object(Path, 'is_dir', return_value=True):
                with self.assertRaisesRegex(config.Unavailable, "Chromium .*" + fix):
                    plans.plan_guide('2')

    def test_guide_chromium_asks_playwright_for_its_browser(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            chrome = root / 'chrome'
            done = mock.Mock(returncode=0, stdout=str(chrome))
            with mock.patch.object(config, 'ROOT', root), \
                    mock.patch.object(toolchains.shutil, 'which', return_value='/usr/bin/node'), \
                    mock.patch.object(toolchains.subprocess, 'run', return_value=done) as run:
                self.assertIsNone(toolchains.guide_chromium())  # no guide/node_modules/playwright
                run.assert_not_called()
                (root / 'guide/node_modules/playwright').mkdir(parents=True)
                self.assertIsNone(toolchains.guide_chromium())  # the browser isn't there
                chrome.write_text('')
                self.assertEqual(toolchains.guide_chromium(), chrome)
                self.assertEqual(run.call_args.kwargs['cwd'], root / 'guide')
                self.assertIn('chromium.executablePath()', run.call_args.args[0][2])
                run.return_value = mock.Mock(returncode=1, stdout='')
                self.assertIsNone(toolchains.guide_chromium())
            with mock.patch.object(toolchains.shutil, 'which', return_value=None):
                self.assertIsNone(toolchains.guide_chromium())


class CommitTest(unittest.TestCase):
    """The package record needs the commit, which git can't always tell."""

    def test_only_the_packaging_plan_asks_for_the_commit(self):
        # In the ROS jobs git doesn't read the checkout: their plan must not need it.
        with mock.patch('version.commit', side_effect=ValueError('no commit')):
            self.assertNotIn('DRIVELINK_COMMIT', toolchains.version_env({'PATH': ''}))
        with mock.patch('version.commit', return_value=40 * 'a'), mock.patch.object(config, 'CI', False), \
                mock.patch.object(toolchains, 'ros_deb_docker', return_value=['docker', 'run']):
            packages = [step for step in plans.plan_ros_deb_install('4') if 'tools/package_linux.py' in step.argv]
        self.assertEqual(len(packages), 3)
        for step in packages:
            self.assertEqual(step.env['DRIVELINK_COMMIT'], 40 * 'a')
            self.assertIn('DRIVELINK_COMMIT', step.argv)


class AptRepoPlanTest(unittest.TestCase):
    def test_plan_apt_repo_passes_complete_arches_only_in_ci(self):
        for ci, env_arches, expected_tail in (
            (False, '', ['--public-key-out']),
            (True, '', ['--complete']),
            (True, 'amd64', ['--complete', 'amd64']),
            (True, 'amd64,arm64', ['--complete', 'amd64,arm64']),
        ):
            with self.subTest(ci=ci, env_arches=env_arches), \
                    mock.patch.object(config, 'CI', ci), \
                    mock.patch.object(toolchains, 'linux_probe', return_value=None), \
                    mock.patch.object(toolchains, 'need'), \
                    mock.patch.dict(os.environ, {'DRIVELINK_APT_ARCHES': env_arches} if env_arches else {}, clear=True):
                steps = plans.plan_apt_repo('4')
                build_argv = steps[0].argv
                if not ci:
                    self.assertNotIn('--complete', build_argv)
                else:
                    idx = build_argv.index('--complete')
                    self.assertEqual(build_argv[idx:], expected_tail)
