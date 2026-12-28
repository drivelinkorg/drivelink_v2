"""The rules from changed paths to cases (hw_tests/D-72, hw_tests/D-85)."""
import subprocess
import unittest
from unittest.mock import patch

from runner_fakes import real_cases  # first: it puts tools/ on the path
from hil import ROOT
from hilrun import changed
from hilrun.changed import UNWIRED_GROUPS, select_changed

H723 = 'h723'
EVERY_GROUP = (*UNWIRED_GROUPS[:7], 'recovery', 'measured', *UNWIRED_GROUPS[7:])
NORMAL, BENCH, APP = ('normal',), ('normal', 'bench'), ('normal', 'bench', 'hil-app')
FALLBACK = 'test_hardware_smoke or test_conformance'


def chosen(*files, kind='esp32s3'):
    """(groups, images, generic, -k terms) that a change of `files` selects, or None."""
    found = select_changed('origin/main', files=files, kind=kind).selection
    return found and (found.groups, found.images, bool(found.generic), found.only)


class S3Tests(unittest.TestCase):
    def check(self, paths, images, only=None, *, generic=False, groups=UNWIRED_GROUPS):
        for path in paths:
            with self.subTest(path=path):
                self.assertEqual(chosen(path), (groups, images, generic, only))

    def test_a_module_selects_its_cases(self):
        self.check(['firmware/components/mod_servo/src/servo_pwm.cpp'], NORMAL, f'test_servo or {FALLBACK}')
        self.check(['firmware/components/mod_motor/src/pwm_dir.cpp', 'firmware/platforms/esp_idf/motor_hal/src/esp_motor.cpp',
                    'firmware/platforms/esp_idf/module_adapters_idf/src/motor_hw_idf.cpp'], BENCH, f'test_motor or {FALLBACK}')
        self.check(['firmware/components/mod_imu_i2c/src/module.cpp', 'vendor/xio_fusion/Fusion/FusionAhrs.c',
                    'firmware/components/imu_fusion/src/orientation_filter.cpp'], NORMAL, f'test_imu or {FALLBACK}')
        self.check(['firmware/platforms/esp_idf/bus_master_idf/src/i2c.cpp',
                    'firmware/components/mod_bus/include/mod_bus/i2c_ports.hpp', 'firmware/components/mod_bus/src/bus_i2c.cpp'],
                   NORMAL, f'test_aux or test_imu or {FALLBACK}')
        self.check(['firmware/components/mod_aux_link/src/engine.cpp'], NORMAL, f'test_aux or {FALLBACK}')
        self.assertIn('test_conformance', chosen('firmware/components/mod_mock/src/modules.cpp')[3])
        self.assertEqual(select_changed('x', files=['firmware/components/mod_aux_link/src/engine.cpp']).notes,
                         [changed.WIRED_AUX_NOTE])

    def test_what_runs_under_every_case_selects_all_unwired_ones(self):
        self.check(['protocol/defs/actuator.servo_pwm.yaml', 'host/test/hil/_conformance.py', 'host/test/bench/layout.py',
                    'tools/hil.py', 'tools/hilrun/selection.py', 'host/test/aux_bus_bench.py',
                    'firmware/targets/esp32s3/main/main.cpp', 'firmware/targets/esp32s3/CMakeLists.txt',
                    'firmware/components/core/src/loop.cpp', 'firmware/targets/esp32s3/sdkconfig.bench',
                    'firmware/targets/esp32s3/sdkconfig.debug'], BENCH)
        self.check(['firmware/components/new_widget/src/widget.cpp', 'host/test/new_helper.py'], NORMAL)

    def test_the_link_selects_everything_and_the_uart_campaign_alone_its_cases(self):
        self.check(['firmware/test/uart_comm/pytest_uart_comm.py', 'firmware/components/link/src/link.cpp',
                    'firmware/platforms/esp_idf/uart_comm/src/uart_transport.cpp',
                    'firmware/components/rtos_util/include/rtos_sync.hpp',
                    'firmware/components/rtos_util/backend/freertos/src/rtos_sync.cpp',
                    'firmware/platforms/esp_idf/rtos_util/src/task_platform.cpp',
                    'firmware/components/os_base/include/core_os/clock.hpp',
                    'firmware/components/os_base/backend/freertos/src/sync.cpp',
                    'firmware/platforms/esp_idf/os_base/src/clock.cpp'], APP, generic=True, groups=EVERY_GROUP)
        self.check(['host/test/hil/test_uart_comm.py'], APP, 'test_uart_comm', generic=True, groups=EVERY_GROUP)

    def test_a_smoke_selects_the_cases_that_import_it(self):
        self.check(['host/test/servo_smoke.py'], NORMAL, 'test_servo')
        self.check(['host/test/motor_smoke.py'], BENCH, 'test_motor or test_aux or test_capture or test_servo or test_testgen')

    def test_several_paths_join_their_images_and_terms(self):
        servo = 'firmware/components/mod_servo/src/servo_pwm.cpp'
        self.assertEqual(chosen(servo, 'firmware/components/mod_motor/src/pwm_dir.cpp'),
                         (UNWIRED_GROUPS, BENCH, False, f'test_motor or {FALLBACK} or test_servo'))
        self.assertEqual(chosen(servo, 'firmware/components/core/src/loop.cpp'), (UNWIRED_GROUPS, BENCH, False, None))
        self.assertEqual(chosen(servo, 'firmware/targets/esp32s3/partitions.csv'), (UNWIRED_GROUPS, BENCH, True, None))

    def test_the_fixture_selects_the_measured_cases_and_with_anything_else_all(self):
        self.check(['fixture/src/capture_hw.cpp', 'fixture/src/quad_hw.cpp', 'host/test/bench/fixture.py',
                    'host/test/hil/_fixture_checks.py'], BENCH, groups=('measured',))
        self.assertEqual(chosen('fixture/src/capture_hw.cpp', 'host/test/testgen_smoke.py'), (EVERY_GROUP, APP, True, None))

    def test_paths_that_differ_between_the_images_also_run_on_generic(self):
        core = 'firmware/components/core/'
        self.check(['firmware/targets/esp32s3/sdkconfig.defaults', 'firmware/targets/esp32s3/sdkconfig.r8-xip',
                    'firmware/targets/esp32s3/sdkconfig.r2-xip', 'firmware/targets/esp32s3/partitions.csv',
                    'firmware/targets/esp32s3/main/app_descriptor.cpp', 'firmware/targets/esp32s3/main/Kconfig.projbuild',
                    'firmware/platforms/esp_idf/core_os/src/core_os_idf.cpp',
                    'firmware/platforms/esp_idf/core_os/src/device_identity.cpp',
                    'firmware/components/core_os/include/core_os/memory.hpp',
                    'firmware/components/core_os/include/core_os/capture_memory.hpp',
                    *(core + name for name in (
                        'src/boot.cpp', 'src/core.cpp', 'include/core/core_config.hpp', 'src/link_settings.cpp',
                        'src/layout_validation.cpp', 'src/pending_layout.cpp', 'src/command_service.cpp',
                        'src/command_system.cpp', 'src/command_layout.cpp', 'src/command_groups.cpp',
                        'src/command_describe.cpp', 'priv_include/command_helpers.hpp')),
                    'tools/bench_fw.py', 'tools/s3_images.py'], BENCH, generic=True)
        # The S3 board's pin groups in hwcaps select the normal image, on both builds.
        self.check(['hwcaps/defs/boards/esp32s3_devkit.yaml', 'hwcaps/boards/board_esp32s3_devkit.cpp',
                    'hwcaps/defs/mcus/esp32s3.yaml', 'hwcaps/mcus/mcu_esp32s3.cpp',
                    'hwcaps/include/drivelink/hwcaps/pin_set.hpp', 'hwcaps/src/mcu.cpp', 'hwcaps/src/checker.cpp',
                    'hwcaps/include/drivelink/hwcaps/drive.hpp', 'hwcaps/src/drive.cpp', 'hwcaps/src/find_first.hpp',
                    'tools/hwcaps/model.py', 'tools/hwcaps/emit_cpp.py'], NORMAL, generic=True)
        for path in changed.GENERIC_PATHS:
            with self.subTest(path=path):
                self.assertTrue(chosen(path)[2])

    def test_docs_and_offline_tests_select_nothing(self):
        found = select_changed('origin/main', files=[
            'docs/bench.md', 'plans/hil_automation/roadmap.md', 'host/gui/Main.qml', 'firmware/README.md',
            'firmware/components/core/README.md', 'firmware/test/native/test_core.cpp', 'tools/tests/hil/test_runner.py',
            'host/test/hil/tests/test_conformance_unit.py', 'host/test/bench/tests/test_lock.py',
            'host/test/test_aux_bus_bench.py'])
        self.assertIsNone(found.selection)
        self.assertEqual((found.matched, found.to_dict()['groups']), ([], []))


