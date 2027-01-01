"""The rules from changed paths to cases (hw_tests/D-79), over the committed table and the real cases."""
import subprocess
import unittest
from unittest.mock import patch

from runner_fakes import case, real_cases  # first: it puts tools/ on the path
from hil import ROOT
from bench.boards import ADAPTERS
from hilrun import areas, changed, free, uses
from hilrun.selection import images_of, is_wired

S3, H723 = 'esp32s3', 'h723'
START = {S3: 'HIL-CORE-SMOKE', H723: 'HIL-H723-CDC'}
CORE, IDF, STM32 = 'firmware/components/', 'firmware/platforms/esp_idf/', 'firmware/platforms/stm32/'
S3_TARGET, H723_TARGET = 'firmware/targets/esp32s3/', 'firmware/targets/stm32h723/'
RAW = 'firmware/test/uart_comm/'
SHORT = {'HIL-CORE-SMOKE', 'HIL-H723-CDC', 'HIL-CONFORMANCE', 'HIL-SAFETY', 'HIL-SAFETY-BENCH'}
RECOVERY = {name for found in real_cases() if found['group'] == 'recovery' for name in found['checklist']}
USES = uses.Uses()


def change(*files, kind=S3):
    return changed.select_changed('origin/main', real_cases(), files=files, kind=kind, uses=USES)


def pairs(*files, kind=S3):
    selection = change(*files, kind=kind).selection
    return selection.pick(real_cases()) if selection else []


def ids(*files, kind=S3, wired=False):
    """The checklist IDs of the selected unwired cases, or of the wired ones."""
    return {name for found, _ in pairs(*files, kind=kind) if is_wired(found) == wired for name in found['checklist']}


def of(kind, names):
    """The IDs among `names` that this main has a case for."""
    return {name for found in real_cases() if images_of(found, kind) for name in found['checklist']} & set(names)


def unwired(kind):
    return {name for found in real_cases() if images_of(found, kind) and not is_wired(found) for name in found['checklist']}


