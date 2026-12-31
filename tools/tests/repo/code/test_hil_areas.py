"""Every file that a main's firmware is built from has an area in tools/hilrun/areas.toml (hw_tests/D-79).

Here and not in hil-unit, which a change of the firmware doesn't select. It needs no pytest and no pyserial.
"""
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from hilrun import areas, free
from hilrun.uses import is_test_file
from validation import config

CORE, IDF, STM32 = 'firmware/components/', 'firmware/platforms/esp_idf/', 'firmware/platforms/stm32/'
S3, H723, AUX = 'firmware/targets/esp32s3/', 'firmware/targets/stm32h723/', 'aux_controller/'
SETTINGS = ('system', 'link.aux', 'actuator.pwm_dir', 'actuator.servo_pwm', 'actuator.aux_pwm_dir', 'actuator.aux_servo_pwm')
# Boot, update and safety code (plans/simulation/audit-hardware-tests.md section 3, with the additions of
# simulation/D-24): it always needs its bench cases, so each file lies in an area with `safety`.
SAFETY = [
    *(f'{CORE}core/src/{name}.cpp' for name in (
        'safety', 'boot', 'loop', 'core', 'command_system', 'command_service', 'ota_service', 'aux_update_service', 'link_service')),
    *(f'{CORE}core/include/core/{name}.hpp' for name in (
        'arm_state', 'boot', 'safe_mode', 'loop', 'core', 'command_service', 'ota_service', 'aux_update_service', 'aux_update',
        'link_service', 'connection_guard', 'core_link')),
    f'{CORE}core/backend/freertos/src/core_link.cpp', f'{CORE}fw_update/',
    *(f'{CORE}core_os/include/core_os/{name}.hpp' for name in ('boot_info', 'ota', 'periodic_task', 'detail/periodic_checks')),
    f'{CORE}core_os/backend/freertos/src/periodic_task_freertos.cpp', f'{CORE}diag/src/diag_table.cpp',
    *(f'{IDF}core_os/src/{name}' for name in (
        'core_os_idf.cpp', 'ota_idf.cpp', 'periodic_task_idf.cpp', 'system_diagnostics_idf.cpp', 'app_descriptor_idf.hpp')),
    f'{IDF}core_os/include/core_os/crash_capture.hpp',
    f'{S3}main/main.cpp', f'{S3}main/app_descriptor.cpp', f'{S3}partitions.csv', f'{S3}sdkconfig*',
    *(f'{STM32}{name}/' for name in ('boot', 'flash', 'nor', 'octospi', 'iwdg', 'cortex_m')),
    *(f'{STM32}cortex_m7/{name}' for name in (
        'src/fault_handlers.cpp', 'src/rom_jump.cpp', 'src/sram_retention.cpp', 'include/stm32_cm7/fault_handlers.hpp',
        'include/stm32_cm7/rom_jump.hpp', 'include/stm32_cm7/sram_retention.hpp')),
    *(f'{STM32}core_os/src/{name}.cpp' for name in (
        'watchdog', 'ota_stm32', 'core_os_stm32', 'crash_report_check', 'periodic_task_stm32', 'timer_service')),
    *(f'{STM32}core_os/include/stm32_core_os/{name}.hpp' for name in (
        'watchdog', 'watchdog_supervisor', 'crash_report', 'timer_queue')),
    *(f'{H723}{name}' for name in (
        'bootloader/', 'app/', 'linker/', 'memory_map.json', 'config/memory_map.hpp.in', 'src/startup_init.*',
        'src/platform_hooks.*', 'src/app_descriptor.*', 'src/m7b_bench.*', 'CMakeLists.txt')),
    f'{CORE}mod_motor/src/pwm_dir.cpp', f'{CORE}mod_motor/include/mod_motor/shared_logic.hpp',
    f'{CORE}mod_servo/src/servo_pwm.cpp', f'{CORE}mod_servo/include/mod_servo/shared_logic.hpp',
    f'{CORE}mod_servo/include/mod_servo/hardware.hpp',
    *(f'{CORE}mod_aux_link/src/{name}.cpp' for name in ('engine', 'module', 'aux_controller', 'update_driver', 'rom_driver')),
    *(f'{CORE}mod_aux_link/include/mod_aux_link/{name}.hpp' for name in ('engine', 'module', 'update_driver', 'rom_driver')),
    *(f'{AUX}common/src/{name}.cpp' for name in ('watchdog', 'channel_bank', 'link_slave', 'program_handler')),
    *(f'{AUX}common/include/drivelink/aux_common/{name}.hpp' for name in (
        'watchdog', 'channel_bank', 'link_slave', 'program_handler')),
    f'{AUX}bootloader/', f'{AUX}runtime/', f'{AUX}targets/',
    'protocol/defs/diag_codes.yaml', 'protocol/include/drivelink/protocol/gen/diag_codes.hpp',
    # Settings that decide when outputs stop (simulation/D-97).
    f'{CORE}core/include/core/core_config.hpp',
    *(f'protocol/defs/{name}.yaml' for name in SETTINGS),
    *(f'protocol/include/drivelink/protocol/gen/type_{name.replace(".", "_")}.hpp' for name in SETTINGS),
]


def tracked_files():
    # CI's containers run as root over the runner user's checkout (test_code.py, GitAgreementTest).
    listed = subprocess.run(['git', '-c', f'safe.directory={config.ROOT.as_posix()}', 'ls-files', '-z'],
                            cwd=config.ROOT, capture_output=True, check=True)
    return [path for path in listed.stdout.decode('utf-8').split('\0') if path]


def read(path):
    return (config.ROOT / path).read_text(encoding='utf-8')


class HilAreasTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = tracked_files()
        cls.table = areas.load()

    def test_every_firmware_file_has_an_area(self):
        left = [path for path in self.files if areas.mains_that_build(path) and self.table.find(path) is None
                and not areas.matches(path, self.table.ignored) and not is_test_file(path)]
        self.assertEqual(left, [], 'give each an area in tools/hilrun/areas.toml, which picks the hardware tests of a '
                                   'change (tools/hilrun/README.md)')

    def test_every_file_of_the_firmware_folder_has_an_area(self):
        """One that no build reads selects every unwired case too, since the CI map may lack it."""
        left = [path for path in self.files if path.startswith('firmware/') and self.table.find(path) is None
                and not areas.matches(path, self.table.ignored) and not is_test_file(path)]
        self.assertEqual(left, [])

    def test_boot_update_and_safety_code_lies_in_areas_that_are_never_free(self):
        for pattern in SAFETY:
            with self.subTest(pattern):
                held = [path for path in self.files if areas.matches(path, [pattern]) and not areas.matches(path, self.table.ignored)]
                self.assertTrue(held, 'the list names a file that is gone: name the one that took its code')
                self.assertEqual([path for path in held if not self.table.find(path).safety], [])

    def test_every_pattern_holds_a_file(self):
        lists = {'ignored': self.table.ignored, 'generic': self.table.generic,
                 **{area.name: area.paths for area in self.table.areas}}
        for name, patterns in lists.items():
            with self.subTest(name):
                self.assertEqual([pattern for pattern in patterns
                                  if not any(areas.matches(path, [pattern]) for path in self.files)], [])

    def test_every_generic_path_is_built_or_builds_the_s3(self):
        for pattern in self.table.generic:
            with self.subTest(pattern):
                self.assertTrue('esp32s3' in areas.mains_that_build(pattern) or pattern.startswith('tools/'))


class FreeBuildFilesTest(unittest.TestCase):
    """hilrun.free over the real build files, with the four areas of SIM10 free."""

    @classmethod
    def setUpClass(cls):
        cls.tracked = set(tracked_files())
        table, row = read(free.TABLE), 'free = { since = 2026-12-30, pr = 1, proofs = ["x"] }\n'
        for name in ('Core services', 'IMU', 'Wire library', 'Catalog and mocks'):
            start = table.index('\n', table.index(f'name = "{name}"')) + 1
            if next(area for area in areas.load().areas if area.name == name).free is None:
                table = table[:start] + row + table[start:]
        cls.files = {free.TABLE: table}

    def why(self, path, *pairs):
        text = read(path)
        for old, new in pairs:
            self.assertIn(old, text)
            text = text.replace(old, new)

        def side(changes):
            return SimpleNamespace(files=self.tracked, read=lambda name: changes.get(name) or read(name))
        return free.Judge(side(self.files), side({**self.files, path: text})).why(path)

    def test_the_build_file_of_the_h723(self):
        target = 'firmware/targets/stm32h723/CMakeLists.txt'
        self.assertIsNotNone(self.why(target, ('    "${_components}/mod_imu_i2c/src/publisher.cpp"\n', '')))
        self.assertIsNotNone(self.why(target, ('PUBLIC drivelink_core drivelink_imu_fusion', 'PUBLIC drivelink_core')))
        self.assertIsNone(self.why(target, ('    "${_components}/mod_servo/src/servo_pwm.cpp"\n', '')))
        self.assertIsNone(self.why(target, ('watchdog.cpp', 'watchdog_off.cpp')))
        self.assertIsNone(self.why(target, ('-Os -g3', '-O2 -g3')))
        # Free code in the loader, and a component that moves before the compile options.
        self.assertIsNone(self.why(target, ('    drivelink_fw_update\n', '    drivelink_fw_update\n    drivelink_imu_fusion\n')))
        self.assertIsNone(self.why(target, ('    bootloader/main.cpp\n', '    bootloader/main.cpp\n    "${_components}/core/src/value.cpp"\n')))
        fusion = 'add_subdirectory("${_components}/imu_fusion" "${CMAKE_CURRENT_BINARY_DIR}/imu_fusion")\n'
        link = 'add_subdirectory("${_components}/link" "${CMAKE_CURRENT_BINARY_DIR}/link")\n'
        self.assertIsNone(self.why(target, (fusion, ''), (link, fusion.replace('${_components}', '${DRIVELINK_ROOT}/firmware/components') + link)))

    def test_the_components(self):
        catalog = 'firmware/components/module_catalog/CMakeLists.txt'
        self.assertIsNotNone(self.why(catalog, (' mod_imu_i2c ', ' '), (' drivelink_mod_imu_i2c ', ' ')))
        self.assertIsNone(self.why(catalog, (' mod_servo ', ' ')))
        self.assertIsNone(self.why('firmware/components/fw_update/CMakeLists.txt',
                                   ('add_library(', 'add_library(x STATIC "../core/src/value.cpp")\nadd_library(')))
        self.assertIsNotNone(self.why('firmware/components/core/CMakeLists.txt', ('    "src/value.cpp"\n', '')))
        self.assertIsNone(self.why('firmware/components/core/CMakeLists.txt', ('    "src/safety.cpp"\n', '')))

    def test_the_diagnostic_codes(self):
        self.assertIsNotNone(self.why(free.CODES, ('A running loop heartbeat stopped', 'The heartbeat of a loop stopped')))
        self.assertIsNone(self.why(free.CODES, ('name: LoopStalled, severity: error, kind: latched, disarms: true',
                                                'name: LoopStalled, severity: error, kind: latched')))


if __name__ == '__main__':
    unittest.main()
