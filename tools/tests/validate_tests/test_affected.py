"""Tests for --affected path filtering, CI_JOBS, and CI workflow consistency."""
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

from ._helpers import Output
import agent_docs
import decisions
from validation import checks, ci_affected, cli, config, pathspecs


class AffectedTest(unittest.TestCase):
    """--affected: the real CHECKS, CI_JOBS, and CI_MATRICES against a scratch repo."""
    AUX_MOTOR_FILES = ('firmware/components/cascade/src/cascade.cpp',
                       'firmware/components/pid/include/pid_kernel.hpp',
                       'firmware/components/velocity_estimator/src/velocity_estimator.cpp')
    AUX_SEAM_FILES = ('firmware/components/mod_motor/include/mod_motor/hardware.hpp',
                      'firmware/components/core_os/include/core_os/types.hpp')
    FILES = ('firmware/targets/esp32s3/main/app.cpp', 'firmware/components/core/core.cpp', 'protocol/frame.h',
             'firmware/targets/esp32s3/notices/notices.json', 'firmware/targets/esp32s3/partitions.csv',
             'firmware/targets/esp32s3/main/Kconfig.projbuild',
             'firmware/components/module_catalog/src/module_types.cpp',
             'firmware/test/uart_comm/main/test_uart_comm_main.cpp',
             'protocol/defs/core.yaml', 'host/gui/main.cpp', 'host/ros/node.cpp', 'docs/development.md',
             'tools/decisions.py', 'tools/tests/test_decisions.py', 'docs/decisions/README.md',
             'guide/index.md', 'plans/status.md', '.claude/skill.md', '.github/workflows/ci.yml',
             '.claude/skills/jscpd/LICENSE', '.agents/plugins/jscpd/plugin.json',
             'tools/validate.py', 'tools/validation/config.py', 'tools/setup_linux.sh', 'tools/setup_windows.py',
             'tools/apt_repo.py', 'tools/package_fw.py', 'tools/s3_images.py', 'tools/ci.Dockerfile',
             'tools/ros.Dockerfile',
             'README.md', 'host/test/installed_packages_smoke.py',
             'aux_controller/common/src/channel_bank.cpp', 'aux_controller/test/native/test_x.cpp',
             'aux_controller/test/support/src/fake_bus.cpp', 'aux_controller/targets/esp32s3/main/app_main.cpp',
             'aux_controller/runtime/src/link_runner.cpp',
             'firmware/platforms/esp_idf/module_seams/CMakeLists.txt',
             'firmware/platforms/esp_idf/motor_hal/src/esp_motor.cpp', 'firmware/components/core/src/core.cpp',
             'firmware/components/core_os/include/core_os/clock.hpp', 'hwcaps/src/checker.cpp',
             'hwcaps/defs/boards/esp32s3_devkit.yaml',
             'firmware/platforms/stm32/boot/src/handoff.cpp',
             'firmware/targets/stm32h723/app/main.cpp',
             'firmware/targets/stm32h723/notices/notices.json',
             'tools/package_h723.py', 'firmware/components/fw_update/src/engine.cpp',
             'vendor/cmsis_core/Include/core_cm7.h', 'vendor/littlefs/lfs.c',
             'vendor/xio_fusion/Fusion/FusionAhrs.c', 'firmware/components/imu_fusion/src/orientation_filter.cpp',
             'vendor/tinyusb/src/tusb.c', 'fixture/common/src/cobs.cpp',
             'fixture/src/main.cpp', 'fixture/notices/notices.json', 'tools/bin2uf2.py',
             'tools/dup/baseline.yaml', 'host/gui/qml/Main.qml',
             'aux_controller/targets/stm32f411/src/main.cpp',
             'aux_controller/targets/stm32f411/notices/notices.json',
             'aux_controller/common/src/link_slave.cpp', 'aux_controller/runtime/stm32/src/stm32_adapters.cpp',
             'firmware/platforms/stm32/tim/src/tim_math.cpp', 'firmware/platforms/stm32/spi_v1_slave/src/slave.cpp',
             'firmware/components/mod_aux_link/include/mod_aux_link/reset_line.hpp',
             'vendor/stm32h7xx_hal_driver/Src/stm32h7xx_ll_rcc.c',
             'aux_controller/bootloader/src/updater.cpp', 'firmware/components/fw_update/src/flash.cpp',
             'tools/stamp_h723_descriptor.py',
             *AUX_MOTOR_FILES, *AUX_SEAM_FILES)
    EVERYTHING = [check.name for check in checks.CHECKS]

    @classmethod
    def setUpClass(cls):
        # One scratch repo, copied for each test: git processes are slow on Windows.
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        cls.template = Path(folder.name) / 'repo'
        cls.template.mkdir()
        cls.git_in(cls.template, 'init', '-q')
        for name in cls.FILES:
            (cls.template / name).parent.mkdir(parents=True, exist_ok=True)
            (cls.template / name).write_text('v1')
        cls.git_in(cls.template, 'add', '.')
        cls.git_in(cls.template, 'commit', '-q', '-m', 'base')
        cls.git_in(cls.template, 'tag', 'base')

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name) / 'repo'
        shutil.copytree(self.template, self.root)
        patch = mock.patch.object(config, 'ROOT', self.root)
        patch.start()
        self.addCleanup(patch.stop)

    @staticmethod
    def git_in(root, *args):
        subprocess.run(['git', '-c', 'user.name=test', '-c', 'user.email=test@example.com', *args],
                       cwd=root, check=True, capture_output=True)

    def git(self, *args):
        self.git_in(self.root, *args)

    def change(self, *names):
        for name in names:
            (self.root / name).write_text('v2')
        self.git('commit', '-q', '-am', 'change')
        selected_checks, own, reason = ci_affected.affected('base')
        return selected_checks, ci_affected.ci_jobs(selected_checks, own, pr=True), reason

    def run_cli(self, *args):
        out, err = Output(), io.StringIO()
        with mock.patch('sys.stdout', out), mock.patch('sys.stderr', err):
            code = cli.main(['--affected', *args])
        self.assertEqual(code, 0)
        return json.loads(out.getvalue()), err.getvalue()

    def running(self, jobs):
        return {job for job, on in jobs.items() if on}

    def test_plans_and_skills_select_only_the_docs_check(self):
        selected_checks, jobs, _ = self.change('plans/status.md', '.claude/skill.md')
        self.assertEqual(selected_checks, ['docs'])
        self.assertEqual(self.running(jobs), {'docs'})

    def test_a_skill_file_that_is_not_markdown_selects_the_docs_check(self):
        # The citation scan reads it, and gen doesn't cover the skills.
        for name in ('.claude/skills/jscpd/LICENSE', '.agents/plugins/jscpd/plugin.json'):
            with self.subTest(name):
                self.git('switch', '-q', '--detach', 'base')
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual(selected_checks, ['docs'])
                self.assertEqual(self.running(jobs), {'docs'})

    def test_a_file_moved_out_of_a_check_s_inputs_still_selects_it(self):
        self.git('mv', 'firmware/targets/stm32h723/app/main.cpp', 'plans/main.cpp')
        self.git('commit', '-q', '-m', 'move')
        selected_checks, own, _ = ci_affected.affected('base')
        self.assertIn('fw-h723', selected_checks)
        self.assertTrue(ci_affected.ci_jobs(selected_checks, own, pr=True)['fw-h723'])

    def test_docs_select_gen_and_the_docs_check(self):
        selected_checks, jobs, _ = self.change('docs/development.md', 'README.md')
        self.assertEqual(selected_checks, ['gen', 'docs'])
        self.assertEqual(self.running(jobs), {'native-tests', 'docs'})

    def test_the_decision_tool_selects_the_docs_check(self):
        for name in ('tools/decisions.py', 'tools/tests/test_decisions.py'):
            with self.subTest(name=name):
                selected_checks, jobs, _ = self.change(name)
                self.assertIn('docs', selected_checks)
                self.assertTrue(jobs['docs'])

    def test_the_decision_index_selects_gen_docs_and_the_guide(self):
        # The guide's generated data has a decisions section (docs.yml builds it on a PR).
        selected_checks, jobs, _ = self.change('docs/decisions/README.md')
        self.assertEqual(selected_checks, ['gen', 'docs', 'guide'])
        self.assertEqual(self.running(jobs), {'native-tests', 'docs'})

    def test_code_selects_the_duplication_gate_and_docs_do_not(self):
        # Docs, YAML definitions and vendored code (which jscpd.json ignores) don't.
        cases = {'firmware/components/core/src/core.cpp': True, 'host/gui/qml/Main.qml': True,
                 'tools/apt_repo.py': True, 'tools/dup/baseline.yaml': True, 'docs/development.md': False,
                 'hwcaps/defs/boards/esp32s3_devkit.yaml': False, 'vendor/littlefs/lfs.c': False}
        for name, selected in cases.items():
            with self.subTest(name):
                self.git('switch', '-q', '--detach', 'base')
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual('dup' in selected_checks, selected)
                self.assertEqual(jobs['dup'], selected)

    def test_firmware_app_selects_the_firmware_builds(self):
        selected_checks, jobs, _ = self.change('firmware/targets/esp32s3/main/app.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip', 'fw-s3-package'])
        # firmware-package builds and packages all three images; firmware (the
        # HIL test app) does not build the firmware app.
        self.assertEqual(self.running(jobs), {'native-tests', 'dup', 'firmware-package'})

    def test_s3_partition_table_also_selects_hil_unit(self):
        selected_checks, _, _ = self.change('firmware/targets/esp32s3/partitions.csv')
        self.assertEqual(selected_checks, ['gen', 'hil-unit', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip',
                                           'fw-s3-package'])

    def test_the_image_table_selects_every_s3_image_build(self):
        selected_checks, _, _ = self.change('tools/s3_images.py')
        # hil-unit too: bench_fw.py checks each image's settings with it; guide: its
        # download links name each image's zip.
        self.assertEqual(selected_checks, ['gen', 'hil-unit', 'dup', 'guide', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip',
                                           'fw-s3-package'])

    def test_s3_notices_select_the_package_but_not_the_app(self):
        selected_checks, _, _ = self.change('firmware/targets/esp32s3/notices/notices.json')
        self.assertEqual(selected_checks, ['gen', 'fw-s3-package'])

    def test_uart_hil_app_selects_its_build(self):
        selected_checks, _, _ = self.change('firmware/test/uart_comm/main/test_uart_comm_main.cpp')
        self.assertEqual(selected_checks, ['gen', 'hil-unit', 'dup', 'fw-s3-hil-app'])

    def test_firmware_components_reach_native_host_and_firmware(self):
        selected_checks, _, _ = self.change('firmware/components/core/core.cpp')
        for name in ('native', 'host-win', 'host-linux', 'agent', 'fw-s3', 'fw-s3-hil-app', 'fw-s3-package'):
            self.assertIn(name, selected_checks)
        self.assertNotIn('guide', selected_checks)
        self.assertNotIn('ros-deb', selected_checks)

    def test_aux_native_tests_select_only_aux_native(self):
        selected_checks, jobs, _ = self.change('aux_controller/test/native/test_x.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'aux-native'])
        self.assertEqual(self.running(jobs), {'native-tests', 'dup'})

    def test_hwcaps_changes_reach_everything_that_links_it(self):
        # Core checks pins on the hwcaps board, libdrivelink links it and the
        # ROS packages ship it; the aux native tests build it strictly.
        selected_checks, _, _ = self.change('hwcaps/src/checker.cpp')
        for name in ('native', 'aux-native', 'host-win', 'host-linux', 'agent', 'deb', 'ros', 'ros-deb',
                     'ros-deb-install', 'fw-s3', 'fw-h723'):
            self.assertIn(name, selected_checks)
        self.assertNotIn('guide', selected_checks)
        self.assertNotIn('fw-s3-hil-app', selected_checks)
        self.assertNotIn('aux-s3', selected_checks)

    def test_stm32_platform_h723_target_and_vendor_select_expected_checks(self):
        selected_checks, jobs, _ = self.change('firmware/platforms/stm32/boot/src/handoff.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'native', 'fw-h723', 'fw-h723-package', 'aux-f411'])
        self.assertTrue(jobs['native-tests'])
        self.assertTrue(jobs['fw-h723'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('firmware/targets/stm32h723/app/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'fw-h723', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('firmware/targets/stm32h723/notices/notices.json')
        self.assertEqual(selected_checks, ['gen', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('tools/package_h723.py')
        self.assertEqual(selected_checks, ['gen', 'dup', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('firmware/components/fw_update/src/engine.cpp')
        self.assertIn('fw-h723', selected_checks)
        self.assertIn('native', selected_checks)

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('vendor/cmsis_core/Include/core_cm7.h')
        self.assertEqual(selected_checks, ['gen', 'fw-h723', 'fw-h723-package', 'aux-f411'])
        self.assertTrue(jobs['fw-h723'])

        # The H7 drivers are the H723's alone.
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('vendor/stm32h7xx_hal_driver/Src/stm32h7xx_ll_rcc.c')
        self.assertEqual(selected_checks, ['gen', 'fw-h723', 'fw-h723-package'])

    def test_f411_target_selects_aux_f411_and_aux_native_in_the_fw_h723_job(self):
        # aux-native tests the F411 clock plan; the image builds in the H723's job (same toolchain).
        selected_checks, jobs, _ = self.change('aux_controller/targets/stm32f411/src/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'aux-native', 'aux-f411'])
        self.assertEqual(self.running(jobs), {'native-tests', 'dup', 'fw-h723'})

        # Its notices are not built.
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, _, _ = self.change('aux_controller/targets/stm32f411/notices/notices.json')
        self.assertNotIn('aux-f411', selected_checks)

        # module_adapters compiles the aux link's reset-line seam.
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, _, _ = self.change('firmware/components/mod_aux_link/include/mod_aux_link/reset_line.hpp')
        self.assertIn('aux-f411', selected_checks)
        self.assertIn('fw-h723', selected_checks)

        # The image links the aux link (9c): aux_common, its motor control and
        # the runtime with its STM32 adapters.
        for path in ('aux_controller/common/src/link_slave.cpp', 'aux_controller/runtime/stm32/src/stm32_adapters.cpp',
                     'aux_controller/runtime/src/link_runner.cpp', 'firmware/components/cascade/src/cascade.cpp'):
            self.git('reset', '-q', '--hard', 'base')
            selected_checks, _, _ = self.change(path)
            self.assertIn('aux-f411', selected_checks, path)

        # The bootloader (10a): its pure part has native tests and builds into the
        # F411's images, on fw_update; the app build stamps its descriptor.
        for path in ('aux_controller/bootloader/src/updater.cpp', 'firmware/components/fw_update/src/flash.cpp'):
            self.git('reset', '-q', '--hard', 'base')
            selected_checks, _, _ = self.change(path)
            self.assertIn('aux-native', selected_checks, path)
            self.assertIn('aux-f411', selected_checks, path)
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, _, _ = self.change('tools/stamp_h723_descriptor.py')
        self.assertIn('aux-f411', selected_checks)
        self.assertIn('fw-h723', selected_checks)

        # aux-native checks the F411 board limits against the TIM math.
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, _, _ = self.change('firmware/platforms/stm32/tim/src/tim_math.cpp')
        self.assertIn('aux-native', selected_checks)
        self.assertIn('native', selected_checks)

        # The SPI slave driver: its tests are native, its image the F411's.
        self.git('reset', '-q', '--hard', 'base')
        selected_checks, _, _ = self.change('firmware/platforms/stm32/spi_v1_slave/src/slave.cpp')
        self.assertIn('native', selected_checks)
        self.assertIn('aux-f411', selected_checks)

    def test_native_and_fw_h723_declare_expected_inputs(self):
        by_name = {c.name: c for c in checks.CHECKS}
        self.assertIn('firmware/platforms/stm32', by_name['native'].inputs)
        for name in ('native', 'host-win', 'host-linux', 'agent', 'ros', 'deb'):  # bus.sim runs the F411's bootloader
            self.assertIn('aux_controller/bootloader', by_name[name].inputs)
        self.assertEqual(
            by_name['fw-h723'].inputs,
            (config.FW_H723, 'firmware/platforms/stm32', 'firmware/components/core_os',
             'firmware/components/fw_update', 'firmware/components/link', 'firmware/components/rtos_util',
             'firmware/components/core', 'firmware/components/diag', 'firmware/components/mod_mock',
             'firmware/components/mod_motor', 'firmware/components/mod_servo',
             'firmware/components/mod_imu_i2c', 'firmware/components/imu_fusion',
             'firmware/components/cascade', 'firmware/components/pid',
             'firmware/components/velocity_estimator',
             'firmware/components/bus_master', 'firmware/components/mod_bus', 'firmware/components/mod_aux_link',
             'aux_controller/common', 'protocol', 'vendor', 'hwcaps', 'cmake', 'VERSION', 'tools/stamp_h723_descriptor.py',
             'tools/setup_linux.sh', *checks.VALIDATE_INPUTS, 'firmware/components/module_catalog',
             f':(exclude){config.FW_H723}/notices'),
        )
        # The package reads the same sources plus the notices and the packaging tools.
        package = by_name['fw-h723-package'].inputs
        self.assertTrue(set(by_name['fw-h723'].inputs[:-1]) <= set(package))
        self.assertNotIn(f':(exclude){config.FW_H723}/notices', package)
        for path in ('LICENSE', 'NOTICE', 'tools/package_h723.py', 'tools/package_common.py', 'tools/version.py'):
            self.assertIn(path, package)

    def test_board_files_select_the_bench_inventory_tests(self):
        # hil-unit checks the bench inventory against the S3 board's pin table.
        selected_checks, _, _ = self.change('hwcaps/defs/boards/esp32s3_devkit.yaml')
        self.assertIn('hil-unit', selected_checks)
        self.assertIn('guide', selected_checks)

    def test_kconfig_change_selects_the_handbook_generation_checks(self):
        selected_checks, jobs, _ = self.change('firmware/targets/esp32s3/main/Kconfig.projbuild')
        self.assertIn('gen', selected_checks)
        self.assertIn('guide', selected_checks)
        self.assertTrue(jobs['native-tests'])
        self.assertFalse(jobs['guide-preview'])

    def test_module_catalog_change_selects_both_physical_builds(self):
        selected_checks, jobs, _ = self.change('firmware/components/module_catalog/src/module_types.cpp')
        self.assertIn('fw-s3', selected_checks)
        self.assertIn('fw-h723', selected_checks)
        self.assertTrue(jobs['firmware-package'])
        self.assertTrue(jobs['fw-h723'])

    def test_aux_test_support_also_selects_native(self):
        # DriveLink's aux link node is tested against the aux test harness in
        # native.
        selected_checks, _, _ = self.change('aux_controller/test/support/src/fake_bus.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'native', 'aux-native'])

    def test_aux_s3_target_selects_its_build_and_aux_native(self):
        # aux-native tests the S3 board files and pure helpers.
        selected_checks, jobs, _ = self.change('aux_controller/targets/esp32s3/main/app_main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'aux-native', 'aux-s3'])
        self.assertEqual(self.running(jobs), {'native-tests', 'dup', 'aux-s3'})

    def test_firmware_hals_select_the_aux_s3_build(self):
        selected_checks, _, _ = self.change('firmware/platforms/esp_idf/motor_hal/src/esp_motor.cpp')
        self.assertIn('aux-s3', selected_checks)
        self.assertIn('fw-s3', selected_checks)

    def test_motor_control_dependencies_select_both_aux_checks(self):
        for path in self.AUX_MOTOR_FILES + self.AUX_SEAM_FILES:
            with self.subTest(path=path):
                self.git('switch', '--detach', 'base')
                selected_checks, jobs, _ = self.change(path)
                self.assertIn('aux-native', selected_checks)
                self.assertIn('aux-s3', selected_checks)
                self.assertTrue(jobs['native-tests'])
                self.assertTrue(jobs['aux-s3'])

    def test_aux_runtime_selects_both_aux_checks(self):
        # The S3 and F411 aux build the runtime; aux-native tests its pure parts.
        selected_checks, jobs, _ = self.change('aux_controller/runtime/src/link_runner.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'aux-native', 'aux-s3', 'aux-f411'])
        self.assertTrue(jobs['aux-s3'])

    def test_seam_headers_also_select_the_main_s3_build(self):
        # The runtime's SeamHal builds against the seam headers and core_os types (AUX_SEAM_FILES).
        for path in self.AUX_SEAM_FILES:
            with self.subTest(path=path):
                self.git('switch', '--detach', 'base')
                selected_checks, _, _ = self.change(path)
                self.assertIn('fw-s3', selected_checks)

    def test_seam_component_selects_the_s3_builds(self):
        selected_checks, _, _ = self.change('firmware/platforms/esp_idf/module_seams/CMakeLists.txt')
        self.assertIn('aux-s3', selected_checks)
        self.assertIn('fw-s3', selected_checks)
        self.assertNotIn('aux-native', selected_checks)

    def test_clock_header_selects_the_aux_s3_build(self):
        selected_checks, jobs, _ = self.change('firmware/components/core_os/include/core_os/clock.hpp')
        self.assertIn('aux-s3', selected_checks)
        self.assertNotIn('aux-native', selected_checks)
        self.assertTrue(jobs['aux-s3'])

    def test_other_firmware_components_skip_the_aux_s3_build(self):
        selected_checks, _, _ = self.change('firmware/components/core/src/core.cpp')
        self.assertNotIn('aux-s3', selected_checks)

    def test_aux_common_also_selects_the_checks_that_build_vdev(self):
        # vdev's bus.sim builds the aux common code (aux controller Phase 5b),
        # and the S3 and F411 aux targets and the H723's link.aux (M11) build it too.
        selected_checks, jobs, _ = self.change('aux_controller/common/src/channel_bank.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'native', 'aux-native', 'host-win', 'installer', 'host-linux',
                                           'agent', 'deb', 'apt-repo', 'ros', 'ros-jazzy', 'ros-deb-install', 'aux-s3',
                                           'fw-h723', 'fw-h723-package', 'aux-f411'])
        self.assertNotIn('fw-s3', selected_checks)
        self.assertIn('native-tests', self.running(jobs))
        self.assertIn('host-windows-tests', self.running(jobs))
        self.assertIn('aux-s3', self.running(jobs))

    def test_littlefs_vendor_update_selects_native_and_h723(self):
        selected, _, _ = self.change('vendor/littlefs/lfs.c')
        self.assertIn('native', selected)
        self.assertIn('fw-h723', selected)

    def test_the_fusion_library_and_its_component_select_what_links_the_imu(self):
        # Both main controllers, the native tests and everything that builds vdev (imu_i2c/D-53).
        for name in ('vendor/xio_fusion/Fusion/FusionAhrs.c',
                     'firmware/components/imu_fusion/src/orientation_filter.cpp'):
            with self.subTest(name):
                self.git('switch', '-q', '--detach', 'base')
                selected, _, _ = self.change(name)
                for check in ('native', 'host-win', 'installer', 'host-linux', 'agent', 'deb', 'apt-repo', 'ros',
                              'ros-deb-install', 'fw-s3', 'fw-s3-package', 'fw-h723', 'fw-h723-package'):
                    self.assertIn(check, selected)
                for check in ('aux-native', 'ros-deb', 'aux-s3', 'aux-f411', 'fixture'):
                    self.assertNotIn(check, selected)

    def test_fixture_and_vendor_tinyusb_select_expected_checks(self):
        selected_checks, jobs, _ = self.change('fixture/src/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'fixture'])
        self.assertTrue(jobs['fixture'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('fixture/common/src/cobs.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'native', 'fixture'])
        self.assertTrue(jobs['native-tests'])
        self.assertTrue(jobs['fixture'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('fixture/notices/notices.json')
        self.assertEqual(selected_checks, ['gen'])
        self.assertFalse(jobs['fixture'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('vendor/tinyusb/src/tusb.c')
        self.assertEqual(selected_checks, ['gen', 'fw-h723', 'fw-h723-package', 'aux-f411', 'fixture'])
        self.assertTrue(jobs['fw-h723'])
        self.assertTrue(jobs['fixture'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('tools/bin2uf2.py')
        self.assertEqual(selected_checks, ['gen', 'dup', 'fixture'])
        self.assertTrue(jobs['fixture'])

    def test_protocol_selects_everything_but_the_guide(self):
        selected_checks, _, _ = self.change('protocol/frame.h')
        self.assertEqual(selected_checks,
                         [name for name in self.EVERYTHING if name not in ('docs', 'guide', 'fixture')])

    def test_protocol_definitions_also_select_the_guide(self):
        selected_checks, _, _ = self.change('protocol/defs/core.yaml')
        # The definitions are YAML, which the duplication gate doesn't scan.
        self.assertEqual(selected_checks, [name for name in self.EVERYTHING if name not in ('fixture', 'dup', 'docs')])

    def test_gui_selects_the_host_builds_and_packages_only(self):
        selected_checks, jobs, _ = self.change('host/gui/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'host-win', 'installer', 'host-linux', 'deb', 'apt-repo',
                                           'ros-deb-install'])
        self.assertFalse(jobs['agent'])
        self.assertFalse(jobs['firmware'])
        self.assertFalse(jobs['firmware-package'])
        self.assertTrue(jobs['linux-install'])

    def test_ros_selects_the_ros_checks(self):
        selected_checks, _, _ = self.change('host/ros/node.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'ros', 'ros-jazzy', 'ros-deb', 'ros-deb-install'])

    def test_the_workflow_or_validate_py_or_ci_dockerfile_select_everything(self):
        for name in ('.github/workflows/ci.yml', 'tools/validate.py', 'tools/validation/config.py',
                     'tools/ci.Dockerfile'):
            with self.subTest(name):
                selected_checks, jobs, reason = self.change(name)
                self.assertEqual(selected_checks, self.EVERYTHING)
                self.assertIn('every check', reason)
                self.assertTrue(all(jobs.values()))
                result, _ = self.run_cli('base')
                self.assertEqual(result['arches'], ['amd64'])
                result_full, _ = self.run_cli('base', '--full')
                self.assertEqual(result_full['arches'], ['amd64', 'arm64'])
                self.git('reset', '-q', '--hard', 'base')

    def test_setup_linux_and_ros_dockerfile_select_their_jobs(self):
        selected_checks, jobs, _ = self.change('tools/setup_linux.sh')
        self.assertIn('native', selected_checks)
        self.assertIn('aux-native', selected_checks)
        self.assertIn('host-linux', selected_checks)
        self.assertIn('ros', selected_checks)
        self.assertIn('fw-h723', selected_checks)
        self.assertIn('fixture', selected_checks)
        for job in ('native-tests', 'host-linux-tests', 'agent', 'linux-package',
                    'linux-install', 'apt-repo', 'ros', 'ros-deb', 'apt-install',
                    'fw-h723', 'fixture'):
            self.assertTrue(jobs[job], job)
        for job in ('host-windows-tests', 'host-windows-package', 'firmware', 'guide-preview',
                    'firmware-package'):
            self.assertFalse(jobs[job], job)

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('tools/ros.Dockerfile')
        self.assertEqual(selected_checks, ['gen', 'ros', 'ros-jazzy', 'ros-deb', 'ros-deb-install'])
        self.assertTrue(jobs['ros'])
        self.assertTrue(jobs['ros-deb'])
        self.assertTrue(jobs['apt-install'])
        self.assertFalse(jobs['host-linux-tests'])
        self.assertFalse(jobs['agent'])
        self.assertFalse(jobs['firmware'])

    def test_a_job_s_own_inputs_select_it_and_its_needs(self):
        selected_checks, jobs, _ = self.change('host/test/installed_packages_smoke.py')
        self.assertNotIn('deb', selected_checks)  # the deb check excludes host/test
        self.assertTrue(jobs['linux-install'])
        self.assertTrue(jobs['linux-package'])

    def test_a_job_pulls_in_the_jobs_it_needs(self):
        selected_checks, jobs, _ = self.change('tools/package_fw.py')
        self.assertIn('guide-preview', self.running(jobs))
        self.assertTrue({'host-linux-tests', 'firmware-package', 'apt-repo',
                         'linux-package', 'ros-deb'} <= self.running(jobs))

    def test_a_guide_change_on_a_pr_leaves_the_guide_preview_to_docs_yml(self):
        selected_checks, jobs, _ = self.change('guide/index.md')
        self.assertEqual(selected_checks, ['gen', 'guide'])
        self.assertEqual(self.running(jobs), {'native-tests'})
        # Pushes, tags and workflow_dispatch (no base) and ci:full still run it.
        self.assertTrue(ci_affected.ci_jobs(selected_checks)['guide-preview'])
        result, _ = self.run_cli('base')
        self.assertFalse(result['jobs']['guide-preview'])
        result, _ = self.run_cli('base', '--full')
        self.assertTrue(all(result['jobs'].values()))
        result, _ = self.run_cli()
        self.assertTrue(all(result['jobs'].values()))

    def test_setup_windows_selects_windows_jobs(self):
        selected_checks, jobs, _ = self.change('tools/setup_windows.py')
        self.assertEqual(selected_checks, ['gen', 'dup', 'host-win', 'installer'])
        self.assertTrue(jobs['host-windows-tests'])
        self.assertTrue(jobs['host-windows-package'])

    def test_apt_repo_and_package_fw_select_guide_preview(self):
        selected_checks, jobs, _ = self.change('tools/apt_repo.py')
        self.assertIn('apt-repo', selected_checks)
        self.assertTrue(jobs['guide-preview'])

        self.git('reset', '-q', '--hard', 'base')
        selected_checks, jobs, _ = self.change('tools/package_fw.py')
        self.assertIn('fw-s3-package', selected_checks)
        self.assertTrue(jobs['firmware-package'])
        self.assertTrue(jobs['guide-preview'])

    def test_only_commits_count(self):
        (self.root / 'firmware/targets/esp32s3/main/app.cpp').write_text('uncommitted')
        self.assertEqual(ci_affected.affected('base')[0], [])

    def test_the_local_run_counts_uncommitted_and_untracked_files(self):
        (self.root / 'docs/development.md').write_text('uncommitted')
        self.assertEqual(ci_affected.affected('base', local=True)[0], ['gen', 'docs'])
        (self.root / 'aux_controller/common/src/new_file.cpp').write_text('untracked')
        self.assertIn('aux-native', ci_affected.affected('base', local=True)[0])

    def test_the_local_run_does_not_widen_to_every_check(self):
        selected_checks, _, _ = self.change('tools/validation/config.py')
        self.assertEqual(selected_checks, self.EVERYTHING)
        # gen, and dup because config.py is Python the duplication gate scans.
        self.assertEqual(ci_affected.affected('base', local=True)[0], ['gen', 'dup'])

    def test_changes_on_the_base_after_the_fork_do_not_count(self):
        self.git('checkout', '-q', '-b', 'topic')
        self.change('docs/development.md')
        self.git('checkout', '-q', '-B', 'main', 'base')
        self.change('firmware/targets/esp32s3/main/app.cpp')
        self.git('checkout', '-q', 'topic')
        self.assertEqual(ci_affected.affected('main')[0], ['gen', 'docs'])

    def test_no_revision_or_a_git_error_selects_everything(self):
        self.assertEqual(ci_affected.affected(None)[0], self.EVERYTHING)
        selected_checks, _, reason = ci_affected.affected('no-such-revision')
        self.assertEqual(selected_checks, self.EVERYTHING)
        self.assertIn('git diff failed', reason)

        for args in ((), ('no-such-revision',)):
            with self.subTest(args=args), mock.patch.object(config, 'GROUPS', True):
                result, err = self.run_cli(*args)
                self.assertEqual(result['checks'], self.EVERYTHING)
                self.assertTrue(all(result['jobs'].values()))
                self.assertEqual(result['arches'], ['amd64', 'arm64'])
                for job in ci_affected.CI_MATRICES:
                    self.assertEqual(len(result['matrices'][job]['include']), 4)
                if args:
                    self.assertIn('::warning::validate.py --affected: git diff failed', err)

    def test_the_cli_prints_one_json_line_and_filters_pr_matrices_to_amd64(self):
        self.change('firmware/targets/esp32s3/main/app.cpp')
        result, err = self.run_cli('base')
        self.assertEqual(result['checks'], ['gen', 'dup', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip', 'fw-s3-package'])
        self.assertFalse(result['jobs']['firmware'])
        self.assertTrue(result['jobs']['firmware-package'])
        self.assertFalse(result['jobs']['agent'])
        self.assertEqual(result['arches'], ['amd64'])
        for job in ci_affected.CI_MATRICES:
            cells = result['matrices'][job]['include']
            self.assertEqual(len(cells), 2)
            self.assertTrue(all(cell['arch'] == 'amd64' for cell in cells))
        self.assertIn('Affected checks', err)
        self.assertIn('CI architectures: amd64', err)

    def test_full_selects_every_check_and_job_on_every_arch(self):
        self.change('firmware/targets/esp32s3/main/app.cpp')
        result, err = self.run_cli('base', '--full')
        self.assertEqual(result['checks'], self.EVERYTHING)
        self.assertTrue(all(result['jobs'].values()))
        self.assertEqual(result['arches'], ['amd64', 'arm64'])
        for job in ci_affected.CI_MATRICES:
            cells = result['matrices'][job]['include']
            self.assertEqual(len(cells), 4)
            self.assertEqual({cell['arch'] for cell in cells}, {'amd64', 'arm64'})
        self.assertIn('CI architectures: amd64, arm64', err)
        self.assertIn('ci:full: every check', err)

    def test_full_ignores_an_untouched_branch(self):
        result, _ = self.run_cli('base', '--full')
        self.assertEqual(result['checks'], self.EVERYTHING)
        self.assertTrue(all(result['jobs'].values()))
        plain, _ = self.run_cli('base')
        self.assertFalse(any(plain['jobs'].values()))

    def test_checks_that_read_a_generator_also_read_its_shared_driver(self):
        # tools/gen and tools/hwcaps import tools/genlib (code_duplication/D-42).
        for check in checks.CHECKS:
            inputs = check.inputs or ()
            if 'tools/gen' in inputs or 'tools/hwcaps' in inputs:
                with self.subTest(check=check.name):
                    self.assertIn('tools/genlib', inputs)


class CiJobsTest(unittest.TestCase):
    """CI_JOBS and CI_MATRICES against .github/workflows/ci.yml, so they cannot drift."""
    TAG_ONLY = "startsWith(github.ref, 'refs/tags/v')"
    PROFILED_IMAGE_JOBS = {
        'native-tests', 'apt-repo', 'host-linux-tests', 'agent',
        'linux-package', 'ros', 'ros-deb', 'fw-h723', 'fixture',
    }

    @classmethod
    def setUpClass(cls):
        try:
            import yaml
        except ImportError:
            raise unittest.SkipTest('PyYAML is missing') from None
        workflow = config.ROOT / '.github/workflows/ci.yml'
        doc = yaml.safe_load(workflow.read_text(encoding='utf-8'))
        cls.on = doc.get(True) or doc.get('on') or {}
        cls.jobs = doc['jobs']
        cls.filtered = {job: spec for job, spec in cls.jobs.items()
                        if job not in ('changes', 'images-build', 'images')
                        and cls.TAG_ONLY not in str(spec.get('if', ''))}

    @staticmethod
    def needs(spec):
        needs = spec.get('needs', [])
        return [needs] if isinstance(needs, str) else list(needs)

    def validated_checks(self, spec):
        """The checks the job's steps pass to `validate.py --only`, matrix values expanded."""
        matrix = spec.get('strategy', {}).get('matrix', {})
        include = matrix.get('include', []) if isinstance(matrix, dict) else []
        found = set()
        for step in spec.get('steps', []):
            for line in str(step.get('run', '')).splitlines():
                _, sep, rest = line.partition('validate.py --only ')
                if not sep:
                    continue
                for word in rest.split():
                    if word == '${{':
                        continue
                    if word.startswith('matrix.'):
                        found.update(entry[word.removeprefix('matrix.')] for entry in include)
                    elif word != '}}':
                        found.add(word)
        return found

    def test_every_filtered_job_is_in_the_table(self):
        self.assertEqual(set(self.filtered), set(ci_affected.CI_JOBS))

    def test_needs_match_and_start_with_changes(self):
        for job, spec in self.filtered.items():
            with self.subTest(job):
                needs = set(self.needs(spec))
                self.assertIn('changes', needs)
                if job in self.PROFILED_IMAGE_JOBS:
                    self.assertIn('images', needs)
                    self.assertEqual(needs - {'changes', 'images'}, set(ci_affected.CI_JOBS[job].needs))
                else:
                    self.assertNotIn('images', needs)
                    self.assertEqual(needs - {'changes'}, set(ci_affected.CI_JOBS[job].needs))

    def test_each_job_is_gated_on_its_flag(self):
        descendants = self.PROFILED_IMAGE_JOBS | {'linux-install', 'apt-install', 'guide-preview'}
        for job, spec in self.filtered.items():
            with self.subTest(job):
                flag = f"fromJSON(needs.changes.outputs.run).jobs['{job}']"
                if job in descendants:
                    direct = [n for n in self.needs(spec) if n not in ('changes', 'images')]
                    dep_checks = ''.join(f"needs.{n}.result == 'success' && " for n in direct)
                    self.assertEqual(
                        spec.get('if'),
                        f"always() && !failure() && !cancelled() && needs.changes.result == 'success' && {dep_checks}{flag}",
                    )
                else:
                    self.assertEqual(spec.get('if'), flag)

    def test_the_table_names_the_checks_each_job_runs(self):
        for job, spec in self.filtered.items():
            with self.subTest(job):
                expected = set(ci_affected.CI_JOBS[job].checks)
                found = self.validated_checks(spec)
                if not found:  # a job that tests what a job it needs built
                    found = {name for need in ci_affected.CI_JOBS[job].needs
                             for name in ci_affected.CI_JOBS[need].checks}
                self.assertEqual(found, expected)

    def test_every_file_scanned_for_citations_selects_a_check_of_the_index(self):
        # A new or removed citation makes docs/decisions/README.md stale. docs checks the index, and
        # so does gen, through test_agent_docs. A SELECTS_ALL change runs both.
        specs = [checks.check_pathspec(c) for c in checks.CHECKS if c.name in ('gen', 'docs')]
        specs.append(ci_affected.SELECTS_ALL)
        repo, settings = agent_docs.Repo.load(config.ROOT), agent_docs.load_config(config.ROOT)
        scanned = [path for path, _ in decisions.scan_files(repo, settings)]
        self.assertTrue(scanned)
        self.assertEqual([path for path in scanned if not any(pathspecs.matches(path, spec) for spec in specs)], [])

    def test_docs_yml_checks_every_guide_input_on_prs(self):
        # On a PR the guide check doesn't select guide-preview, so docs.yml must run for its inputs.
        import yaml
        doc = yaml.safe_load((config.ROOT / '.github/workflows/docs.yml').read_text(encoding='utf-8'))
        paths = set((doc.get(True) or doc.get('on'))['pull_request']['paths'])
        guide = next(c for c in checks.CHECKS if c.name == 'guide')
        for path in guide.inputs:
            if path in checks.VALIDATE_INPUTS:  # selects every job, guide-preview included
                continue
            with self.subTest(path):
                self.assertTrue(path in paths or f'{path}/**' in paths, path)

    def test_a_job_s_own_inputs_are_what_its_steps_run(self):
        # Artifact-only inputs come from an upstream job's artifact rather than a direct invocation here.
        artifact_inputs = {('guide-preview', 'tools/package_fw.py'),
                           ('guide-preview', 'guide/screenshots.json')}  # host-linux-tests renders it
        for job, spec in ci_affected.CI_JOBS.items():
            script = '\n'.join(str(step.get('run', '')) for step in self.jobs[job]['steps'])
            for path in spec.inputs:
                with self.subTest(job=job, path=path):
                    if (job, path) not in artifact_inputs:
                        self.assertIn(path, script)
                    self.assertTrue((config.ROOT / path).is_file())

    def test_every_script_run_by_a_job_or_its_actions_selects_that_job(self):
        import yaml
        guide_inputs = next(c for c in checks.CHECKS if c.name == 'guide').inputs
        script_re = re.compile(r'(?:tools|host|firmware)/[A-Za-z0-9_./-]+\.(?:py|sh)')
        action_steps = {}
        for action_yml in (config.ROOT / '.github/actions').glob('*/action.yml'):
            doc = yaml.safe_load(action_yml.read_text(encoding='utf-8'))
            action_steps[f'./.github/actions/{action_yml.parent.name}'] = [
                (str(s.get('if', '')), set(script_re.findall(str(s.get('run', '')))))
                for s in doc.get('runs', {}).get('steps', [])
            ]

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            subprocess.run(['git', 'init', '-q'], cwd=root, check=True, capture_output=True)
            all_scripts = set()
            job_scripts = {}
            for job, spec in self.filtered.items():
                is_win_job = 'windows' in str(spec.get('runs-on', '')).lower()
                scripts = set()
                for step in spec.get('steps', []):
                    scripts.update(script_re.findall(str(step.get('run', ''))))
                    uses = str(step.get('uses', ''))
                    for cond, found in action_steps.get(uses, ()):
                        if "runner.os == 'Windows'" in cond and not is_win_job:
                            continue
                        if "runner.os != 'Windows'" in cond and is_win_job:
                            continue
                        scripts.update(found)
                job_scripts[job] = scripts
                all_scripts.update(scripts)
            for rel in sorted(all_scripts):
                (root / rel).parent.mkdir(parents=True, exist_ok=True)
                (root / rel).write_text('v1', encoding='utf-8')
            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@e', 'add', '.'],
                           cwd=root, check=True, capture_output=True)
            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@e', 'commit', '-q', '-m', 'base'],
                           cwd=root, check=True, capture_output=True)
            subprocess.run(['git', 'tag', 'base'], cwd=root, check=True, capture_output=True)

            with mock.patch.object(config, 'ROOT', root):
                for job, scripts in job_scripts.items():
                    for rel in sorted(scripts):
                        with self.subTest(job=job, script=rel):
                            (root / rel).write_text('v2', encoding='utf-8')
                            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@e',
                                            'commit', '-q', '-am', 'edit'],
                                           cwd=root, check=True, capture_output=True)
                            selected_checks, own, _ = ci_affected.affected('base')
                            jobs = ci_affected.ci_jobs(selected_checks, own)
                            self.assertTrue(jobs[job], f'changing {rel} did not select {job}')
                            pr_jobs = ci_affected.ci_jobs(selected_checks, own, pr=True)
                            if not pr_jobs[job]:
                                # Only a job its checks don't select on PRs (guide-preview),
                                # for a script docs.yml checks on the PR instead.
                                self.assertFalse(ci_affected.CI_JOBS[job].pr_checks, rel)
                                self.assertIn(rel, guide_inputs, rel)
                            subprocess.run(['git', 'reset', '-q', '--hard', 'base'],
                                           cwd=root, check=True, capture_output=True)

    def test_every_check_but_the_local_only_ones_runs_in_ci(self):
        in_ci = {name for spec in ci_affected.CI_JOBS.values() for name in spec.checks}
        self.assertEqual(in_ci, {check.name for check in checks.CHECKS}
                         - {'ros-jazzy', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip'})

    def test_firmware_matrix_drops_fw_and_release_keeps_firmware(self):
        include = self.jobs['firmware']['strategy']['matrix']['include']
        self.assertEqual([entry['check'] for entry in include], ['fw-s3-hil-app'])
        release_needs = self.needs(self.jobs['release'])
        self.assertIn('firmware', release_needs)
        self.assertIn('firmware-package', release_needs)

    def test_matrix_jobs_read_dynamic_matrices_and_apt_repo_reads_arches(self):
        for job in ci_affected.CI_MATRICES:
            with self.subTest(job=job):
                self.assertEqual(self.jobs[job]['strategy']['matrix'],
                                 f"${{{{ fromJSON(needs.changes.outputs.run).matrices['{job}'] }}}}")
        apt_steps = self.jobs['apt-repo']['steps']
        build_step = next(step for step in apt_steps if 'DRIVELINK_APT_DEBS' in step.get('env', {}))
        self.assertEqual(build_step['env']['DRIVELINK_APT_ARCHES'],
                         '${{ join(fromJSON(needs.changes.outputs.run).arches, \',\') }}')

    def test_the_changes_job_and_triggers_cover_every_pr_and_ci_full(self):
        self.assertEqual(self.on['pull_request']['types'], ['opened', 'synchronize', 'reopened', 'labeled'])
        self.assertIn('workflow_dispatch', self.on)
        self.assertIn('schedule', self.on)
        changes = self.jobs['changes']
        self.assertIn("github.event.label.name == 'ci:full'", str(changes.get('if', '')))
        raw_ci = (config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        self.assertIn("github.event.label.name != 'ci:full'", raw_ci)
        self.assertGreater(changes.get('timeout-minutes', 0), 0)
        self.assertIn('run', changes['outputs'])
        checkout = next(step for step in changes['steps'] if str(step.get('uses', '')).startswith('actions/checkout'))
        self.assertEqual(checkout['with']['fetch-depth'], 0)
        script = '\n'.join(str(step.get('run', '')) for step in changes['steps'])
        env_text = '\n'.join(str(step.get('env', '')) for step in changes['steps'])
        self.assertIn('--affected', script)
        self.assertIn('--full', script)
        self.assertIn('ci:full', env_text)
        self.assertNotIn('aux_controller', script)
        for job, spec in self.jobs.items():
            if self.TAG_ONLY in str(spec.get('if', '')) and job not in ('images-build', 'images'):
                self.assertNotIn('changes', self.needs(spec), job)
        release_needs = self.needs(self.jobs['release'])
        self.assertIn('ros', release_needs)
        self.assertIn("needs.ros.result == 'success'", str(self.jobs['release'].get('if', '')))
        self.assertIn('aux-s3', release_needs)
        self.assertIn("needs.aux-s3.result == 'success'", str(self.jobs['release'].get('if', '')))