class AreaTests(unittest.TestCase):
    def test_an_area_selects_its_cases_and_the_start_of_each_main(self):
        servo = CORE + 'mod_servo/src/servo_pwm.cpp'
        self.assertEqual(ids(servo), {'HIL-CORE-SMOKE', 'HIL-SAFETY', 'S5-1-FUNCTION', 'S5-1-POOL'})
        self.assertEqual(ids(servo, wired=True), {'S5-2', 'C2B-DISARM', 'C2B-WATCHDOG'})
        self.assertEqual(ids(servo, kind=H723), {'HIL-H723-CDC', 'HIL-SAFETY', 'HIL-H723-SHARED', 'S5-1-FUNCTION'})
        for path in (CORE + 'mod_imu_i2c/src/module.cpp', 'vendor/xio_fusion/Fusion/FusionAhrs.c'):
            self.assertEqual(ids(path), {'HIL-CORE-SMOKE', 'HIL-IMU-MISSING', 'HIL-MODEL-PARITY'})
            self.assertEqual(ids(path, kind=H723), {'HIL-H723-CDC', 'HIL-IMU-MISSING', 'HIL-MODEL-PARITY'})
            self.assertEqual(change(path, kind=H723).uncovered, [])

    def test_each_file_of_a_kind_reaches_the_cases_about_it(self):
        """What the rules before the table selected these paths for, where the case still says something about them."""
        for path, s3, h723 in (
                (CORE + 'mod_motor/src/controller.cpp', {'HIL-MOTOR-MOCK', 'HIL-MOTOR-FUNCTION'},
                 {'HIL-MOTOR-MOCK', 'HIL-MOTOR-FUNCTION'}),
                (IDF + 'motor_hal/src/esp_motor.cpp', {'HIL-MOTOR-POOL'}, None),
                (IDF + 'module_adapters_idf/src/servo_hw_idf.cpp', {'S5-1-POOL'}, None),
                (IDF + 'bus_master_idf/src/i2c.cpp', {'HIL-IMU-MISSING', 'HIL-AUX-BARE', 'HIL-MODEL-PARITY'}, None),
                (CORE + 'mod_mock/src/modules.cpp', {'HIL-CONFORMANCE'}, {'HIL-CONFORMANCE'}),
                (CORE + 'link/src/link.cpp', {'HIL-UART-APP', 'HIL-PROTOCOL', 'HIL-CLOCK'}, {'HIL-PROTOCOL', 'HIL-CLOCK'}),
                (CORE + 'os_base/backend/freertos/src/sync.cpp', {'HIL-CLOCK', 'HIL-STACK-NORMAL'},
                 {'HIL-CLOCK', 'HIL-STACK-NORMAL', 'HIL-LOOP-ATTRIBUTION'}),
                (CORE + 'core/src/capture_service.cpp', {'HIL-CAPTURE-MOCK'}, {'HIL-CAPTURE-MOCK', 'HIL-CONFORMANCE'}),
                (CORE + 'core/src/link_settings.cpp', {'HIL-LINK-RATE', 'HIL-CORE-LAYOUT'}, set()),
                (CORE + 'diag/backend/freertos/src/diag_reporter.cpp', {'HIL-SAFETY'}, {'HIL-LOOP-ATTRIBUTION'}),
                ('protocol/defs/actuator.servo_pwm.yaml', {'HIL-PROTOCOL', 'HIL-CONFORMANCE'}, {'HIL-CONFORMANCE'}),
                ('protocol/include/drivelink/protocol/ota_image.hpp', {'HIL-OTA'}, {'HIL-OTA'}),
                (S3_TARGET + 'sdkconfig.bench', {'HIL-SAFETY-BENCH', 'HIL-STACK-BENCH', 'HIL-CLOCK'}, None),
                (S3_TARGET + 'main/main.cpp', {'HIL-SAFETY', 'HIL-WATCHDOG'}, None),
                (H723_TARGET + 'app/main.cpp', None, {'HIL-WATCHDOG', 'HIL-STACK-NORMAL'}),
                (H723_TARGET + 'src/clocks.cpp', None, {'HIL-CLOCK'}),
                (STM32 + 'tim/src/timer.cpp', None, {'HIL-MOTOR-FUNCTION', 'HIL-H723-SHARED', 'S5-1-FUNCTION'}),
                (STM32 + 'usart/src/usart.cpp', None, set())):
            for kind, wanted in ((S3, s3), (H723, h723)):
                with self.subTest(path=path, kind=kind):
                    found = ids(path, kind=kind)
                    if wanted is None:
                        self.assertEqual(found, set())
                    else:
                        self.assertLessEqual(wanted | {START[kind]}, found)

    def test_build_files_reach_the_images_and_switches_they_make(self):
        for path in (S3_TARGET + 'CMakeLists.txt', S3_TARGET + 'main/CMakeLists.txt'):
            self.assertLessEqual({'HIL-SAFETY-BENCH', 'HIL-WATCHDOG', 'HIL-OTA'}, ids(path))
        path = H723_TARGET + 'CMakeLists.txt'
        self.assertLessEqual({'HIL-SAFETY-BENCH', 'HIL-WATCHDOG', 'HIL-LOOP-ATTRIBUTION', 'HIL-SAFE-MODE'}, ids(path, kind=H723))
        self.assertEqual(ids(path, kind=H723, wired=True), RECOVERY)

    def test_code_that_only_one_case_shows_on_a_board(self):
        # Both stack cases check placement on the S3.
        for path in (IDF + 'core_os/src/periodic_task_idf.cpp', CORE + 'core/src/core.cpp', CORE + 'core/src/loop_instance.cpp'):
            self.assertLessEqual({'HIL-STACK-NORMAL', 'HIL-STACK-BENCH'}, ids(path))
        # vdev has a copy of its own.
        self.assertLessEqual({'HIL-PROTOCOL', 'HIL-SOURCES', 'HIL-OTA', 'HIL-CLOCK'}, ids(CORE + 'core/backend/freertos/src/core_link.cpp'))
        # It holds the store of an update beside the settings.
        self.assertEqual(ids(STM32 + 'core_os/src/kv_store_stm32.cpp', kind=H723, wired=True), RECOVERY)
        self.assertIn('HIL-H723-SELFTEST', ids('vendor/littlefs/lfs.c', kind=H723, wired=True))
        # The app reports an install or a rollback that the loader finished.
        self.assertLessEqual({'HIL-H723-INSTALL-RESET', 'HIL-H723-ROLLBACK-RESET', 'HIL-H723-UNCONFIRMED-ROLLBACK'},
                             ids(H723_TARGET + 'app/main.cpp', kind=H723, wired=True))
        for name in ('motor_hal/src/esp_motor.cpp', 'module_adapters_idf/src/motor_hw_idf.cpp', 'servo_hal/src/esp_servo.cpp'):
            self.assertLessEqual({'C2B-DISARM', 'C2B-WATCHDOG'}, ids(IDF + name, wired=True))

    def test_the_usb_driver_of_the_fixture_is_the_fixtures(self):
        for kind, wanted in ((S3, 'C2B-PICO'), (H723, 'M10B-PICO')):
            found = change('vendor/tinyusb/src/portable/raspberrypi/rp2040/dcd_rp2040.c', kind=kind)
            self.assertEqual(list(found.areas), ['Fixture'])
            self.assertIn(wanted, ids(*found.files, kind=kind, wired=True))
            self.assertEqual(ids(*found.files, kind=kind), set())
            self.assertIn(wanted, ids('vendor/tinyusb/src/tusb.c', kind=kind, wired=True))

    def test_a_check_by_hand_is_named_for_the_main_it_is_about(self):
        self.assertEqual(change(IDF + 'bus_master_idf/src/i2c.cpp').by_hand, [])
        uart = STM32 + 'usart/src/usart.cpp'
        self.assertEqual(change(uart).by_hand, [])
        self.assertEqual(change(uart, kind=H723).by_hand, ['host/test/h723_uart_bench.py'])
        bus = STM32 + 'i2c_v2/src/master.cpp'
        self.assertEqual(change(bus, kind=H723).by_hand, [])
        self.assertLessEqual({'HIL-AUX-BARE', 'HIL-IMU-MISSING', 'HIL-MODEL-PARITY'}, ids(bus, kind=H723))

    def test_safety_code_selects_no_recovery_case_and_the_loader_does(self):
        cases = {'HIL-SAFETY', 'HIL-SAFE-MODE', 'HIL-SAFETY-BENCH', 'HIL-WATCHDOG'}
        for path in (CORE + 'core/src/safety.cpp', 'protocol/defs/diag_codes.yaml'):
            for kind in (S3, H723):
                self.assertLessEqual(cases, ids(path, kind=kind))
            self.assertEqual(ids(path, kind=H723, wired=True), {'M10B-DISARM', 'M10B-WATCHDOG'})
        for path in (H723_TARGET + 'bootloader/main.cpp', CORE + 'fw_update/src/engine.cpp', STM32 + 'flash/src/internal_flash.cpp'):
            self.assertEqual(ids(path, kind=H723, wired=True), RECOVERY)
            self.assertLessEqual({'HIL-SAFE-MODE', 'HIL-OTA'}, ids(path, kind=H723))
            self.assertEqual(pairs(path), [])  # fw_update is in the inputs of the S3's build, and in no S3 image

    def test_vendored_code_and_build_files_select_cases_of_the_mains_that_build_them(self):
        """Issue 551: they selected nothing."""
        for path, kinds in (('vendor/freertos_kernel/tasks.c', {H723}), ('vendor/tinyusb/src/tusb.c', {H723}),
                            ('vendor/stm32h7xx_hal_driver/Src/stm32h7xx_ll_rcc.c', {H723}), ('vendor/littlefs/lfs.c', {H723}),
                            ('cmake/DriveLinkWarnings.cmake', {S3, H723}), ('VERSION', {S3, H723})):
            with self.subTest(path):
                for kind in (S3, H723):
                    self.assertEqual(bool(ids(path, kind=kind)), kind in kinds)

    def test_the_fixture_selects_the_cases_it_measures(self):
        for path in ('fixture/src/capture_hw.cpp', 'host/test/bench/fixture.py'):
            self.assertLessEqual({'C2B-PICO', 'C2B-PWM', 'C2B-RESET'}, ids(path, wired=True))
            self.assertLessEqual({'M10B-PICO', 'M10B-ENCODER', 'HIL-H723-FIXTURE-QUAL'}, ids(path, kind=H723, wired=True))
            self.assertEqual((ids(path), ids(path, kind=H723)), (set(), set()))

    def test_shared_host_and_harness_code_selects_the_short_set_on_both_mains(self):
        for path in ('host/cli/src/main.cpp', 'host/libdrivelink/src/session.cpp', 'tools/hil.py', 'tools/hilrun/selection.py',
                     'tools/bench_fw.py', 'tools/s3_images.py', 'host/test/bench/lock.py', 'host/test/bench/__init__.py',
                     'host/test/hil/conftest.py', 'host/test/hil/_helpers.py', 'host/test/hil/coverage.toml'):
            for kind in (S3, H723):
                with self.subTest(path=path, kind=kind):
                    self.assertEqual(ids(path, kind=kind), of(kind, SHORT))

    def test_every_case_of_a_main_is_reached_by_a_firmware_or_harness_file(self):
        """The whole tree without its test files selects each case, and no file of it is unknown to the table."""
        listed = subprocess.run(['git', '-c', f'safe.directory={ROOT.as_posix()}', 'ls-files', '-z'], cwd=ROOT,
                                capture_output=True, check=True).stdout.decode().split('\0')
        files = [path for path in listed if path and not uses.is_test_file(path)]
        for kind in ADAPTERS:
            found = change(*files, kind=kind)
            self.assertNotIn(changed.NO_AREA, found.areas)
            self.assertEqual({node for node, _ in found.selection.ids},
                             {entry['nodeid'] for entry in real_cases() if images_of(entry, kind)})


