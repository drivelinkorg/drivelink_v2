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
import ci_result
from validation import checks, ci_affected, cli, config, pathspecs, state

EVERYTHING = [check.name for check in checks.CHECKS if not check.nightly]


def running(jobs):
    return {job for job, on in jobs.items() if on}


def selection():
    """(checks, {job: run} on a PR, reason) for the changes since `base`."""
    selected_checks, own, reason = ci_affected.affected('base')
    return selected_checks, ci_affected.ci_jobs(selected_checks, own, pr=True), reason


def run_cli(*args):
    """The JSON and the stderr of `validate.py --affected ARGS`."""
    out, err = Output(), io.StringIO()
    with mock.patch('sys.stdout', out), mock.patch('sys.stderr', err):
        code = cli.main(['--affected', *args])
    if code != 0:
        raise AssertionError(f'exit {code}: {err.getvalue()}')
    return json.loads(out.getvalue()), err.getvalue()


class AffectedTest(unittest.TestCase):
    """--affected: the real CHECKS, CI_JOBS, and CI_MATRICES on given file names, without git."""
    AUX_MOTOR_FILES = ('firmware/components/cascade/src/cascade.cpp',
                       'firmware/components/pid/include/pid_kernel.hpp',
                       'firmware/components/velocity_estimator/src/velocity_estimator.cpp')
    AUX_SEAM_FILES = ('firmware/components/mod_motor/include/mod_motor/hardware.hpp',
                      'firmware/components/os_base/include/core_os/types.hpp',
                      'firmware/components/core_os/include/core_os/hardware_open.hpp')

    def setUp(self):
        self.changed = ()
        patch = mock.patch.object(state, 'git', side_effect=self.git_diff)
        patch.start()
        self.addCleanup(patch.stop)

    def git_diff(self, *args):
        self.assertEqual(args[0], 'diff')
        return '\0'.join(self.changed).encode()

    def change(self, *names):
        """What `affected` selects when the commits since `base` touch these files."""
        self.changed = names
        return selection()

    def test_plans_and_skills_select_only_the_docs_check(self):
        selected_checks, jobs, _ = self.change('plans/status.md', '.claude/skill.md')
        self.assertEqual(selected_checks, ['docs'])
        self.assertEqual(running(jobs), {'docs'})

    def test_a_skill_file_that_is_not_markdown_selects_the_docs_check(self):
        # The citation scan reads it, and gen doesn't cover the skills. A file without a suffix can
        # be a script, which lint reads.
        for name, selected in (('.claude/skills/jscpd/LICENSE', ['lint', 'docs']),
                               ('.agents/plugins/jscpd/plugin.json', ['docs'])):
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual(selected_checks, selected)
                self.assertEqual(running(jobs), set(selected))

    def test_docs_select_gen_and_the_docs_check(self):
        selected_checks, jobs, _ = self.change('docs/bench.md', 'README.md')
        self.assertEqual(selected_checks, ['gen', 'docs'])
        self.assertEqual(running(jobs), {'native-tests', 'docs'})

    def test_tools_and_what_their_tests_read_select_the_tool_tests(self):
        for name in ('tools/phases.py', 'tools/tests/test_phases.py', 'tools/gen/model.py', 'docs/setup.md',
                     'docs/development.md', '.vscode/tasks.json', 'protocol/defs/core.yaml',
                     'host/test/bench/inventory.py', 'firmware/test/uart_comm/protocol.py', 'VERSION'):
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertIn('tools', selected_checks)
                self.assertTrue(jobs['tools-linux'] and jobs['tools-windows'])
        # The other test folders have their own check, and most changes touch none of it.
        for name in ('tools/tests/hil/test_runner.py', 'tools/tests/dup/test_dup.py', 'tools/tests/repo/code/test_code.py',
                     'firmware/components/core/src/core.cpp', 'host/gui/qml/Main.qml', 'docs/bench.md', 'README.md'):
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertNotIn('tools', selected_checks)
                self.assertFalse(jobs['tools-linux'] or jobs['tools-windows'])

    def test_a_workflow_change_reruns_what_reads_it_locally(self):
        # A pass is reused until an input changes: the tool tests read the workflows, docs their
        # decision IDs, lint all of them, and the dup tests their own workflow.
        for name, readers in (('ci.yml', {'tools', 'docs', 'lint', 'codeql'}),
                              ('dup.yml', {'tools', 'docs', 'lint', 'codeql', 'dup'})):
            with self.subTest(name):
                self.assertEqual({check.name for check in checks.CHECKS
                                  if pathspecs.matches(f'.github/workflows/{name}', checks.check_pathspec(check))}, readers)

    def test_what_reads_the_plans_and_logs_selects_the_docs_check(self):
        for name in ('tools/decisions.py', 'tools/phases.py', 'tools/hwchecks.py',
                     'plans/hardware-checks/servo-motion.md', 'tools/tests/repo/records/test_records.py'):
            with self.subTest(name=name):
                selected_checks, jobs, _ = self.change(name)
                self.assertIn('docs', selected_checks)
                self.assertTrue(jobs['docs'])

    def test_decision_logs_select_the_guide_build(self):
        # The guide's generated data has a decisions section (docs.yml builds it on a PR).
        for path in ('docs/decisions/example.md', 'plans/example/decisions.md', 'plans/example/decisions/T9b.md'):
            with self.subTest(path=path):
                selected_checks, jobs, _ = self.change(path)
                self.assertIn('guide', selected_checks)
                self.assertTrue(jobs['docs'])

    def test_code_selects_the_duplication_gate_and_docs_do_not(self):
        # Docs, YAML definitions and vendored code (which jscpd.json ignores) don't.
        cases = {'firmware/components/core/src/core.cpp': True, 'host/gui/qml/Main.qml': True,
                 'tools/apt_repo.py': True, 'tools/dup/baseline.yaml': True, 'docs/development.md': False,
                 'hwcaps/defs/boards/esp32s3_devkit.yaml': False, 'vendor/littlefs/lfs.c': False}
        for name, selected in cases.items():
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual('dup' in selected_checks, selected)
                self.assertEqual(jobs['dup'], selected)

    def test_what_lint_reads_selects_its_job_and_documents_do_not(self):
        cases = {'tools/apt_repo.py': True, 'tools/ros_check.sh': True, 'host/agent/deploy/postinst': True,
                 '.github/workflows/docs.yml': True, '.github/actions/ccache/action.yml': True,
                 'firmware/components/core/src/core.cpp': True, 'host/gui/qml/Main.qml': True, 'ruff.toml': True,
                 'tools/requirements-lint.txt': True, '.claude/skills/jscpd/run.py': True,
                 'docs/development.md': False, 'plans/status.md': False, 'vendor/littlefs/lfs.c': False,
                 'guide/src/content/docs/guide/index.mdx': False}
        for name, selected in cases.items():
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual('lint' in selected_checks, selected)
                self.assertEqual(jobs['lint'], selected)

    def test_the_firmware_and_the_layer_table_select_the_layers_check(self):
        cases = {'firmware/components/core/src/core.cpp': True, 'firmware/components/new/CMakeLists.txt': True,
                 'firmware/platforms/esp_idf/os_base/src/clock.cpp': True,
                 'firmware/platforms/stm32/tim/src/timer.cpp': True, 'firmware/targets/esp32s3/main/main.cpp': True,
                 'aux_controller/common/src/channel_bank.cpp': True, 'aux_controller/new/x.cpp': True,
                 'protocol/include/drivelink/protocol/framing.hpp': True, 'hwcaps/src/checker.cpp': True,
                 'cmake/DriveLinkVersion.cmake': True, 'tools/layers.yaml': True, 'tools/layers.py': True,
                 'tools/tests/test_layers.py': True,
                 # What the rules leave out: tests, the fixture, the host and the documents.
                 'aux_controller/test/native/test_x.cpp': False, 'firmware/test/native/tests/test_pid.cpp': False,
                 'fixture/src/main.cpp': False, 'host/vdev/src/main.cpp': False, 'tools/dup.py': False,
                 'firmware/components/core/README.md': False}
        for name, selected in cases.items():
            with self.subTest(name):
                selected_checks, jobs, _ = self.change(name)
                self.assertEqual('layers' in selected_checks, selected)
                self.assertEqual(jobs['layers'], selected)

    def test_firmware_app_selects_the_firmware_builds(self):
        selected_checks, jobs, _ = self.change('firmware/targets/esp32s3/main/app.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip',
                                           'fw-s3-package', 'fw-s3-bench', 'qemu-s3'])
        # firmware-package builds and packages the three release images, firmware
        # the bench image, and qemu-s3 runs the generic ones.
        self.assertEqual(running(jobs), {'native-tests', 'dup', 'lint', 'layers', 'firmware-package', 'firmware', 'qemu-s3'})

    def test_s3_partition_table_also_selects_hil_unit(self):
        selected_checks, _, _ = self.change('firmware/targets/esp32s3/partitions.csv')
        self.assertEqual(selected_checks, ['gen', 'tools', 'hil-unit', 'layers', 'fw-s3', 'fw-s3-r8-xip',
                                           'fw-s3-r2-xip', 'fw-s3-package', 'fw-s3-bench', 'qemu-s3'])

    def test_the_image_table_selects_every_s3_image_build(self):
        selected_checks, _, _ = self.change('tools/s3_images.py')
        # hil-unit too: bench_fw.py checks each image's settings with it; guide: its
        # download links name each image's zip. The HIL app and the aux: their build folder check.
        self.assertEqual(selected_checks, ['gen', 'tools', 'hil-unit', 'dup', 'lint', 'codeql', 'guide', 'fw-s3',
                                           'fw-s3-r8-xip', 'fw-s3-r2-xip', 'fw-s3-hil-app', 'aux-s3', 'fw-s3-package',
                                           'fw-s3-bench', 'qemu-s3'])

    def test_s3_notices_select_the_package_but_not_the_app(self):
        selected_checks, _, _ = self.change('firmware/targets/esp32s3/notices/notices.json')
        self.assertEqual(selected_checks, ['gen', 'tools', 'layers', 'aux-s3', 'fw-s3-package'])  # the aux packages carry them too

    def test_uart_hil_app_selects_its_build(self):
        selected_checks, _, _ = self.change('firmware/test/uart_comm/main/test_uart_comm_main.cpp')
        self.assertEqual(selected_checks, ['gen', 'hil-unit', 'dup', 'lint', 'fw-s3-hil-app'])

    def test_firmware_components_reach_native_host_and_firmware(self):
        selected_checks, _, _ = self.change('firmware/components/core/core.cpp')
        for name in ('native', 'host-win', 'host-linux', 'agent', 'fw-s3', 'fw-s3-hil-app', 'fw-s3-package'):
            self.assertIn(name, selected_checks)
        self.assertNotIn('guide', selected_checks)
        self.assertNotIn('ros-deb', selected_checks)

    def test_aux_native_tests_select_only_aux_native(self):
        selected_checks, jobs, _ = self.change('aux_controller/test/native/test_x.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'clang-tidy', 'aux-native'])
        self.assertEqual(running(jobs), {'native-tests', 'dup', 'lint', 'clang-tidy'})

    def test_hwcaps_changes_reach_everything_that_links_it(self):
        # Core checks pins on the hwcaps board, libdrivelink links it and the
        # ROS packages ship it; the aux native tests build it strictly.
        selected_checks, _, _ = self.change('hwcaps/src/checker.cpp')
        for name in ('native', 'aux-native', 'host-win', 'host-linux', 'agent', 'deb', 'ros', 'ros-deb',
                     'ros-deb-install', 'fw-s3', 'fw-h723', 'aux-s3', 'aux-f411'):
            self.assertIn(name, selected_checks)
        self.assertNotIn('guide', selected_checks)
        self.assertNotIn('fw-s3-hil-app', selected_checks)

    def test_stm32_platform_h723_target_and_vendor_select_expected_checks(self):
        selected_checks, jobs, _ = self.change('firmware/platforms/stm32/boot/src/handoff.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'clang-tidy', 'native', 'fw-h723',
                                           'fw-h723-package', 'aux-f411'])
        self.assertTrue(jobs['native-tests'])
        self.assertTrue(jobs['fw-h723'])

        selected_checks, jobs, _ = self.change('firmware/targets/stm32h723/app/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'clang-tidy', 'fw-h723', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        selected_checks, jobs, _ = self.change('firmware/targets/stm32h723/notices/notices.json')
        self.assertEqual(selected_checks, ['gen', 'tools', 'layers', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        selected_checks, jobs, _ = self.change('tools/package_h723.py')
        self.assertEqual(selected_checks, ['gen', 'tools', 'dup', 'lint', 'codeql', 'fw-h723-package'])
        self.assertTrue(jobs['fw-h723'])

        selected_checks, jobs, _ = self.change('firmware/components/fw_update/src/engine.cpp')
        self.assertIn('fw-h723', selected_checks)
        self.assertIn('native', selected_checks)

        selected_checks, jobs, _ = self.change('vendor/cmsis_core/Include/core_cm7.h')
        self.assertEqual(selected_checks, ['gen', 'clang-tidy', 'fw-h723', 'fw-h723-package', 'aux-f411'])
        self.assertTrue(jobs['fw-h723'])

        # The H7 drivers are the H723's alone.
        selected_checks, jobs, _ = self.change('vendor/stm32h7xx_hal_driver/Src/stm32h7xx_ll_rcc.c')
        self.assertEqual(selected_checks, ['gen', 'clang-tidy', 'fw-h723', 'fw-h723-package'])

    def test_f411_target_selects_aux_f411_and_aux_native_in_the_fw_h723_job(self):
        # aux-native tests the F411 clock plan; the image builds in the H723's job (same toolchain).
        selected_checks, jobs, _ = self.change('aux_controller/targets/stm32f411/src/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'clang-tidy', 'aux-native', 'aux-f411'])
        self.assertEqual(running(jobs), {'native-tests', 'dup', 'lint', 'layers', 'clang-tidy', 'fw-h723'})

        # Its notices go into its packages, which that check makes.
        selected_checks, _, _ = self.change('aux_controller/targets/stm32f411/notices/notices.json')
        self.assertIn('aux-f411', selected_checks)

        # module_adapters compiles the aux link's reset-line seam.
        selected_checks, _, _ = self.change('firmware/components/mod_aux_link/include/mod_aux_link/reset_line.hpp')
        self.assertIn('aux-f411', selected_checks)
        self.assertIn('fw-h723', selected_checks)

        # The image links the aux link (9c): aux_common, its motor control and
        # the runtime with its STM32 adapters.
        for path in ('aux_controller/common/src/link_slave.cpp', 'aux_controller/runtime/stm32/src/stm32_adapters.cpp',
                     'aux_controller/runtime/src/link_runner.cpp', 'firmware/components/cascade/src/cascade.cpp'):
            selected_checks, _, _ = self.change(path)
            self.assertIn('aux-f411', selected_checks, path)

        # The bootloader (10a): its pure part has native tests and builds into the
        # F411's images, on fw_update; the app build stamps its descriptor.
        for path in ('aux_controller/bootloader/src/updater.cpp', 'firmware/components/fw_update/src/flash.cpp'):
            selected_checks, _, _ = self.change(path)
            self.assertIn('aux-native', selected_checks, path)
            self.assertIn('aux-f411', selected_checks, path)
        selected_checks, _, _ = self.change('tools/stamp_h723_descriptor.py')
        self.assertIn('aux-f411', selected_checks)
        self.assertIn('fw-h723', selected_checks)

        # aux-native checks the F411 board limits against the TIM math.
        selected_checks, _, _ = self.change('firmware/platforms/stm32/tim/src/tim_math.cpp')
        self.assertIn('aux-native', selected_checks)
        self.assertIn('native', selected_checks)

        # aux-native compiles the vector table check of the STM32 bootloaders.
        for path in ('firmware/platforms/stm32/boot/src/app_vector.cpp',
                     'firmware/platforms/stm32/boot/include/stm32_boot/app_vector.hpp'):
            selected_checks, _, _ = self.change(path)
            self.assertIn('aux-native', selected_checks, path)

        # The SPI slave driver: its tests are native, its image the F411's.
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
             'firmware/components/pin_drive', 'firmware/components/os_base',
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
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'clang-tidy', 'native', 'aux-native'])

    def test_aux_s3_target_selects_its_build_and_aux_native(self):
        # aux-native tests the S3 board files and pure helpers.
        selected_checks, jobs, _ = self.change('aux_controller/targets/esp32s3/main/app_main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'aux-native', 'aux-s3'])
        self.assertEqual(running(jobs), {'native-tests', 'dup', 'lint', 'layers', 'aux-s3'})

    def test_firmware_hals_select_the_aux_s3_build(self):
        selected_checks, _, _ = self.change('firmware/platforms/esp_idf/motor_hal/src/esp_motor.cpp')
        self.assertIn('aux-s3', selected_checks)
        self.assertIn('fw-s3', selected_checks)

    def test_motor_control_dependencies_select_both_aux_checks(self):
        for path in self.AUX_MOTOR_FILES + self.AUX_SEAM_FILES:
            with self.subTest(path=path):
                selected_checks, jobs, _ = self.change(path)
                self.assertIn('aux-native', selected_checks)
                self.assertIn('aux-s3', selected_checks)
                self.assertTrue(jobs['native-tests'])
                self.assertTrue(jobs['aux-s3'])

    def test_aux_runtime_selects_both_aux_checks(self):
        # The S3 and F411 aux build the runtime; aux-native tests its pure parts.
        selected_checks, jobs, _ = self.change('aux_controller/runtime/src/link_runner.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'clang-tidy', 'aux-native', 'aux-s3', 'aux-f411'])
        self.assertTrue(jobs['aux-s3'])

    def test_seam_headers_also_select_the_main_s3_build(self):
        # The runtime's SeamHal builds against the seam headers and core_os types (AUX_SEAM_FILES).
        for path in self.AUX_SEAM_FILES:
            with self.subTest(path=path):
                selected_checks, _, _ = self.change(path)
                self.assertIn('fw-s3', selected_checks)

    def test_seam_component_selects_the_s3_builds(self):
        selected_checks, _, _ = self.change('firmware/platforms/esp_idf/module_seams/CMakeLists.txt')
        self.assertIn('aux-s3', selected_checks)
        self.assertIn('fw-s3', selected_checks)
        self.assertNotIn('aux-native', selected_checks)

    def test_clock_header_selects_the_aux_s3_build(self):
        selected_checks, jobs, _ = self.change('firmware/components/os_base/include/core_os/clock.hpp')
        self.assertIn('aux-s3', selected_checks)
        self.assertNotIn('aux-native', selected_checks)
        self.assertTrue(jobs['aux-s3'])

    def test_os_base_selects_every_image_that_links_it(self):
        # The UART HIL app and both aux images link it too.
        shared = ('fw-s3', 'fw-s3-hil-app', 'aux-s3', 'fw-s3-package')
        cases = {'firmware/components/os_base/backend/freertos/src/sync.cpp':
                 (*shared, 'native', 'fw-h723', 'aux-f411'),
                 'firmware/platforms/esp_idf/os_base/src/clock.cpp': shared,
                 'firmware/platforms/stm32/core_os/src/clock.cpp': ('native', 'fw-h723', 'aux-f411')}
        for path, names in cases.items():
            with self.subTest(path):
                selected_checks, _, _ = self.change(path)
                self.assertEqual(set(names) - set(selected_checks), set())

    def test_other_firmware_components_skip_the_aux_s3_build(self):
        selected_checks, _, _ = self.change('firmware/components/core/src/core.cpp')
        self.assertNotIn('aux-s3', selected_checks)

    def test_aux_common_also_selects_the_checks_that_build_vdev(self):
        # vdev's bus.sim builds the aux common code (aux controller Phase 5b),
        # and the S3 and F411 aux targets and the H723's link.aux (M11) build it too.
        selected_checks, jobs, _ = self.change('aux_controller/common/src/channel_bank.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'layers', 'clang-tidy', 'clang-tidy-host', 'native', 'aux-native',
                                           'host-win', 'installer', 'host-linux', 'agent', 'deb', 'apt-repo', 'ros', 'ros-jazzy', 'ros-deb-install', 'aux-s3',
                                           'fw-h723', 'fw-h723-package', 'aux-f411'])
        self.assertNotIn('fw-s3', selected_checks)
        self.assertIn('native-tests', running(jobs))
        self.assertIn('host-windows-tests', running(jobs))
        self.assertIn('aux-s3', running(jobs))

    def test_littlefs_vendor_update_selects_native_and_h723(self):
        selected, _, _ = self.change('vendor/littlefs/lfs.c')
        self.assertIn('native', selected)
        self.assertIn('fw-h723', selected)

    def test_the_fusion_library_and_its_component_select_what_links_the_imu(self):
        # Both main controllers, the native tests and everything that builds vdev (imu_i2c/D-53).
        for name in ('vendor/xio_fusion/Fusion/FusionAhrs.c',
                     'firmware/components/imu_fusion/src/orientation_filter.cpp'):
            with self.subTest(name):
                selected, _, _ = self.change(name)
                for check in ('native', 'host-win', 'installer', 'host-linux', 'agent', 'deb', 'apt-repo', 'ros',
                              'ros-deb-install', 'fw-s3', 'fw-s3-package', 'fw-h723', 'fw-h723-package'):
                    self.assertIn(check, selected)
                for check in ('aux-native', 'ros-deb', 'aux-s3', 'aux-f411', 'fixture'):
                    self.assertNotIn(check, selected)

    def test_what_the_update_library_reads_selects_its_tests_and_the_packages(self):
        # DU3 changes keys.json alone.
        for path in ('packaging/channels/keys.json', 'packaging/channels/package.schema.json', 'vendor/miniz/miniz_zip.c',
                     'vendor/monocypher/monocypher.c', 'vendor/esp_serial_flasher/src/slip.c'):
            selected_checks, _, _ = self.change(path)
            self.assertLessEqual({'host-win', 'host-linux', 'installer', 'deb', 'agent', 'clang-tidy-host'},
                                 set(selected_checks), path)
        for path in ('packaging/channels/vectors/main.json', 'tools/channel_index.py', 'tools/package_record.py'):
            selected_checks, _, _ = self.change(path)
            self.assertLessEqual({'host-win', 'host-linux'}, set(selected_checks), path)

    def test_the_shared_warnings_select_every_check_that_compiles_cpp(self):
        selected, _, _ = self.change('cmake/DriveLinkWarnings.cmake')
        self.assertEqual([name for name in EVERYTHING if name not in selected],
                         ['hil-unit', 'vscode', 'dup', 'codeql', 'docs', 'guide', 'faults'])   # faults: only what an entry names

    def test_what_the_compiler_policy_covers_selects_the_tool_tests(self):
        for name in ('host/gui/CMakeLists.txt', 'firmware/components/native.cmake', 'fixture/common/CMakeLists.txt',
                     'firmware/components/core_os/include/core_os/ota.hpp',
                     'aux_controller/runtime/include/drivelink/aux_runtime/adapters.hpp'):
            with self.subTest(name):
                self.assertIn('tools', self.change(name)[0])
        self.assertNotIn('tools', self.change('firmware/components/core/src/core.cpp')[0])

    def test_fixture_and_vendor_tinyusb_select_expected_checks(self):
        selected_checks, jobs, _ = self.change('fixture/src/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'fixture'])
        self.assertTrue(jobs['fixture'])

        selected_checks, jobs, _ = self.change('fixture/common/src/cobs.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'clang-tidy', 'native', 'fixture'])
        self.assertTrue(jobs['native-tests'])
        self.assertTrue(jobs['fixture'])

        selected_checks, jobs, _ = self.change('fixture/notices/notices.json')
        self.assertEqual(selected_checks, ['gen'])
        self.assertFalse(jobs['fixture'])

        selected_checks, jobs, _ = self.change('vendor/tinyusb/src/tusb.c')
        self.assertEqual(selected_checks, ['gen', 'clang-tidy', 'fw-h723', 'fw-h723-package', 'aux-f411', 'fixture'])
        self.assertTrue(jobs['fw-h723'])
        self.assertTrue(jobs['fixture'])

        selected_checks, jobs, _ = self.change('tools/bin2uf2.py')
        self.assertEqual(selected_checks, ['gen', 'tools', 'dup', 'lint', 'codeql', 'fixture'])
        self.assertTrue(jobs['fixture'])

    def test_protocol_selects_everything_but_the_guide(self):
        selected_checks, _, _ = self.change('protocol/frame.h')
        self.assertEqual(selected_checks,
                         [name for name in EVERYTHING if name not in ('tools', 'vscode', 'codeql', 'docs', 'guide', 'fixture', 'faults')])

    def test_protocol_definitions_also_select_the_guide(self):
        selected_checks, _, _ = self.change('protocol/defs/core.yaml')
        # The definitions are YAML, which the duplication gate doesn't scan.
        self.assertEqual(selected_checks, [name for name in EVERYTHING if name not in ('fixture', 'vscode', 'dup', 'codeql', 'docs', 'faults')])

    def test_gui_selects_the_host_builds_and_packages_only(self):
        selected_checks, jobs, _ = self.change('host/gui/main.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'clang-tidy-host', 'host-win', 'installer', 'host-linux',
                                           'deb', 'apt-repo', 'ros-deb-install'])
        self.assertFalse(jobs['agent'])
        self.assertFalse(jobs['firmware'])
        self.assertFalse(jobs['firmware-package'])
        self.assertTrue(jobs['linux-install'])

    def test_ros_selects_the_ros_checks(self):
        selected_checks, _, _ = self.change('host/ros/node.cpp')
        self.assertEqual(selected_checks, ['gen', 'dup', 'lint', 'clang-tidy-ros', 'ros', 'ros-jazzy', 'ros-deb',
                                           'ros-deb-install'])

    def test_the_workflow_or_validate_py_or_ci_dockerfile_select_everything(self):
        for name in ('.github/workflows/ci.yml', 'tools/validate.py', 'tools/validation/config.py',
                     'tools/ci.Dockerfile'):
            with self.subTest(name):
                selected_checks, jobs, reason = self.change(name)
                self.assertEqual(selected_checks, EVERYTHING)
                self.assertIn('every check', reason)
                self.assertTrue(all(jobs.values()))
                result, _ = run_cli('base')
                self.assertEqual(result['arches'], ['amd64'])
                result_full, _ = run_cli('base', '--full')
                self.assertEqual(result_full['arches'], ['amd64', 'arm64'])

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
                    'fw-h723', 'fixture',
                    'qemu-s3', 'firmware', 'firmware-package'):  # qemu-s3 builds the CLI, and runs the images of the others
            self.assertTrue(jobs[job], job)
        for job in ('host-windows-tests', 'host-windows-package', 'guide-preview'):
            self.assertFalse(jobs[job], job)

        selected_checks, jobs, _ = self.change('tools/ros.Dockerfile')
        self.assertEqual(selected_checks, ['gen', 'tools', 'lint', 'ros', 'ros-jazzy', 'ros-deb', 'ros-deb-install'])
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
        self.assertFalse(jobs['host-windows-package'])

        selected_checks, jobs, _ = self.change('host/test/installed_gui_smoke.py')
        self.assertNotIn('installer', selected_checks)
        self.assertTrue(jobs['linux-install'])
        self.assertTrue(jobs['host-windows-package'])

    def test_a_job_pulls_in_the_jobs_it_needs(self):
        selected_checks, jobs, _ = self.change('tools/package_fw.py')
        self.assertIn('guide-preview', running(jobs))
        self.assertTrue({'host-linux-tests', 'firmware-package', 'apt-repo',
                         'linux-package', 'ros-deb'} <= running(jobs))

    def test_a_draft_runs_the_quick_jobs_only(self):
        # ci_gate/D-6. A draft job's needs run on a draft too, so none of them is left out.
        everything = ci_affected.ci_jobs(EVERYTHING, pr=True, draft=True)
        self.assertEqual(running(everything), {
            'native-tests', 'docs', 'dup', 'lint', 'codeql', 'layers', 'hil-unit', 'vscode', 'tools-linux', 'tools-windows', 'host-linux-tests', 'agent',
            'firmware', 'firmware-package', 'qemu-s3', 'aux-s3', 'fw-h723', 'fixture', 'clang-tidy',
            'clang-tidy-host', 'clang-tidy-ros', 'faults'})
        for job, spec in ci_affected.CI_JOBS.items():
            if spec.draft:
                with self.subTest(job):
                    self.assertTrue(all(ci_affected.CI_JOBS[need].draft for need in spec.needs))
        # Only what the change touches, as on a ready PR.
        self.assertEqual(running(ci_affected.ci_jobs(['docs', 'host-win'], pr=True, draft=True)), {'docs'})
        self.assertEqual(running(ci_affected.ci_jobs([], ['linux-install'], pr=True, draft=True)), set())

    def test_a_guide_change_on_a_pr_leaves_the_guide_preview_to_docs_yml(self):
        selected_checks, jobs, _ = self.change('guide/index.md')
        self.assertEqual(selected_checks, ['gen', 'guide'])
        self.assertEqual(running(jobs), {'native-tests'})
        # Pushes, tags and workflow_dispatch (no base) and ci:full still run it.
        self.assertTrue(ci_affected.ci_jobs(selected_checks)['guide-preview'])
        result, _ = run_cli('base')
        self.assertFalse(result['jobs']['guide-preview'])
        result, _ = run_cli('base', '--full')
        self.assertTrue(all(result['jobs'].values()))
        result, _ = run_cli()
        self.assertTrue(all(result['jobs'].values()))

    def test_setup_windows_selects_windows_jobs(self):
        selected_checks, jobs, _ = self.change('tools/setup_windows.py')
        self.assertEqual(selected_checks, ['gen', 'tools', 'dup', 'lint', 'codeql', 'host-win', 'installer'])
        self.assertTrue(jobs['host-windows-tests'])
        self.assertTrue(jobs['host-windows-package'])

    def test_apt_repo_and_package_fw_select_guide_preview(self):
        selected_checks, jobs, _ = self.change('tools/apt_repo.py')
        self.assertIn('apt-repo', selected_checks)
        self.assertTrue(jobs['guide-preview'])

        selected_checks, jobs, _ = self.change('tools/package_fw.py')
        self.assertIn('fw-s3-package', selected_checks)
        self.assertTrue(jobs['firmware-package'])
        self.assertTrue(jobs['guide-preview'])

    def test_checks_that_read_a_generator_also_read_its_shared_driver(self):
        # tools/gen and tools/hwcaps import tools/genlib (code_duplication/D-42).
        for check in checks.CHECKS:
            inputs = check.inputs or ()
            if 'tools/gen' in inputs or 'tools/hwcaps' in inputs:
                with self.subTest(check=check.name):
                    self.assertIn('tools/genlib', inputs)


class AffectedGitTest(unittest.TestCase):
    """--affected against a scratch repository: what git reports as changed."""
    FILES = ('firmware/targets/esp32s3/main/app.cpp', 'firmware/targets/stm32h723/app/main.cpp', 'docs/bench.md',
             'plans/status.md', 'tools/validation/config.py', 'aux_controller/common/src/channel_bank.cpp')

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
        return selection()

    def test_a_file_moved_out_of_a_check_s_inputs_still_selects_it(self):
        self.git('mv', 'firmware/targets/stm32h723/app/main.cpp', 'plans/main.cpp')
        self.git('commit', '-q', '-m', 'move')
        selected_checks, own, _ = ci_affected.affected('base')
        self.assertIn('fw-h723', selected_checks)
        self.assertTrue(ci_affected.ci_jobs(selected_checks, own, pr=True)['fw-h723'])

    def test_only_commits_count(self):
        (self.root / 'firmware/targets/esp32s3/main/app.cpp').write_text('uncommitted')
        self.assertEqual(ci_affected.affected('base')[0], [])

    def test_the_local_run_counts_uncommitted_and_untracked_files(self):
        (self.root / 'docs/bench.md').write_text('uncommitted')
        self.assertEqual(ci_affected.affected('base', local=True)[0], ['gen', 'docs'])
        (self.root / 'aux_controller/common/src/new_file.cpp').write_text('untracked')
        self.assertIn('aux-native', ci_affected.affected('base', local=True)[0])

    def test_the_local_run_does_not_widen_to_every_check(self):
        selected_checks, _, _ = self.change('tools/validation/config.py')
        self.assertEqual(selected_checks, EVERYTHING)
        # gen, the validator's tests, and dup because config.py is Python the duplication gate scans.
        self.assertEqual(ci_affected.affected('base', local=True)[0], ['gen', 'tools', 'dup', 'lint', 'codeql'])

    def test_changes_on_the_base_after_the_fork_do_not_count(self):
        self.git('checkout', '-q', '-b', 'topic')
        self.change('docs/bench.md')
        self.git('checkout', '-q', '-B', 'main', 'base')
        self.change('firmware/targets/esp32s3/main/app.cpp')
        self.git('checkout', '-q', 'topic')
        self.assertEqual(ci_affected.affected('main')[0], ['gen', 'docs'])

    def test_no_revision_or_a_git_error_selects_everything(self):
        self.assertEqual(ci_affected.affected(None)[0], EVERYTHING)
        selected_checks, _, reason = ci_affected.affected('no-such-revision')
        self.assertEqual(selected_checks, EVERYTHING)
        self.assertIn('git diff failed', reason)

        for args in ((), ('no-such-revision',)):
            with self.subTest(args=args), mock.patch.object(config, 'GROUPS', True):
                result, err = run_cli(*args)
                self.assertEqual(result['checks'], EVERYTHING)
                self.assertTrue(all(result['jobs'].values()))
                self.assertEqual(result['arches'], ['amd64', 'arm64'])
                for job in ci_affected.CI_MATRICES:
                    self.assertEqual(len(result['matrices'][job]['include']), 4)
                if args:
                    self.assertIn('::warning::validate.py --affected: git diff failed', err)

    def test_the_cli_prints_one_json_line_and_filters_pr_matrices_to_amd64(self):
        self.change('firmware/targets/esp32s3/main/app.cpp')
        result, err = run_cli('base')
        self.assertEqual(result['checks'], ['gen', 'dup', 'lint', 'layers', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip',
                                           'fw-s3-package', 'fw-s3-bench', 'qemu-s3'])
        self.assertFalse(result['jobs']['aux-s3'])
        self.assertTrue(result['jobs']['firmware-package'])
        self.assertFalse(result['jobs']['agent'])
        self.assertEqual(result['arches'], ['amd64'])
        for job in ci_affected.CI_MATRICES:
            cells = result['matrices'][job]['include']
            self.assertEqual(len(cells), 2)
            self.assertTrue(all(cell['arch'] == 'amd64' for cell in cells))
        self.assertIn('Affected checks', err)
        self.assertIn('CI architectures: amd64', err)

    def test_draft_is_in_the_selection_and_gives_way_to_full_and_errors(self):
        self.change('aux_controller/common/src/channel_bank.cpp')
        ready, _ = run_cli('base')
        draft, err = run_cli('base', '--draft')
        self.assertIs(ready['draft'], False)
        self.assertIs(draft['draft'], True)
        self.assertEqual(draft['checks'], ready['checks'])
        self.assertEqual(running(ready['jobs']) - running(draft['jobs']),
                         {job for job in running(ready['jobs']) if not ci_affected.CI_JOBS[job].draft})
        self.assertIn('host-windows-tests', running(ready['jobs']))
        self.assertIn('host-linux-tests', running(draft['jobs']))
        self.assertIn('ci:affected', err)
        for args in (('base', '--full', '--draft'), ('missing', '--draft')):
            result, _ = run_cli(*args)
            self.assertIs(result['draft'], False, args)
            self.assertTrue(all(result['jobs'].values()), args)

    def test_full_selects_every_check_and_job_on_every_arch(self):
        self.change('firmware/targets/esp32s3/main/app.cpp')
        result, err = run_cli('base', '--full')
        self.assertEqual(result['checks'], EVERYTHING)
        self.assertTrue(all(result['jobs'].values()))
        self.assertEqual(result['arches'], ['amd64', 'arm64'])
        for job in ci_affected.CI_MATRICES:
            cells = result['matrices'][job]['include']
            self.assertEqual(len(cells), 4)
            self.assertEqual({cell['arch'] for cell in cells}, {'amd64', 'arm64'})
        self.assertIn('CI architectures: amd64, arm64', err)
        self.assertIn('ci:full: every check', err)

    def test_full_ignores_an_untouched_branch(self):
        result, _ = run_cli('base', '--full')
        self.assertEqual(result['checks'], EVERYTHING)
        self.assertTrue(all(result['jobs'].values()))
        plain, _ = run_cli('base')
        self.assertFalse(any(plain['jobs'].values()))


class CiJobsTest(unittest.TestCase):
    """CI_JOBS and CI_MATRICES against .github/workflows/ci.yml, so they cannot drift."""
    TAG_ONLY = "startsWith(github.ref, 'refs/tags/v')"
    # A label without the prefix `ci:` starts no CI.
    OTHER_LABEL = "github.event.action == 'labeled' && !startsWith(github.event.label.name, 'ci:')"
    PROFILED_IMAGE_JOBS = {
        'native-tests', 'apt-repo', 'host-linux-tests', 'agent',
        'linux-package', 'ros', 'ros-deb', 'fw-h723', 'fixture', 'clang-tidy',
        'clang-tidy-host', 'clang-tidy-ros', 'faults',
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
        cls.concurrency = doc['concurrency']
        cls.filtered = {job: spec for job, spec in cls.jobs.items()
                        if job not in ('changes', 'images-build', 'images', 'ci-passed', 'main-issue')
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
                path = path.removeprefix(':(glob)')
                self.assertTrue(path in paths or f'{path}/**' in paths, path)

    def test_a_job_s_own_inputs_are_what_its_steps_run(self):
        # Artifact-only inputs come from an upstream job's artifact rather than a direct invocation here.
        artifact_inputs = {('guide-preview', 'tools/package_fw.py'),
                           ('guide-preview', 'guide/screenshots.json')}  # host-linux-tests renders it
        # A module that a script of the job imports, itself or through another module: the script and the importer.
        smoke = 'host/test/installed_gui_smoke.py'
        imported = {'host/test/sim_package.py': (smoke, smoke),
                    'host/test/ota_fixture.py': (smoke, 'host/test/sim_package.py'),
                    'host/test/app_installation.py': ('host/test/app_release_smoke.py',) * 2,
                    **{f'tools/{name}.py': ('host/test/ubuntu_update_smoke.py',) * 2 for name in ('channel_index', 'ed25519', 'package_record')}}
        for job, spec in ci_affected.CI_JOBS.items():
            script = '\n'.join(str(step.get('run', '')) for step in self.jobs[job]['steps'])
            for path in spec.inputs:
                with self.subTest(job=job, path=path):
                    if path in imported:
                        run, importer = imported[path]
                        self.assertIn(run, script)
                        self.assertRegex((config.ROOT / importer).read_text(encoding='utf-8'),
                                         rf'(?m)^(from {Path(path).stem} import|import {Path(path).stem}$)')
                    elif (job, path) not in artifact_inputs:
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
            for rel in sorted(scripts):
                with self.subTest(job=job, script=rel), \
                        mock.patch.object(state, 'git', return_value=rel.encode()):
                    selected_checks, own, _ = ci_affected.affected('base')
                    jobs = ci_affected.ci_jobs(selected_checks, own)
                    self.assertTrue(jobs[job], f'changing {rel} did not select {job}')
                    pr_jobs = ci_affected.ci_jobs(selected_checks, own, pr=True)
                    if not pr_jobs[job]:
                        # Only a job its checks don't select on PRs (guide-preview),
                        # for a script docs.yml checks on the PR instead.
                        self.assertFalse(ci_affected.CI_JOBS[job].pr_checks, rel)
                        self.assertIn(rel, guide_inputs, rel)

    def test_every_check_but_the_local_only_ones_runs_in_ci(self):
        in_ci = {name for spec in ci_affected.CI_JOBS.values() for name in spec.checks}
        self.assertEqual(in_ci, set(EVERYTHING)
                         - {'ros-jazzy', 'fw-s3', 'fw-s3-r8-xip', 'fw-s3-r2-xip'})

    def test_the_firmware_matrix_leaves_the_release_images_to_firmware_package(self):
        include = self.jobs['firmware']['strategy']['matrix']['include']
        self.assertEqual([entry['check'] for entry in include], ['fw-s3-hil-app', 'fw-s3-bench'])

    def test_matrix_jobs_read_dynamic_matrices_and_apt_repo_reads_arches(self):
        for job in ci_affected.CI_MATRICES:
            with self.subTest(job=job):
                self.assertEqual(self.jobs[job]['strategy']['matrix'],
                                 f"${{{{ fromJSON(needs.changes.outputs.run).matrices['{job}'] }}}}")
        apt_steps = self.jobs['apt-repo']['steps']
        build_step = next(step for step in apt_steps if 'DRIVELINK_APT_DEBS' in step.get('env', {}))
        self.assertEqual(build_step['env']['DRIVELINK_APT_ARCHES'],
                         '${{ join(fromJSON(needs.changes.outputs.run).arches, \',\') }}')

    def test_ci_passed_waits_for_every_job_and_runs_whatever_they_did(self):
        gate = self.jobs['ci-passed']
        self.assertEqual(set(self.needs(gate)), {'changes', 'images-build', 'images', *ci_affected.CI_JOBS})
        draft = ("github.event.pull_request.draft && !contains(github.event.pull_request.labels.*.name, 'ci:affected') "
                 "&& !contains(github.event.pull_request.labels.*.name, 'ci:full')")
        self.assertEqual(gate['if'], 'always()')  # GitHub counts a skipped required check as passed
        [check] = [step for step in gate['steps'] if 'ci_result.py gate' in str(step.get('run', ''))]
        self.assertEqual(check['if'], f'${{{{ !({self.OTHER_LABEL}) }}}}')
        self.assertEqual(check['env'], {'NEEDS': '${{ toJSON(needs) }}', 'SELECTED': '${{ needs.changes.outputs.run }}',
                                        'DRAFT': f'${{{{ {draft} }}}}'})
        # Only a run that checked everything has the name that a merge requires.
        self.assertEqual(gate['name'], (
            f"${{{{ {self.OTHER_LABEL} && 'No CI for this label' || {draft} && 'Draft checks' "
            "|| github.event_name == 'pull_request' && github.event.pull_request.base.ref != 'main' "
            f"&& 'Checks passed, base is not main' || '{ci_result.GATE}' }}}}"))

    def test_a_release_needs_every_check_job_to_pass(self):
        release = self.jobs['release']
        self.assertEqual(set(self.needs(release)), {*ci_affected.CI_JOBS, 'release-guide'})
        for job in ci_affected.CI_JOBS:  # a job that was skipped must not count as passed
            self.assertIn(f"needs.{job}.result == 'success'", release['if'])
        self.assertIn(self.TAG_ONLY, release['if'])

    def test_the_issue_for_a_red_main_follows_every_run_of_main(self):
        job = self.jobs['main-issue']
        self.assertEqual(self.needs(job), ['ci-passed'])
        self.assertEqual(job['if'], "always() && !cancelled() && github.ref == 'refs/heads/main'")
        self.assertEqual(job['permissions'], {'contents': 'read', 'actions': 'read', 'issues': 'write'})

    def test_only_a_draft_goes_without_the_guide_screenshots(self):
        steps = self.jobs['host-linux-tests']['steps']
        found = [step for step in steps if 'guide-screenshots' in str(step.get('run', '')) + str(step.get('with', ''))]
        self.assertEqual([step.get('if') for step in found],
                         ['${{ !fromJSON(needs.changes.outputs.run).draft }}'] * 2)
        for job, spec in self.jobs.items():  # who downloads them never runs on a draft
            if job in ci_affected.CI_JOBS and job != 'host-linux-tests' and 'guide-screenshots' in str(spec):
                self.assertFalse(ci_affected.CI_JOBS[job].draft, job)

    def test_the_changes_job_and_triggers_cover_every_pr_and_ci_full(self):
        self.assertEqual(self.on['pull_request']['types'], ['opened', 'synchronize', 'reopened', 'ready_for_review', 'labeled'])
        self.assertIn('workflow_dispatch', self.on)
        self.assertIn('schedule', self.on)
        changes = self.jobs['changes']
        self.assertEqual(changes['if'], f'${{{{ !({self.OTHER_LABEL}) }}}}')
        # Another label must not cancel the PR's run.
        self.assertTrue(self.concurrency['group'].startswith(f"${{{{ {self.OTHER_LABEL} && format('ci-noop-"))
        self.assertGreater(changes.get('timeout-minutes', 0), 0)
        self.assertIn('run', changes['outputs'])
        checkout = next(step for step in changes['steps'] if str(step.get('uses', '')).startswith('actions/checkout'))
        self.assertEqual(checkout['with']['fetch-depth'], 0)
        script = '\n'.join(str(step.get('run', '')) for step in changes['steps'])
        env_text = '\n'.join(str(step.get('env', '')) for step in changes['steps'])
        self.assertIn('--affected', script)
        self.assertIn('--full', script)
        self.assertIn('ci:full', env_text)
        self.assertIn('--draft', script)
        self.assertIn('ci:affected', env_text)
        self.assertNotIn('aux_controller', script)
        for job, spec in self.jobs.items():
            if self.TAG_ONLY in str(spec.get('if', '')) and job not in ('images-build', 'images'):
                self.assertNotIn('changes', self.needs(spec), job)
