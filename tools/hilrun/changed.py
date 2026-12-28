"""Which cases a change needs: the rules from changed paths to groups, images and pytest -k terms.

T10 of plans/hw_tests replaces these rules. Until then they select what the suites before the groups did
(hw_tests/D-72).
"""
from __future__ import annotations

from dataclasses import dataclass
import re
import subprocess

from bench.boards import DEFAULT_KIND
from bench.groups import GROUPS
from validation import config, state

from .selection import GENERIC, Selection

UNWIRED_GROUPS = tuple(name for name in GROUPS if name not in ('measured', 'recovery'))
IMAGE_ORDER = ('normal', 'bench', 'hil-app')


@dataclass(frozen=True)
class Scope:
    """What a rule selects."""
    groups: frozenset[str]
    images: frozenset[str]
    generic: bool = False  # the cases marked with it also run on generic


NORMAL = Scope(frozenset(UNWIRED_GROUPS), frozenset({'normal'}))
UNWIRED = Scope(frozenset(UNWIRED_GROUPS), frozenset({'normal', 'bench'}))
MEASURED = Scope(frozenset({'measured'}), frozenset({'normal', 'bench'}))
WHOLE = Scope(frozenset(GROUPS), frozenset(IMAGE_ORDER), generic=True)

# Changed paths that never select a case: docs, native and harness unit tests
# (hil-unit and CI cover them), and unit tests of the bench scripts.
IGNORED = ('*.md', 'firmware/test/native/', 'host/test/hil/tests/', 'host/test/bench/tests/',
           'host/test/test_*.py')
# The S3 board and MCU in hwcaps, the code that checks their pins, and the
# generator that emits their pin groups: compiled into the S3 firmware.
S3_HWCAPS = ('hwcaps/defs/boards/esp32s3_devkit.yaml', 'hwcaps/boards/board_esp32s3_devkit.cpp',
             'hwcaps/defs/mcus/esp32s3.yaml', 'hwcaps/mcus/mcu_esp32s3.cpp',
             'hwcaps/include/drivelink/hwcaps/board.hpp', 'hwcaps/include/drivelink/hwcaps/types.hpp',
             'hwcaps/include/drivelink/hwcaps/checker.hpp', 'hwcaps/include/drivelink/hwcaps/pin_set.hpp',
             'hwcaps/include/drivelink/hwcaps/drive.hpp', 'hwcaps/src/checker.cpp', 'hwcaps/src/drive.cpp',
             'hwcaps/src/find_first.hpp', 'hwcaps/src/mcu.cpp', 'tools/hwcaps/model.py', 'tools/hwcaps/emit_cpp.py')