class Issue512Tests(unittest.TestCase):
    """What the rules before the table selected on the wrong board."""

    def test_code_for_the_stm32_alone_selects_nothing_on_the_s3(self):
        for path in (H723_TARGET + 'app/main.cpp', H723_TARGET + 'CMakeLists.txt', STM32 + 'tim/src/timer.cpp',
                     STM32 + 'core_os/src/watchdog.cpp', 'hwcaps/boards/board_weact_mini_stm32h723.cpp',
                     'tools/h723_ota.py', 'host/test/hil/test_h723.py'):
            with self.subTest(path):
                self.assertEqual(pairs(path), [])
                self.assertTrue(pairs(path, kind=H723))

    def test_the_other_way_round(self):
        for path in (S3_TARGET + 'main/main.cpp', IDF + 'uart_comm/src/uart_transport.cpp', RAW + 'main/test_uart_comm_main.cpp',
                     'hwcaps/mcus/mcu_esp32s3.cpp', 'host/test/hil/stack_baseline.json'):
            self.assertEqual(pairs(path, kind=H723), [])
            self.assertTrue(pairs(path))

    def test_the_cdc_smoke_selects_its_cases(self):
        path = RAW + 'smoke_h723_cdc.py'
        self.assertEqual(pairs(path), [])
        # The raw smokes reopen the port of the H723 with it.
        self.assertEqual(ids(path, kind=H723), {'HIL-H723-CDC', 'HIL-SAFE-MODE', 'HIL-SAFETY', 'HIL-SAFETY-BENCH',
                                               'HIL-WATCHDOG', 'HIL-CORE-LAYOUT', 'HIL-SOURCES', 'HIL-PROTOCOL'})
        self.assertEqual(ids(path, kind=H723, wired=True),
                         {name for found in real_cases() for name in found['checklist'] if name.startswith('M10B')})

    def test_a_script_outside_the_runner_selects_no_case_but_its_check_by_hand(self):
        for name in ('h723_uart_bench', 'pin_drive_bench', 'ros_command_check'):
            path = f'host/test/{name}.py'
            for kind in (S3, H723):
                found = change(path, kind=kind)
                self.assertEqual((found.selection, found.by_hand, found.uncovered), (None, [path], []))

    def test_what_no_hardware_test_uses_selects_nothing(self):
        for path in ('host/test/install_smoke.py', 'host/test/integration.py', 'host/test/new_helper.py', 'host/gui/Main.qml',
                     'tools/validation/checks.py', 'tools/setup_linux.sh', 'tools/new.py'):
            for kind in (S3, H723):
                found = change(path, kind=kind)
                self.assertEqual((found.selection, found.by_hand, found.uncovered, found.areas), (None, [], [], {}), path)

    def test_aux_firmware_selects_the_wired_check_by_hand_alone(self):
        for path in ('aux_controller/common/src/watchdog.cpp', 'aux_controller/targets/stm32f411/src/main.cpp',
                     'aux_controller/bootloader/src/updater.cpp', STM32 + 'spi_v1_slave/src/slave.cpp',
                     'vendor/stm32f4xx_hal_driver/Inc/stm32f4xx_ll_rcc.h'):
            for kind in (S3, H723):
                found = change(path, kind=kind)
                self.assertEqual((found.selection, found.by_hand, found.uncovered),
                                 (None, ['host/test/aux_hil_bench.py'], []), path)