class H723Tests(unittest.TestCase):
    def left_out(self, *files):
        return set(select_changed('origin/main', files=files, kind=H723).selection.without)

    def test_the_long_cases_come_only_with_their_own_code(self):
        """hw_tests/D-85. The S3 keeps them under its rules."""
        everything = set(changed.H723_OWN_CODE)
        core, loader = 'firmware/components/core/src/loop.cpp', 'firmware/targets/stm32h723/bootloader/main.cpp'
        self.assertEqual(self.left_out(core), everything)
        self.assertEqual(self.left_out(core, loader), everything - {'HIL-OTA'})
        self.assertEqual(self.left_out('host/test/capture_smoke.py', 'firmware/components/pid/src/pid.cpp'),
                         {'HIL-TESTGEN-MOCK', 'HIL-OTA'})
        found = select_changed('origin/main', files=[core], kind=H723)
        self.assertEqual(found.to_dict()['without'], sorted(everything))
        self.assertIn('without HIL-CAPTURE-MOCK, HIL-MOTOR-MOCK, HIL-OTA, HIL-TESTGEN-MOCK', found.reason)
        nodes = {case['nodeid'] for case, _ in found.selection.pick(real_cases())}
        self.assertIn('test_motor.py::test_motor_mock_stall', nodes)  # a safety case, never left out
        self.assertFalse(nodes & {'test_capture.py::test_capture_mock', 'test_testgen.py::test_testgen_mock',
                                  'test_motor.py::test_motor_mock', 'test_ota.py::test_ota_bench'})
        s3 = select_changed('origin/main', files=[core]).selection
        self.assertEqual(s3.without, frozenset())
        self.assertIn('test_capture.py::test_capture_mock', {case['nodeid'] for case, _ in s3.pick(real_cases())})

    def test_own_code_is_a_path_that_selects_a_real_case(self):
        named = {name for case in real_cases() if H723 in case['boards'] for name in case['checklist']}
        full_only = {name for case in real_cases() if H723 in case['boards'] and case['full_only'] for name in case['checklist']}
        self.assertEqual(set(changed.H723_OWN_CODE), full_only | {'HIL-OTA'})
        self.assertLessEqual(set(changed.H723_OWN_CODE), named)
        for name, code in changed.H723_OWN_CODE.items():
            for path in code:
                with self.subTest(name=name, path=path):
                    self.assertTrue((ROOT / path).exists())
                    self.assertNotIn(name, self.left_out(path + 'x.cpp' if path.endswith('/') else path))

    def test_every_case_file_of_the_h723_selects_it(self):
        for file in {case['nodeid'].split('::')[0] for case in real_cases() if H723 in case['boards']}:
            with self.subTest(file):
                images = set(chosen(f'host/test/hil/{file}', kind=H723)[1])
                self.assertLessEqual({case['image'] for case in real_cases()
                                      if H723 in case['boards'] and case['nodeid'].startswith(file)}, images)

    def groups(self, *files, images=BENCH):
        found = chosen(*files, kind=H723)
        self.assertEqual(found[1:], (images, False, None))
        self.assertLessEqual(set(UNWIRED_GROUPS), set(found[0]))
        return set(found[0]) - set(UNWIRED_GROUPS)

    def test_every_match_adds_its_wired_group(self):
        loader, timer = 'firmware/targets/stm32h723/bootloader/main.cpp', 'firmware/platforms/stm32/tim/src/timer.cpp'
        self.assertEqual(self.groups(loader), {'recovery'})
        self.assertEqual(self.groups(timer), {'measured'})
        self.assertEqual(self.groups(timer, loader), {'measured', 'recovery'})
        for path in ('fixture/src/capture_hw.cpp', 'host/test/bench/fixture.py'):
            self.assertEqual(self.groups(path), {'measured', 'recovery'})
        self.assertEqual(self.groups('host/test/hil/_fixture_checks.py'), {'measured'})
        # The CDC smoke imports the first of them.
        for path in ('firmware/test/uart_comm/smoke_protocol_firmware.py',
                     'firmware/test/uart_comm/smoke_sources_firmware.py', 'host/test/hil/pytest.ini',
                     'host/test/servo_smoke.py', 'firmware/targets/stm32h723/src/clocks.cpp'):
            self.assertEqual(self.groups(path, images=NORMAL), set())

    def test_safety_changes_select_the_images_that_inject_faults(self):
        bench = ('firmware/components/core/src/safety.cpp', 'firmware/components/core_os/include/core_os/boot_info.hpp',
                 'firmware/components/diag/backend/freertos/src/diag_reporter.cpp',
                 'firmware/platforms/stm32/core_os/src/watchdog.cpp', 'firmware/platforms/stm32/iwdg/src/iwdg.cpp',
                 'firmware/targets/stm32h723/config/core_link_platform_config.hpp',
                 'firmware/test/uart_comm/smoke_core_firmware.py', 'firmware/test/uart_comm/smoke_safety_firmware.py',
                 'firmware/test/uart_comm/smoke_h723_cdc.py', 'firmware/test/uart_comm/protocol.py',
                 'firmware/platforms/stm32/cortex_m7/src/fault_handlers.cpp',
                 'firmware/platforms/stm32/cortex_m/src/fault_trampolines.cpp',
                 'firmware/targets/stm32h723/src/platform_hooks.cpp', 'host/test/bench/boards.py',
                 'host/test/hil/_helpers.py', 'host/test/hil/test_core.py', 'host/test/hil/test_h723.py',
                 'host/test/hil/stack_baseline_h723.json', 'host/test/motor_smoke.py', 'host/test/hil/test_loop_affinity.py', 'tools/hil.py', 'tools/hilrun/selection.py', 'tools/bench_fw.py')
        startup = ('firmware/targets/stm32h723/src/m7b_bench.cpp', 'firmware/targets/stm32h723/src/m7b_bench.hpp',
                   'firmware/targets/stm32h723/app/main.cpp', 'firmware/targets/stm32h723/CMakeLists.txt',
                   'firmware/platforms/stm32/core_os/src/kv_store_stm32.cpp',
                   'firmware/platforms/stm32/core_os/src/ota_stm32.cpp', 'host/test/bench/watchdog.py')
        for paths, wired in ((bench, set()), (startup, {'recovery'})):
            for path in paths:
                with self.subTest(path=path):
                    self.assertTrue((ROOT / path).is_file())
                    self.assertEqual(self.groups(path), wired)
        timer = 'firmware/platforms/stm32/tim/src/timer.cpp'
        self.assertEqual(self.groups(bench[0], startup[0]), {'recovery'})
        self.assertEqual(self.groups(bench[0], timer), {'measured'})
        self.assertEqual(self.groups(startup[0], timer), {'measured', 'recovery'})

    def test_the_other_mains_firmware_selects_nothing(self):
        s3, h723 = 'firmware/targets/esp32s3/main/main.cpp', 'firmware/targets/stm32h723/app/main.cpp'
        self.assertEqual(select_changed('origin/main', kind=H723, files=[s3, h723]).matched, [h723])
        self.assertIsNone(chosen(s3, kind=H723))