# (patterns, what a match selects, pytest -k terms or None for all of it); the first match wins.
# A pattern ending in / is a prefix; * matches within one path segment.
S3_RULES = (
    (('fixture/', 'host/test/bench/fixture.py', 'host/test/hil/_fixture_checks.py',
      'host/test/hil/test_fixture.py'), MEASURED, None),
    (('host/test/hil/test_uart_comm.py', 'host/test/bench/uart_hil.py'), WHOLE, ('test_uart_comm',)),
    (('firmware/components/link/', 'firmware/platforms/esp_idf/uart_comm/',
      'firmware/test/uart_comm/', 'firmware/components/rtos_util/', 'firmware/components/os_base/',
      'firmware/platforms/esp_idf/rtos_util/', 'firmware/platforms/esp_idf/os_base/'), WHOLE, None),
    (('firmware/components/core/', 'firmware/components/core_os/', 'firmware/components/diag/',
      'firmware/platforms/esp_idf/core_os/',
      'firmware/platforms/esp_idf/core/', 'firmware/platforms/esp_idf/diag/',
      f'{config.FW_S3}/main/', f'{config.FW_S3}/CMakeLists.txt',
      f'{config.FW_S3}/partitions.csv', f'{config.FW_S3}/sdkconfig*', 'protocol/', 'host/test/hil/', 'host/test/bench/',
      'tools/hil.py', 'tools/hilrun/', 'tools/bench_fw.py', 'tools/s3_images.py', 'host/test/aux_bus_bench.py'),
     UNWIRED, None),
    # Smoke modules the HIL tests wrap; motor_smoke is also imported by four other smokes.
    (('host/test/motor_smoke.py',), UNWIRED,
     ('test_motor', 'test_aux', 'test_capture', 'test_servo', 'test_testgen')),
    (('host/test/loop_affinity_smoke.py',), UNWIRED, ('test_loop_affinity',)),
    (('host/test/servo_smoke.py',), NORMAL, ('test_servo',)),
    (('host/test/hardware_smoke.py',), NORMAL, ('test_hardware_smoke',)),
    (('host/test/imu_smoke.py',), NORMAL, ('test_imu',)),
    (('host/test/capture_smoke.py',), NORMAL, ('test_capture',)),
    (('host/test/testgen_smoke.py',), NORMAL, ('test_testgen',)),
    (('host/test/time_smoke.py',), NORMAL, ('test_time',)),
    (('host/test/identity_smoke.py',), NORMAL, ('test_identity',)),
    (('host/test/ota_smoke.py',), NORMAL, ('test_ota',)),
    (('host/test/aux_smoke.py', 'host/test/aux_hil_bench.py'), NORMAL, ('test_aux',)),
    (('host/test/*.py',), NORMAL, None),
    (S3_HWCAPS, NORMAL, None),
    (('firmware/components/mod_motor/', 'firmware/platforms/esp_idf/motor_hal/',
      'firmware/platforms/esp_idf/rotary_encoder_hal/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/motor_hw_idf.cpp', 'firmware/components/cascade/',
      'firmware/components/pid/', 'firmware/components/velocity_estimator/'), UNWIRED,
     ('test_motor', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_servo/', 'firmware/platforms/esp_idf/servo_hal/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/servo_hw_idf.cpp'), NORMAL,
     ('test_servo', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_imu_i2c/', 'firmware/components/imu_fusion/', 'vendor/xio_fusion/'), NORMAL,
     ('test_imu', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_bus/', 'firmware/components/bus_master/',
      'firmware/platforms/esp_idf/bus_master_idf/'), NORMAL,
     ('test_aux', 'test_imu', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_aux_link/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/reset_line_idf.cpp', 'aux_controller/'), NORMAL,
     ('test_aux', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_mock/',), NORMAL,
     ('test_core', 'test_capture', 'test_testgen', 'test_motor_mock', 'test_conformance')),
    (('host/cli/', 'host/libdrivelink/', 'firmware/'), NORMAL, None),
)
# What differs between the S3 images: a change here also runs the cases
# marked `generic` on that image. The sdkconfig fragments and partitions, the PSRAM and capture
# memory code, the pin-group logic (the PSRAM mode closing groups at boot, every
# check that takes the closed groups, the S3 pin groups in hwcaps) and the image
# builds. Each path is also in S3_RULES. Only the image fragments count:
# the bench and debug overlays are never built on generic.
GENERIC_PATHS = (
    *(f'{config.FW_S3}/{name}' for name in ('sdkconfig.defaults', 'sdkconfig.r8-xip', 'sdkconfig.r2-xip',
                                            'partitions.csv', 'main/app_descriptor.cpp', 'main/Kconfig.projbuild')),
    'firmware/platforms/esp_idf/core_os/src/core_os_idf.cpp',
    'firmware/platforms/esp_idf/core_os/src/device_identity.cpp',
    'firmware/components/core_os/include/core_os/memory.hpp',
    'firmware/components/core_os/include/core_os/capture_memory.hpp',
    *(f'firmware/components/core/{name}' for name in (
        'include/core/core_config.hpp', 'include/core/boot.hpp', 'src/boot.cpp', 'src/core.cpp',
        'include/core/link_settings.hpp', 'src/link_settings.cpp', 'include/core/layout_validation.hpp',
        'src/layout_validation.cpp', 'src/pending_layout.cpp', 'src/command_service.cpp',
        'src/command_system.cpp', 'src/command_layout.cpp', 'src/command_groups.cpp', 'src/command_describe.cpp',
        'priv_include/command_helpers.hpp')),
    *S3_HWCAPS,
    'tools/bench_fw.py', 'tools/s3_images.py',
)
# The H723's cases and everything they import: smoke_h723_cdc.py loads the uart_comm protocol helpers.
H723_PATHS = (f'{config.FW_H723}/', 'firmware/platforms/stm32/', 'firmware/components/', 'vendor/xio_fusion/',
              'firmware/test/uart_comm/smoke_protocol_firmware.py',
              'firmware/test/uart_comm/smoke_sources_firmware.py', 'protocol/', 'hwcaps/',
              'host/cli/', 'host/libdrivelink/', 'host/test/bench/',
              *(f'host/test/{name}.py' for name in (
                  'aux_bus_bench', 'aux_smoke', 'capture_smoke', 'hardware_smoke', 'identity_smoke', 'imu_smoke',
                  'motor_smoke', 'ota_smoke', 'servo_smoke', 'testgen_smoke', 'time_smoke')),
              'host/test/hil/pytest.ini', 'host/test/hil/*h723*', 'host/test/hil/*conformance*',
              *(f'host/test/hil/test_{name}.py' for name in (
                  'aux', 'capture', 'identity', 'imu', 'ota', 'servo', 'testgen', 'time')),
              'tools/stamp_h723_descriptor.py')
# H723 paths whose changes also need its `bench` image (hw_tests/D-68): the core with its safety, crash and
# watchdog code, the smokes and cases that inject their faults, with the helpers they import, and the
# runner, which builds and flashes that image.
H723_BENCH_PATHS = ('firmware/components/core/', 'firmware/components/core_os/', 'firmware/components/diag/',
                    'firmware/platforms/stm32/core_os/', 'firmware/platforms/stm32/iwdg/',
                    'firmware/platforms/stm32/cortex_m/', 'firmware/platforms/stm32/cortex_m7/',
                    f'{config.FW_H723}/src/platform_hooks.*', f'{config.FW_H723}/config/core_link_platform_config.hpp',
                    *(f'firmware/test/uart_comm/{name}.py' for name in (
                        'smoke_core_firmware', 'smoke_safety_firmware', 'smoke_h723_cdc', 'protocol')),
                    'host/test/bench/boards.py', 'host/test/loop_affinity_smoke.py', 'host/test/motor_smoke.py',
                    'host/test/hil/_helpers.py', 'host/test/hil/test_core.py', 'host/test/hil/test_h723.py',
                    'host/test/hil/test_loop_affinity.py', 'host/test/hil/test_motor.py',
                    'host/test/hil/stack_baseline_h723.json',
                    'tools/hil.py', 'tools/hilrun/', 'tools/bench_fw.py')
# H723 paths whose changes also need the measured cases.
H723_MEASURED_PATHS = ('firmware/platforms/stm32/tim/', 'firmware/platforms/stm32/gpio/',
                       'firmware/platforms/stm32/module_adapters/', 'firmware/components/mod_motor/',
                       'firmware/components/mod_servo/', 'fixture/', 'host/test/bench/fixture.py',
                       'host/test/bench/inventory.py', 'host/test/bench/h723_pins.py',
                       'host/test/hil/conftest.py', 'host/test/hil/_fixture_checks.py',
                       'host/test/hil/test_h723_fixture.py')
# H723 paths whose changes also need the recovery cases: the loader, the shared update library, the
# OTA backend, the fixture's reset and LED paths, and the files that hold the startup images' code
# (hw_tests/D-68).
H723_RECOVERY_PATHS = (f'{config.FW_H723}/bootloader/', f'{config.FW_H723}/app/main.cpp',
                       f'{config.FW_H723}/src/m7b_bench.*', f'{config.FW_H723}/CMakeLists.txt',
                       'firmware/platforms/stm32/core_os/src/kv_store_stm32.cpp', 'firmware/platforms/stm32/boot/',
                       'firmware/components/fw_update/', 'firmware/platforms/stm32/core_os/src/ota_stm32.cpp',
                       'firmware/platforms/stm32/flash/', 'fixture/', 'host/test/bench/fixture.py',
                       'host/test/bench/h723_led.py', 'host/test/bench/h723_recovery.py',
                       'host/test/bench/watchdog.py', 'host/test/hil/test_h723_recovery.py', 'tools/h723_ota.py')
# Every match counts here.
H723_RULES = ((H723_PATHS, NORMAL, None), (H723_BENCH_PATHS, UNWIRED, None),
              (H723_MEASURED_PATHS, Scope(UNWIRED.groups | {'measured'}, UNWIRED.images), None),
              (H723_RECOVERY_PATHS, Scope(UNWIRED.groups | {'recovery'}, UNWIRED.images), None))
# The full-only cases and the OTA case, about 7 min together, run on the H723 only when their own code
# changed: checklist ID -> that code (hw_tests/D-85). Each path is also in H723_RULES.
H723_OWN_CODE = {
    'HIL-CAPTURE-MOCK': ('firmware/components/core/src/capture_service.cpp',
                         'firmware/components/core/include/core/capture_service.hpp',
                         'firmware/components/core_os/include/core_os/capture_memory.hpp',
                         'firmware/components/core_os/include/core_os/gen/capture_limits.hpp',
                         'firmware/platforms/stm32/core_os/src/core_os_stm32.cpp',
                         'host/test/capture_smoke.py', 'host/test/hil/test_capture.py'),
    'HIL-TESTGEN-MOCK': ('firmware/components/core/src/testgen_service.cpp',
                         'firmware/components/core/include/core/testgen_service.hpp',
                         'host/test/testgen_smoke.py', 'host/test/capture_smoke.py',  # its divider_for
                         'host/test/hil/test_testgen.py'),
    'HIL-MOTOR-MOCK': ('firmware/components/mod_mock/', 'firmware/components/cascade/', 'firmware/components/pid/',
                       'firmware/components/velocity_estimator/', 'host/test/motor_smoke.py',
                       'host/test/hil/test_motor.py'),
    'HIL-OTA': ('firmware/components/fw_update/', 'firmware/components/core/src/ota_service.cpp',
                'firmware/components/core/include/core/ota_service.hpp',
                'firmware/components/core_os/include/core_os/ota.hpp',
                'firmware/platforms/stm32/core_os/src/ota_stm32.cpp', f'{config.FW_H723}/bootloader/',
                'host/test/bench/ota_return.py', 'host/test/ota_smoke.py', 'host/test/hil/test_ota.py'),
}
WIRED_AUX_NOTE = 'cases with a wired aux controller run with host/test/aux_hil_bench.py, not here'
WIRED_AUX_PATHS = ('firmware/components/mod_bus/', 'firmware/components/mod_aux_link/',
                   'firmware/components/bus_master/', 'firmware/platforms/esp_idf/bus_master_idf/',
                   'firmware/platforms/esp_idf/module_adapters_idf/src/reset_line_idf.cpp', 'aux_controller/')


@dataclass(frozen=True)
class Changed:
    """What changed since `base`, and the cases it selects: None when no rule matches."""
    selection: Selection | None
    base: str
    worktree: bool
    files: list[str]
    matched: list[str]
    notes: list[str]
    reason: str

    def to_dict(self):
        found = self.selection
        chosen = dict(groups=list(found.groups), images=[*found.images, *([GENERIC] if found.generic else [])],
                      only=found.only, without=sorted(found.without)) if found else dict(
                          groups=[], images=[], only=None, without=[])
        return dict(base=self.base, worktree=self.worktree, **chosen, files=self.files, matched=self.matched,
                    notes=self.notes, reason=self.reason)


def _decode_nul_paths(raw):
    text = raw.decode('utf-8', 'replace') if isinstance(raw, (bytes, bytearray)) else raw
    return [item for item in text.split('\0') if item]


def changed_files(base, *, worktree=False):
    """Return sorted POSIX repo-relative paths changed since `base...HEAD` (plus working tree when requested)."""
    # --no-renames lists both sides of a rename, so a moved file counts where it was too.
    paths = set(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z', f'{base}...HEAD')))
    if worktree:
        paths.update(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z', '--cached')))
        paths.update(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z')))
        paths.update(_decode_nul_paths(state.git('ls-files', '-z', '--others', '--exclude-standard')))
    return sorted(paths)


def _match_pattern(path, pattern):
    if pattern.endswith('/'):
        return path.startswith(pattern)
    if pattern.startswith('*.'):
        return path.endswith(pattern[1:])
    if '*' in pattern:
        return re.fullmatch('[^/]*'.join(map(re.escape, pattern.split('*'))), path) is not None
    return path == pattern


def matches(path, patterns):
    return any(_match_pattern(path, pattern) for pattern in patterns)


def _merge(scopes, generic):
    """All that the scopes select. The S3's measured cases with anything else mean every case, on every image."""
    if MEASURED in scopes and (len(set(scopes)) > 1 or generic):
        return WHOLE
    return Scope(frozenset().union(*(scope.groups for scope in scopes)),
                 frozenset().union(*(scope.images for scope in scopes)),
                 generic or any(scope.generic for scope in scopes))


def select_changed(base, *, worktree=False, files=None, kind=DEFAULT_KIND):
    """Map the paths changed since `base` to the cases of a board.

    A failing git diff raises RuntimeError: guessing could hide a needed run.
    """
    try:
        paths = sorted(set(files)) if files is not None else changed_files(base, worktree=worktree)
    except (OSError, subprocess.CalledProcessError) as exc:
        detail = getattr(exc, 'stderr', b'') or b''
        if isinstance(detail, (bytes, bytearray)):
            detail = detail.decode('utf-8', 'replace')
        raise RuntimeError(f'git diff failed: {detail.strip() or exc}; name the groups instead') from exc

    s3 = kind == DEFAULT_KIND
    rules = S3_RULES if s3 else H723_RULES
    hits = {}
    for path in paths:
        found = [] if matches(path, IGNORED) else [rule for rule in rules if matches(path, rule[0])]
        if found:
            hits[path] = found[:1] if s3 else found
    matched = list(hits)
    notes = [WIRED_AUX_NOTE] if any(matches(path, WIRED_AUX_PATHS) for path in matched) else []
    found = dict(base=base, worktree=bool(worktree), files=paths, matched=matched, notes=notes)
    if not hits:
        return Changed(None, reason='no changed path concerns the hardware tests', **found)
    scope = _merge([rule[1] for found_rules in hits.values() for rule in found_rules],
                   s3 and any(matches(path, GENERIC_PATHS) for path in matched))
    terms = [rule[2] for found_rules in hits.values() for rule in found_rules]
    left_out = frozenset() if s3 else frozenset(
        name for name, code in H723_OWN_CODE.items() if not any(matches(path, code) for path in matched))
    only = None if None in terms else ' or '.join(dict.fromkeys(term for group in terms for term in group))
    selection = Selection(kind, tuple(name for name in GROUPS if name in scope.groups),
                          tuple(name for name in IMAGE_ORDER if name in scope.images),
                          scope.generic, only, without=left_out)
    groups = 'every group' if scope.groups == WHOLE.groups else ', '.join(selection.groups)
    reason = (f'{len(matched)} of {len(paths)} changed files since {base} -> {groups}'
              + (f' (-k {only!r})' if only else '')
              + f' on {", ".join([*selection.images, *([GENERIC] if scope.generic else [])])}'
              + (f', without {", ".join(sorted(left_out))}' if left_out else ''))
    return Changed(selection, reason=reason, **found)