class TestFileTests(unittest.TestCase):
    def test_what_concerns_a_pair_names_it_for_its_main(self):
        for path in ('host/test/hil/test_pairs.py', 'aux_controller/common/src/watchdog.cpp'):
            self.assertEqual(change(path, kind=S3).notes, [])
            note, = change(path, kind=H723).notes
            self.assertIn('hil.py run h723+f411:spi|h723+f411:i2c aux', note)

    def test_a_smoke_selects_the_cases_that_use_it_without_a_start(self):
        self.assertEqual(ids('host/test/servo_smoke.py'), {'S5-1-FUNCTION', 'S5-1-POOL'})
        self.assertEqual(ids('host/test/servo_smoke.py', kind=H723), {'S5-1-FUNCTION'})
        self.assertEqual(change('host/test/servo_smoke.py', kind=H723).uncovered, [])

    def test_a_module_of_the_shared_harness_adds_the_cases_that_name_it(self):
        found = ids('host/test/bench/stacks.py')
        self.assertEqual(found, of(S3, SHORT) | {'HIL-STACK-NORMAL', 'HIL-STACK-BENCH'})

    def test_a_deleted_file_selects_what_still_names_it_and_a_deleted_case_file_nothing(self):
        gone = [found for found in real_cases() if not found['nodeid'].startswith('test_servo.py')]
        self.assertIsNone(changed.select_changed('x', gone, files=['host/test/hil/test_servo.py']).selection)
        # The source that names it is there, the file isn't.
        self.assertFalse((ROOT / 'host/test/smoke_core_firmware.py').exists())
        self.assertIn('HIL-CORE-LAYOUT', ids('host/test/smoke_core_firmware.py'))

    def test_what_only_vdev_cases_use_is_by_hand_or_not_covered(self):
        found = change('host/test/aux_update_smoke.py')
        self.assertEqual((found.selection, found.by_hand, found.uncovered), (None, ['host/test/aux_hil_bench.py'], []))
        found = change('host/test/bench/new_module.py', 'host/test/hil/h723_conformance.py')
        self.assertEqual((found.selection, found.uncovered),
                         (None, ['host/test/bench/new_module.py', 'host/test/hil/h723_conformance.py']))