class GitTests(unittest.TestCase):
    def test_a_git_error_is_no_empty_selection(self):
        error = subprocess.CalledProcessError(128, ['git'], stderr=b'bad rev')
        with patch.object(changed.state, 'git', side_effect=error), \
                self.assertRaisesRegex(RuntimeError, 'git diff failed: bad rev; name the groups instead'):
            select_changed('bad-ref')

    def test_the_working_tree_and_both_sides_of_a_rename_count(self):
        calls, answers = [], [b'docs/notes.md\0', b'firmware/components/mod_servo/a.cpp\0',
                              b'firmware/components/mod_imu_i2c/b.cpp\0', b'host/test/hil/test_conformance.py\0']
        with patch.object(changed.state, 'git', side_effect=lambda *args: calls.append(args) or answers[len(calls) - 1]):
            paths = changed.changed_files('origin/main', worktree=True)
        self.assertEqual(paths, ['docs/notes.md', 'firmware/components/mod_imu_i2c/b.cpp',
                                 'firmware/components/mod_servo/a.cpp', 'host/test/hil/test_conformance.py'])
        self.assertTrue(all('--no-renames' in args for args in calls if args[0] == 'diff'))

    def test_the_report_names_what_was_selected(self):
        found = select_changed('origin/main', files=['host/test/servo_smoke.py', 'docs/x.md']).to_dict()
        self.assertEqual((found['images'], found['only'], found['matched']), (['normal'], 'test_servo', ['host/test/servo_smoke.py']))
        self.assertIn('1 of 2 changed files since origin/main', found['reason'])

    def test_a_selection_finds_real_cases(self):
        for kind, files in (('esp32s3', ['fixture/src/x.cpp']), (H723, ['tools/h723_ota.py'])):
            self.assertTrue(select_changed('x', files=files, kind=kind).selection.pick(real_cases()))


if __name__ == '__main__':
    unittest.main()