class CombinationTests(unittest.TestCase):
    def test_an_unknown_path_in_a_build_selects_every_unwired_case_of_that_main_and_says_so(self):
        for path, kinds in ((CORE + 'new_widget/src/widget.cpp', {S3}), (IDF + 'new_hal/x.cpp', {S3}),
                            (STM32 + 'new_driver/x.cpp', {H723}), ('vendor/new_library/x.c', {H723})):
            for kind in (S3, H723):
                with self.subTest(path=path, kind=kind):
                    found = change(path, kind=kind)
                    if kind not in kinds:
                        self.assertIsNone(found.selection)
                        continue
                    self.assertEqual((ids(path, kind=kind), ids(path, kind=kind, wired=True)), (unwired(kind), set()))
                    self.assertEqual(found.areas, {changed.NO_AREA: [path]})
                    self.assertIn(f'{path} is in a firmware build but in no area', found.notes[0])

    def test_an_unknown_path_in_the_firmware_folder_selects_them_on_every_main(self):
        path = 'firmware/platforms/new_chip/src/x.cpp'
        for kind in (S3, H723):
            found = change(path, kind=kind)
            self.assertEqual((ids(path, kind=kind), found.areas), (unwired(kind), {changed.NO_AREA: [path]}))
            self.assertIn(f'{path} is in firmware/ but in no area', found.notes[0])
        self.assertIsNone(change('firmware/COLCON_IGNORE').selection)

    def test_several_paths_join_their_cases(self):
        motor, servo = CORE + 'mod_motor/src/controller.cpp', 'host/test/servo_smoke.py'
        both = change(motor, servo, 'docs/bench.md')
        self.assertEqual(both.selection.ids, change(motor).selection.ids | change(servo).selection.ids)
        self.assertEqual(both.areas, {'Motor': [motor], changed.TEST_FILES: [servo]})

    def test_paths_that_differ_between_the_images_also_run_on_generic(self):
        motor = CORE + 'mod_motor/src/controller.cpp'
        self.assertEqual({image for _, image in pairs(motor)}, {'normal'})
        for path in (S3_TARGET + 'sdkconfig.r2-xip', CORE + 'core/src/boot.cpp', 'hwcaps/src/checker.cpp',
                     'hwcaps/mcus/mcu_esp32s3.cpp', 'tools/bench_fw.py'):
            with self.subTest(path):
                found = pairs(path, motor)
                normal = {entry['nodeid'] for entry, image in found if image == 'normal' and entry['generic']}
                generic = {entry['nodeid'] for entry, image in found if image == 'generic'}
                self.assertEqual(generic, normal)
                self.assertIn('test_core.py::test_hardware_smoke', generic)
                self.assertNotIn('test_motor.py::test_motor_mock', generic)
                self.assertNotIn('generic', {image for _, image in pairs(path, motor, kind=H723)})
        for path in (S3_TARGET + 'sdkconfig.bench', S3_TARGET + 'sdkconfig.debug', CORE + 'core/src/loop.cpp'):
            self.assertNotIn('generic', {image for _, image in pairs(path)}, path)

    def test_generic_paths_repeat_marked_cases_including_ota(self):
        for path in (S3_TARGET + 'sdkconfig.r2-xip', CORE + 'core/src/boot.cpp'):
            with self.subTest(path):
                self.assertEqual({image for entry, image in pairs(path) if 'HIL-OTA' in entry['checklist']},
                                 {'normal', 'generic'})
        # This path selects pin and motor cases, none marked generic.
        self.assertEqual({image for _, image in pairs('tools/hwcaps/model.py')}, {'normal'})

    def test_docs_and_offline_tests_select_nothing(self):
        found = change('docs/bench.md', 'plans/hil_automation/roadmap.md', 'firmware/README.md', CORE + 'core/README.md',
                       'firmware/test/native/test_core.cpp', 'tools/tests/hil/test_runner.py',
                       'host/test/hil/tests/test_conformance_unit.py', 'host/test/bench/tests/test_lock.py',
                       'host/test/test_aux_bus_bench.py', S3_TARGET + 'notices/THIRD_PARTY_NOTICES.txt', 'fixture/test/native/x.cpp')
        self.assertEqual((found.selection, found.areas, found.uncovered, found.by_hand), (None, {}, [], []))
        self.assertEqual(found.reason, 'no case for 11 changed files since origin/main')


class ReportTests(unittest.TestCase):
    def test_the_report_names_the_areas_the_wired_cases_and_what_is_left(self):
        usart, sim = STM32 + 'usart/src/usart.cpp', CORE + 'i2c_sim/src/bus.cpp'
        found = change(usart, sim, CORE + 'mod_servo/src/servo_pwm.cpp', 'docs/x.md')
        self.assertEqual(found.to_dict(), dict(
            base='origin/main', worktree=False, files=['docs/x.md', sim, CORE + 'mod_servo/src/servo_pwm.cpp', usart],
            areas={'Servo cutoff': [CORE + 'mod_servo/src/servo_pwm.cpp']}, free={}, uncovered=[sim], by_hand=[], notes=[],
            reason='7 cases on normal for 4 changed files since origin/main, 3 wired'))
        found = change(usart, sim, kind=H723)
        self.assertEqual((found.areas, found.by_hand), ({'H723 UART link': [usart]}, ['host/test/h723_uart_bench.py']))
        lines = found.lines()
        self.assertEqual(lines[:2], ['h723: 1 case on normal for 2 changed files since origin/main',
                                     f'  H723 UART link: {usart}'])
        self.assertIn('  by hand: H723 UART host link: python host/test/h723_uart_bench.py', lines)
        self.assertEqual(change(sim).lines()[1:], [f'  not covered: {sim} (no image of a main holds this code)'])

    def test_a_module_without_a_case_on_this_main_is_not_covered_there(self):
        table = areas.parse('''
[startup]
esp32s3 = "S"
h723 = "H"
[[area]]
name = "Widget"
about = "The widget"
cases = ["W"]
portable = ["firmware/components/core/"]
''')
        cases = [case('test_w.py::test_w', checklist=['W']), case('test_s.py::test_s', checklist=['S']),
                 case('test_h.py::test_h', checklist=['H'], boards=(H723,))]
        path = CORE + 'core/src/x.cpp'
        with patch.object(areas, 'load', return_value=table):
            s3, h723 = (changed.select_changed('x', cases, files=[path], kind=kind, uses=USES) for kind in (S3, H723))
        self.assertEqual((s3.selection.ids, s3.uncovered), ({('test_w.py::test_w', 'normal'), ('test_s.py::test_s', 'normal')}, []))
        self.assertEqual((h723.selection.ids, h723.uncovered), ({('test_h.py::test_h', 'normal')}, [path]))


class GitTests(unittest.TestCase):
    def test_a_git_error_is_no_empty_selection(self):
        error = subprocess.CalledProcessError(128, ['git'], stderr=b'bad rev')
        with patch.object(changed.state, 'git', side_effect=error), \
                self.assertRaisesRegex(RuntimeError, 'git failed: bad rev; name the groups instead'):
            changed.select_changed('bad-ref', real_cases())

    def test_the_working_tree_and_both_sides_of_a_rename_count(self):
        calls, answers = [], [b'docs/notes.md\0', b'firmware/components/mod_servo/a.cpp\0',
                              b'firmware/components/mod_imu_i2c/b.cpp\0', b'host/test/hil/test_conformance.py\0']
        with patch.object(changed.state, 'git', side_effect=lambda *args: calls.append(args) or answers[len(calls) - 1]), \
                patch.object(free, 'judge', return_value=None) as judge:
            found = changed.select_changed('origin/main', real_cases(), worktree=True, uses=USES)
        self.assertEqual(found.files, ['docs/notes.md', 'firmware/components/mod_imu_i2c/b.cpp',
                                       'firmware/components/mod_servo/a.cpp', 'host/test/hil/test_conformance.py'])
        judge.assert_called_once_with('origin/main', worktree=True)
        self.assertEqual(set(found.areas), {'IMU', 'Servo', changed.TEST_FILES})
        self.assertTrue(all('--no-renames' in args for args in calls if args[0] == 'diff'))


if __name__ == '__main__':
    unittest.main()
