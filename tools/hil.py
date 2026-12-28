#!/usr/bin/env python3
"""Run and review the DriveLink bare-board HIL suites."""
from __future__ import annotations

import argparse
from collections import Counter
from contextlib import ExitStack
import datetime
import json
import os
import re
from pathlib import Path
import shutil
import signal
import subprocess
import sys
from time import sleep

import bench_fw
import h723_ota
from validation import config, state, workspace

ROOT = config.ROOT
HOST_TEST = ROOT / 'host' / 'test'
HIL = HOST_TEST / 'hil'
HARDWARE_LOG = ROOT / 'plans' / 'hardware-log.md'
sys.path.insert(0, str(HOST_TEST))

from bench import (Device, Snapshot, as_endpoint, load_inventory, read_json, restore, save_recovery,
                   wait_until, write_json)
from bench.cli import CdcDevice
from bench.console import capture
from bench.inventory import list_boards
from bench.lock import (FIXTURE_LOCK_ENV, FIXTURE_OWNER_ENV, LOCK_ENV, OWNER_ENV, BenchLock, BenchLockError,
                        bench_lock_path, board_lock_path, fixture_lock_path, read_lock, recovery_path,
                        require_recovered, resource_lock_path)
from bench import swd
from bench.safety import check_identity, checked_board, snapshot_board, verify_snapshot
from bench.swd_dump import loader_copying, read_boot_record, summarize, take_dump
from bench.uart_hil import open_ready

# Images a case's @pytest.mark.hil names; each suite runs the cases of its images.
IMAGES = ('normal', 'bench', 'hil-app')
# The runner adds `generic`: the normal firmware on the generic S3 image, which
# runs the normal-image cases. Every other image is built on r8-xip, the image
# the bench board runs. runner image -> (bench_fw mode, S3 image or None).
GENERIC = 'generic'
BUILDS = {'normal': ('normal', bench_fw.DEFAULT_IMAGE), 'bench': ('bench', bench_fw.DEFAULT_IMAGE),
          'hil-app': ('hil-app', None),
          GENERIC: ('normal', 'generic')}
RUN_IMAGES = tuple(BUILDS)
# A release tag needs a passing nightly of its commit on both of these runner images.
RELEASE_IMAGES = ('normal', GENERIC)
# `recovery` is the H723's: its bare cases plus the fixture-driven recovery cases (M9c, multi_controller/D-153).
SUITES = {'bare': IMAGES[:1], 'bare-bench': IMAGES[:2], 'nightly': IMAGES,
          'aux-pair': (), 'fixture': IMAGES[:2], 'recovery': IMAGES[:1], 'nightly-recovery': IMAGES[:1]}
SUITE_RANK = {None: 0, 'bare': 1, 'bare-bench': 2, 'recovery': 2, 'fixture': 3, 'nightly': 4}
H723_RECOVERY_SUITES = ('recovery', 'nightly-recovery')
H723_RECOVERY_CASE = 'test_h723_recovery.py::'
H723_FIXTURE_CASE = 'test_h723_fixture.py::'
# Changed paths that never select a suite: docs, native and harness unit tests
# (hil-unit and CI cover them), and unit tests of the bench scripts.
AFFECTED_IGNORED = ('*.md', 'firmware/test/native/', 'host/test/hil/tests/', 'host/test/bench/tests/',
                    'host/test/test_*.py')
# The S3 board and MCU in hwcaps, the code that checks their pins, and the
# generator that emits their pin groups: compiled into the S3 firmware.
S3_HWCAPS = ('hwcaps/defs/boards/esp32s3_devkit.yaml', 'hwcaps/boards/board_esp32s3_devkit.cpp',
             'hwcaps/defs/mcus/esp32s3.yaml', 'hwcaps/mcus/mcu_esp32s3.cpp',
             'hwcaps/include/drivelink/hwcaps/board.hpp', 'hwcaps/include/drivelink/hwcaps/types.hpp',
             'hwcaps/include/drivelink/hwcaps/checker.hpp', 'hwcaps/include/drivelink/hwcaps/pin_set.hpp',
             'hwcaps/include/drivelink/hwcaps/drive.hpp', 'hwcaps/src/checker.cpp', 'hwcaps/src/drive.cpp',
             'hwcaps/src/find_first.hpp', 'hwcaps/src/mcu.cpp', 'tools/hwcaps/model.py', 'tools/hwcaps/emit_cpp.py')
# (patterns, suite, pytest -k terms or None for the full suite); the first match wins.
# A pattern ending in / is a prefix; * matches within one path segment.
AFFECTED_RULES = (
    (('fixture/', 'host/test/bench/fixture.py', 'host/test/hil/test_fixture.py'), 'fixture', None),
    (('host/test/hil/test_uart_comm.py', 'host/test/bench/uart_hil.py'), 'nightly', ('test_uart_comm',)),
    (('firmware/components/link/', 'firmware/platforms/esp_idf/uart_comm/',
      'firmware/test/uart_comm/', 'firmware/components/rtos_util/', 'firmware/components/os_base/',
      'firmware/platforms/esp_idf/rtos_util/', 'firmware/platforms/esp_idf/os_base/'), 'nightly', None),
    (('firmware/components/core/', 'firmware/components/core_os/', 'firmware/components/diag/',
      'firmware/platforms/esp_idf/core_os/',
      'firmware/platforms/esp_idf/core/', 'firmware/platforms/esp_idf/diag/',
      f'{config.FW_S3}/main/', f'{config.FW_S3}/CMakeLists.txt',
      f'{config.FW_S3}/partitions.csv', f'{config.FW_S3}/sdkconfig*', 'protocol/', 'host/test/hil/', 'host/test/bench/',
      'tools/hil.py', 'tools/bench_fw.py', 'tools/s3_images.py', 'host/test/aux_bus_bench.py'), 'bare-bench', None),
    # Smoke modules the HIL tests wrap; motor_smoke is also imported by four other smokes.
    (('host/test/motor_smoke.py',), 'bare-bench',
     ('test_motor', 'test_aux', 'test_capture', 'test_servo', 'test_testgen')),
    (('host/test/loop_affinity_smoke.py',), 'bare-bench', ('test_loop_affinity',)),
    (('host/test/servo_smoke.py',), 'bare', ('test_servo',)),
    (('host/test/hardware_smoke.py',), 'bare', ('test_hardware_smoke',)),
    (('host/test/imu_smoke.py',), 'bare', ('test_imu',)),
    (('host/test/capture_smoke.py',), 'bare', ('test_capture',)),
    (('host/test/testgen_smoke.py',), 'bare', ('test_testgen',)),
    (('host/test/time_smoke.py',), 'bare', ('test_time',)),
    (('host/test/identity_smoke.py',), 'bare', ('test_identity',)),
    (('host/test/ota_smoke.py',), 'bare', ('test_ota',)),
    (('host/test/aux_smoke.py', 'host/test/aux_hil_bench.py'), 'bare', ('test_aux',)),
    (('host/test/*.py',), 'bare', None),
    (S3_HWCAPS, 'bare', None),
    (('firmware/components/mod_motor/', 'firmware/platforms/esp_idf/motor_hal/',
      'firmware/platforms/esp_idf/rotary_encoder_hal/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/motor_hw_idf.cpp', 'firmware/components/cascade/',
      'firmware/components/pid/', 'firmware/components/velocity_estimator/'), 'bare-bench',
     ('test_motor', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_servo/', 'firmware/platforms/esp_idf/servo_hal/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/servo_hw_idf.cpp'), 'bare',
     ('test_servo', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_imu_i2c/', 'firmware/components/imu_fusion/', 'vendor/xio_fusion/'), 'bare',
     ('test_imu', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_bus/', 'firmware/components/bus_master/',
      'firmware/platforms/esp_idf/bus_master_idf/'), 'bare',
     ('test_aux', 'test_imu', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_aux_link/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/reset_line_idf.cpp', 'aux_controller/'), 'bare',
     ('test_aux', 'test_hardware_smoke', 'test_conformance')),
    (('firmware/components/mod_mock/',), 'bare',
     ('test_core', 'test_capture', 'test_testgen', 'test_motor_mock', 'test_conformance')),
    (('host/cli/', 'host/libdrivelink/', 'firmware/'), 'bare', None),
)
# What differs between the S3 images: a change here also runs the `bare` cases
# on generic. The sdkconfig fragments and partitions, the PSRAM and capture
# memory code, the pin-group logic (the PSRAM mode closing groups at boot, every
# check that takes the closed groups, the S3 pin groups in hwcaps) and the image
# builds. Each path is also in AFFECTED_RULES. Only the image fragments count:
# the bench and debug overlays are never built on generic.
AFFECTED_GENERIC = (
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
AFFECTED_NOTES = (
    (('firmware/components/mod_bus/', 'firmware/components/mod_aux_link/',
      'firmware/components/bus_master/', 'firmware/platforms/esp_idf/bus_master_idf/',
      'firmware/platforms/esp_idf/module_adapters_idf/src/reset_line_idf.cpp', 'aux_controller/'),
     'aux cases need the aux-pair suite (Phase E); deferred on a bare bench'),
)
# The H723 suite and everything it imports: smoke_h723_cdc.py loads the uart_comm protocol helpers,
# and the pin cases (test_h723_pins.py) run motor_smoke.
H723_AFFECTED = (f'{config.FW_H723}/', 'firmware/platforms/stm32/', 'firmware/components/', 'vendor/xio_fusion/',
                 'firmware/test/uart_comm/smoke_h723_cdc.py', 'firmware/test/uart_comm/protocol.py',
                 'firmware/test/uart_comm/smoke_protocol_firmware.py', 'protocol/', 'hwcaps/',
                 'host/cli/', 'host/libdrivelink/', 'host/test/bench/', 'host/test/time_smoke.py',
                 'host/test/motor_smoke.py',
                 'host/test/hil/conftest.py', 'host/test/hil/_helpers.py', 'host/test/hil/pytest.ini',
                 'host/test/hil/*h723*', 'host/test/hil/*conformance*',
                 'tools/hil.py', 'tools/bench_fw.py', 'tools/h723_ota.py', 'tools/stamp_h723_descriptor.py')
# H723 paths whose changes need the measured fixture suite (nightly, which also runs bare cases).
H723_FIXTURE_AFFECTED = ('firmware/platforms/stm32/tim/', 'firmware/platforms/stm32/gpio/',
                         'firmware/platforms/stm32/module_adapters/', 'firmware/components/mod_motor/',
                         'firmware/components/mod_servo/', 'fixture/', 'host/test/bench/fixture.py',
                         'host/test/bench/inventory.py', 'host/test/bench/h723_pins.py',
                         'host/test/hil/conftest.py', 'host/test/hil/test_h723_fixture.py')
# H723 paths whose changes need the recovery suite: the loader, the shared update library, the
# OTA backend and the fixture's reset and LED paths. Not in the nightly.
H723_RECOVERY_AFFECTED = (f'{config.FW_H723}/bootloader/', 'firmware/platforms/stm32/boot/',
                          'firmware/components/fw_update/', 'firmware/platforms/stm32/core_os/src/ota_stm32.cpp',
                          'firmware/platforms/stm32/flash/', 'fixture/', 'host/test/bench/fixture.py',
                          'host/test/bench/h723_led.py', 'host/test/bench/h723_recovery.py',
                          'host/test/hil/test_h723_recovery.py', 'tools/h723_ota.py')
EXIT = {'pass': 0, 'pass-after-rerun': 0, 'fail': 1, 'pending': 2, 'deferred': 2, 'error': 3}
PYTEST = [sys.executable, '-m', 'pytest', '-c', str(HIL / 'pytest.ini'), '-p', 'no:cacheprovider']


def timestamp():
    return datetime.datetime.now(datetime.timezone.utc)


def output(argv):
    return subprocess.check_output(argv, cwd=ROOT, encoding='utf-8', timeout=15).strip()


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


def select_affected(base, *, worktree=False, files=None, kind='esp32s3'):
    """Map changed repo paths to the minimum HIL suite and pytest `-k` expression.

    A failing git diff raises RuntimeError: guessing a suite could hide a needed run.
    """
    try:
        paths = sorted(set(files)) if files is not None else changed_files(base, worktree=worktree)
    except (OSError, subprocess.CalledProcessError) as exc:
        detail = getattr(exc, 'stderr', b'') or b''
        if isinstance(detail, (bytes, bytearray)):
            detail = detail.decode('utf-8', 'replace')
        detail = detail.strip() or str(exc)
        raise RuntimeError(f'git diff failed: {detail}; pass --suite instead') from exc

    suite = None
    full_suite = False
    generic = False
    terms = []
    matched = []
    notes = []
    suites = set()
    recovery = False
    rules = (((H723_FIXTURE_AFFECTED, 'nightly', None),
              (H723_RECOVERY_AFFECTED, 'recovery', None),
              (H723_AFFECTED, 'bare', None)) if kind == 'h723'
             else AFFECTED_RULES)
    for path in paths:
        if any(_match_pattern(path, pat) for pat in AFFECTED_IGNORED):
            continue
        rule_hit = next(((rule_suite, rule_terms) for patterns, rule_suite, rule_terms in rules
                         if any(_match_pattern(path, pat) for pat in patterns)), None)
        if rule_hit is None:
            continue
        matched.append(path)
        if kind == 'h723' and any(_match_pattern(path, pat) for pat in H723_RECOVERY_AFFECTED):
            recovery = True
        if kind != 'h723' and any(_match_pattern(path, pat) for pat in AFFECTED_GENERIC):
            generic = True
        rule_suite, rule_terms = rule_hit
        suites.add(rule_suite)
        if SUITE_RANK[rule_suite] > SUITE_RANK[suite]:
            suite = rule_suite
        if rule_terms is None:
            full_suite = True
        else:
            terms.extend(rule_terms)
        for patterns, note in AFFECTED_NOTES:
            if note not in notes and any(_match_pattern(path, pat) for pat in patterns):
                notes.append(note)

    if recovery and suite == 'nightly':
        suite = 'nightly-recovery'
    if 'fixture' in suites and (len(suites) > 1 or generic):
        suite = 'nightly'
    selection = {'base': base, 'worktree': bool(worktree), 'suite': suite, 'only': None, 'generic': generic,
                 'files': paths, 'matched': matched, 'notes': notes}
    if suite is None:
        return {**selection, 'reason': 'no HIL-affected paths changed'}
    only = None if full_suite else ' or '.join(dict.fromkeys(terms))
    scope = f'{suite}' + (f' (-k {only!r})' if only else ' (full suite)')
    if generic:
        scope += f' and its bare cases on {GENERIC}'
    return {**selection, 'only': only, 'reason': f'{len(matched)} affected file(s) since {base} -> {scope}'}


def runs_root(lock_path=None):
    """Run folders sit beside the shared lock, so they outlive a worktree."""
    return bench_lock_path(lock_path).parent


def begin_report(suite, runs):
    now = timestamp()
    head = output(['git', 'rev-parse', 'HEAD'])
    git = {'sha': head, 'branch': output(['git', 'rev-parse', '--abbrev-ref', 'HEAD']),
           'dirty': bool(output(['git', 'status', '--porcelain']))}
    runs.mkdir(parents=True, exist_ok=True)
    while True:
        run_id = f'{timestamp():%Y%m%d-%H%M%S}-{head[:7]}'
        directory = runs / run_id
        try:
            directory.mkdir()
            break
        except FileExistsError:
            sleep(.1)
    return directory, {'schema': 1, 'run': {'id': run_id, 'git': git, 'suite': suite,
                                           'started': now.isoformat(), 'ended': None},
                       'bench': {}, 'boards': {}, 'tests': [], 'stacks': {}, 'artifacts': [],
                       'restore': {'attempted': False}, 'errors': [], 'verdict': 'pending'}


def invoke(argv, logfile, *, timeout, env=None):
    with logfile.open('w', encoding='utf-8') as stream:
        stream.write(subprocess.list2cmdline(argv) + '\n')
        stream.flush()
        process = subprocess.Popen(argv, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT,
                                   env=env, start_new_session=os.name != 'nt')
        try:
            return process.wait(timeout)
        except (KeyboardInterrupt, subprocess.TimeoutExpired):
            if os.name != 'nt' and process.poll() is None:
                os.killpg(process.pid, signal.SIGINT)
            try:
                process.wait(20)
            except subprocess.TimeoutExpired:
                if os.name == 'nt':
                    subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)],
                                   stdout=stream, stderr=subprocess.STDOUT, timeout=15)
                else:
                    os.killpg(process.pid, signal.SIGKILL)
                process.wait(10)
            raise


def collect(directory, expression):
    path = directory / 'collection.json'
    argv = [*PYTEST, str(HIL), '--ignore=' + str(HIL / 'tests'), '--collect-only',
            '--hil-collect', str(path)]
    if expression:
        argv += ['-k', expression]
    code = invoke(argv, directory / 'collect.log', timeout=60)
    if code not in (0, 5):
        raise RuntimeError(f'pytest collection exited {code}; see collect.log')
    return read_json(path)


def selected(case, suite, kind='esp32s3'):
    if 'bench' not in case['targets'] or kind not in case.get('boards', ('esp32s3',)):
        return False
    needs = set(case['needs'])
    if suite == 'aux-pair':
        return 'aux-pair' in needs
    if suite == 'nightly-recovery' and kind != 'h723':
        return False
    if kind == 'h723' and case['nodeid'].startswith(H723_RECOVERY_CASE):
        # The recovery cases need the variant, fault and hang images that only the recovery suite builds.
        return suite in H723_RECOVERY_SUITES and case['image'] in SUITES[suite] and needs <= {'bare', 'fixture'}
    if suite == 'fixture':
        return 'fixture' in needs and case['image'] in SUITES[suite]
    if suite == 'recovery':  # the bare H723 cases run in the same run, on the restored A
        return kind == 'h723' and case['image'] in SUITES[suite] and needs <= {'bare'}
    return (case['image'] in SUITES[suite]
            and (suite in ('nightly', 'nightly-recovery') or needs <= {'bare'}))


def run_images(case, suite, kind='esp32s3', generic=False):
    """The runner images a collected case runs on, in order: none when the suite
    leaves it out, else its own image, then `generic` for a normal-image S3 case
    in a nightly, or a bare case of a `bare` or `bare-bench` run with `generic`."""
    if not selected(case, suite, kind):
        return ()
    images = (case['image'],)
    if kind == 'esp32s3' and case['image'] == 'normal' and (
            suite == 'nightly'
            or (generic and suite in ('bare', 'bare-bench') and set(case['needs']) <= {'bare'})):
        images += (GENERIC,)
    return images


def case_deferrals(case, inventory, ports, args, image=None):
    needs, drives, pool = case['needs'], case['drives'], case['pool']
    reasons = []
    if image == GENERIC and case['nodeid'].startswith('test_ota.py::'):
        reasons.append('OTA runs from the r8-xip normal image only')
    if set(needs) & {'aux-pair', 'motor', 'servo', 'imu'} or case['image'] not in IMAGES:
        reasons.append('equipment workflow outside the A3 main-board suite')
    missing = inventory.missing_tags(needs)
    if missing:
        reasons.append('missing equipment: ' + ', '.join(missing))
    if not ports['main']:
        reasons.append('main protocol port unavailable')
    if case['nodeid'].startswith(H723_FIXTURE_CASE) and not getattr(args, 'confirm_pins', False):
        reasons.append('pin-approval-required: pass --confirm-pins after verifying wired H723 fixture')
    if drives or pool:
        reasons.extend(inventory.unattended_pin_reasons(drives))
    if pool and len(inventory.pool_pins(pool[1])) < pool[0]:
        reasons.append(f'needs {pool[0]} eligible unconnected GPIOs for pool check')
    if case['nodeid'].startswith('test_ota.py::') and not args.ota_baseline:
        reasons.append('requires explicit IDF-built OTA baseline and candidate binaries')
    return reasons


def test_row(case, reasons, image=None):
    return dict(id=case['nodeid'], image=image or case['image'], checklist=case['checklist'],
                verdict='deferred' if reasons else 'pending', reasons=reasons,
                attempts=[], metrics={}, evidence=[], duration_s=0, rerun=False)


def connected_port(resolve):
    """The port that `resolve` returns, or None if it isn't there now (an explicit port may not exist)."""
    from serial.tools.list_ports import comports

    try:
        port = resolve()
    except RuntimeError:
        return None
    return port if port.casefold() in {found.device.casefold() for found in comports()} else None


def available_ports(inventory):
    return {'main': connected_port(inventory.main.protocol.resolve) if inventory.main.protocol else None,
            'aux_console': connected_port(inventory.aux.console.resolve) if inventory.aux else None,
            'fixture': connected_port(inventory.fixture.resolve_port) if inventory.fixture else None}


def cli_defaults(args):
    suffix = '.exe' if os.name == 'nt' else ''
    build = workspace.host_cli_path().parents[1]
    cli = workspace.host_cli_path(args.cli)
    if not cli.is_file():
        raise ValueError(f'host CLI missing: {cli}; build the host or supply --cli')
    probes = {}
    for name in ('async', 'link'):
        option = getattr(args, f'probe_{name}', None)
        path = option or build / 'test' / f'{name}_probe{suffix}'
        if option and not path.is_file():
            raise ValueError(f'probe missing: {path}')
        if path.is_file():
            probes[name] = path.resolve()
    return cli.resolve(), probes


def host_env():
    try:
        return workspace.host_runtime_env()  # Qt's MinGW runtime for the host programs
    except workspace.WorkspaceError as error:
        raise SystemExit(f'hil: {error}') from None


def stack_reference(path, kind='esp32s3'):
    reference = read_json(path)
    modes = {'normal'} if kind == 'h723' else {'normal', 'bench'}
    if (not isinstance(reference, dict) or set(reference) != modes
            or any(not isinstance(tasks, dict) or any(not name or type(value) is not int or value <= 1024
                       for name, value in tasks.items()) for tasks in reference.values())):
        raise ValueError(f'stack baseline for {kind} requires {sorted(modes)} maps of tasks to free bytes above 1024')
    return reference


def attempt_result(directory, batch, row, session, deferred):
    node = row['id']
    phases = session['results'].get(node, [])
    outcomes = {phase['phase']: phase['outcome'] for phase in phases}
    if node in deferred:
        verdict = 'deferred'
    elif node in session['guard_errors'] or outcomes.get('setup') == 'failed' or outcomes.get('teardown') == 'failed':
        verdict = 'error'
    elif outcomes.get('call') == 'failed':
        verdict = 'fail'
    elif outcomes == {'setup': 'passed', 'call': 'passed', 'teardown': 'passed'}:
        verdict = 'pass'
    else:
        verdict = 'error'
    metrics = {}
    files = [(batch / name).relative_to(directory).as_posix()
             for name in ('junit.xml', 'pytest.log', 'cli.jsonl', 'save-failures.jsonl') if (batch / name).is_file()]
    for record in batch.glob('*/evidence.json'):
        evidence = read_json(record)
        if evidence['nodeid'] != node:
            continue
        metrics.update(evidence['metrics'])
        files.append(record.relative_to(directory).as_posix())
        for name in evidence['files']:
            path = (record.parent / name).resolve()
            if path.is_relative_to(directory.resolve()) and path.is_file():
                files.append(path.relative_to(directory).as_posix())
            elif verdict == 'pass':
                verdict = 'error'
    return {'verdict': verdict, 'duration_s': sum(p['duration_s'] for p in phases),
            'phases': phases, 'reasons': deferred.get(node, []), 'metrics': metrics,
            'evidence': files, 'batch': batch.name}


class GuardedFlash:
    """A SlotFlash whose writes are recorded in the shared recovery record first.

    `mutated` turns true before any write or pytest batch can change the board,
    and goes back only when the flash child refused before opening the port.
    """

    def __init__(self, flash, guard, record):
        self.flash, self.guard, self.record = flash, guard, record

    @property
    def port(self):
        return self.flash.port

    def mark(self, value):
        if self.record.get('mutated') is not value:
            self.record['mutated'] = value
            write_json(self.guard, self.record)

    @property
    def used(self):
        return getattr(self.flash, 'used', None)

    def write(self, slot, image):
        """Write `image` and return the slot the board runs afterwards.

        An H723 OTA install flips the logical slot (multi_controller/D-140), so the recovery
        record follows it; the S3 writers and DFU keep the slot.
        """
        before = self.record.get('mutated', True)
        self.mark(True)
        try:
            new_slot = self.flash.write(slot, image)
        except bench_fw.FlashNotStarted:
            self.mark(before)
            raise
        if new_slot is not None and new_slot != slot:
            self.record['slot'] = new_slot
            write_json(self.guard, self.record)
            return new_slot
        return slot


def inventory_for_args(args):
    selection = getattr(args, 'board', None)
    path = workspace.inventory_path(args.inventory)
    return load_inventory(path, selection) if selection else load_inventory(path)


def selected_kind(args):
    kind = inventory_for_args(args).main.kind if getattr(args, 'board', None) else 'esp32s3'
    if kind not in ('esp32s3', 'h723'):
        raise ValueError(f'board {args.board!r} is an {kind}; the HIL runner drives the ESP32-S3 and the H723 '
                         '(flash the F411 with tools/bench_fw.py f411)')
    return kind


def device_for(board, cli, port, transcript):
    if board.kind == 'h723':
        return CdcDevice(cli, board.protocol, transcript=transcript, env=host_env())
    return Device(cli, as_endpoint(port), transcript=transcript, env=host_env())


def h723_flash(board, device, logfile, lock, mmap, image_sha):
    """The H723 writer: OTA when the running app takes it, else reboot-to-loader and DFU (multi_controller/D-146)."""
    dfu = bench_fw.H723Flash(board, device, logfile, lock, mmap, image_sha)
    return h723_ota.H723OtaFlash(dfu, board, device, logfile, lock, mmap, image_sha)


def board_unchanged(device, snapshot, slot, original_sha, kind='esp32s3'):
    """Verify the board still runs its preflight app, slot and saved layout."""
    _, _, ota = checked_board(device, snapshot.device_id, kind)
    if ota['running_slot'] != slot or ota['elf_sha256'] != original_sha:
        raise RuntimeError('board firmware or active slot differs from preflight')
    verify_snapshot(device, snapshot)


class Run:
    def __init__(self, args, directory, report):
        self.args, self.directory, self.report = args, directory, report
        self.device = self.lock = self.fixture_lock = self.snapshot = self.flash = None
        self.images = {}
        self.active = None
        self.slot = None
        self.guard = None
        self.kind = 'esp32s3'

    def note(self, message):
        print(message, flush=True)
        with (self.directory / 'runner.log').open('a', encoding='utf-8') as stream:
            stream.write(f'{timestamp().isoformat()} {message}\n')

    def error(self, exc):
        self.report['errors'].append(str(exc))
        self.note(f'ERROR {exc}')

    def execute(self, lock):
        self.lock = lock
        args = self.args
        inventory = inventory_for_args(args)
        board = inventory.main
        self.kind = board.kind
        if self.kind != self.report['run'].get('board_kind', 'esp32s3'):
            raise RuntimeError('selected board kind changed while acquiring the lock')
        require_recovered(lock.path, self.kind)
        if self.kind == 'h723' and args.ota_baseline:
            raise ValueError('explicit OTA images are supported only on the ESP32-S3')
        self.report['bench'] = dict(name=inventory.name, inventory_sha=inventory.sha256,
                                    harness=inventory.harness.revision, tags=inventory.equipment.tags)
        owner = lock.info.to_dict()
        owner.pop('token')
        stale = lock.stale_takeover
        if stale is not None:
            previous = stale['previous'].copy()
            previous.pop('token')
            stale = dict(stale, previous=previous)
        self.report['bench'].update(lock=owner, stale_takeover=stale)
        reasons = inventory.unattended_pin_reasons(())
        if reasons:
            raise RuntimeError('; '.join(reasons))
        rows = self.report['tests']
        if getattr(args, 'build_host', False):
            self.note('Validating Windows host tools')
            self.report['run']['host_build'] = 'failed'
            result = invoke([sys.executable, str(ROOT / 'tools' / 'validate.py'),
                             '--only', 'host-win', '--force'],
                            self.directory / 'host-validation.log', timeout=5400)
            if result:
                raise RuntimeError(f'host-win validation failed (exit {result}); see host-validation.log')
            self.report['run']['host_build'] = 'passed'
        generic = getattr(args, 'generic', False)
        if generic and self.kind != 'esp32s3':
            raise ValueError(f'the {GENERIC} image is ESP32-S3 only')
        cases = [(case, image) for case in collect(self.directory, args.only)
                 for image in run_images(case, args.suite, self.kind, generic)]
        ports = available_ports(inventory)
        self.report['boards']['main'] = dict(kind=self.kind, name=board.name, device_id=board.device_id,
                                             port=ports['main'], images=[])
        fixture_selected = [case for case, _ in cases if 'fixture' in case['needs']]
        for case, image in cases:
            missing = case_deferrals(case, inventory, ports, args, image)
            rows.append(test_row(case, missing, image))
        if not rows:
            self.report['run']['note'] = (f'{args.suite}: automation deferred until qualified cases exist'
                                          if not SUITES[args.suite] else f'no collected cases for suite {args.suite}')
        if self.kind == 'h723' and not ports['main']:
            self.report['run']['note'] = 'selected H723 CDC port unavailable'
        if not any(row['verdict'] == 'pending' for row in rows):
            return
        pending_fixture = [
            case for (case, _), row in zip(cases, rows, strict=True)
            if 'fixture' in case['needs'] and row['verdict'] == 'pending'
        ]
        fixture_pending = bool(pending_fixture)
        if fixture_pending and fixture_selected:
            needs_signals = any(not case['nodeid'].startswith(H723_RECOVERY_CASE)
                                for case in pending_fixture)
            fix_reasons = inventory.fixture_qualification_reasons(signals=needs_signals)
            if not ports.get('fixture'):
                fix_reasons.append('fixture CDC port unavailable')
            if fix_reasons:
                raise RuntimeError('qualified fixture coverage failure: ' + '; '.join(fix_reasons))
            assert inventory.fixture is not None
            self.report['boards']['fixture'] = dict(
                board_id=inventory.fixture.board_id,
                port=ports['fixture'],
            )
        cli, self.probes = cli_defaults(args)
        # Recovery needs this exact CLI: the nightly may rebuild the checkout it came from.
        self.cli = retain_cli(cli, self.directory)
        self.inventory = inventory
        self.device = device_for(board, self.cli, ports['main'], self.directory / 'runner-cli.jsonl')
        info, instances, ota = checked_board(self.device, board.device_id, self.kind)
        self.active, self.slot = ota['elf_sha256'], ota['running_slot']
        self.snapshot = snapshot_board(self.device, info, instances)
        baseline = args.stack_baseline or HIL / ('stack_baseline_h723.json' if self.kind == 'h723'
                                                 else 'stack_baseline.json')
        if self.kind == 'h723':
            stack_reference(baseline, self.kind)
        else:
            stack_reference(baseline)
        self.stack_file = self.directory / 'stack_baseline.json'
        shutil.copyfile(baseline, self.stack_file)

        flash, artifacts = self.prepare_flash(ports['main'], rows)
        snapshot_file = self.directory / 'snapshot.json'
        save_recovery(snapshot_file, self.snapshot)
        _, _, current = checked_board(self.device, board.device_id, self.kind)
        if (current['running_slot'], current['elf_sha256']) != (self.slot, self.active):
            raise RuntimeError('board firmware or active slot changed during the builds')
        verify_snapshot(self.device, self.snapshot)
        self.guard = recovery_path(lock.path, self.kind)
        command = [sys.executable, str(Path(__file__).resolve()), 'recover', self.directory.name,
                   '--lock-path', str(lock.path), '--board', board.name, '--inventory', str(inventory.path)]
        self.recovery = dict(run=str(self.directory.resolve()), inventory=str(inventory.path),
                             inventory_sha=inventory.sha256, device_id=board.device_id, board=board.name,
                             kind=self.kind, cli=str(self.cli), cli_sha256=file_sha(self.cli), slot=self.slot,
                             normal_sha=self.images['normal'].elf_sha, original_sha=self.active, mutated=False,
                             **artifacts, command=subprocess.list2cmdline(command))
        write_json(self.guard, self.recovery)
        self.flash = GuardedFlash(flash, self.guard, self.recovery)
        with ExitStack() as fix_stack:
            if fixture_pending:
                # Acquire fixture.lock strictly after bench.lock and release it before bench.lock.
                self.fixture_lock = fix_stack.enter_context(
                    BenchLock(fixture_lock_path(), command=f'hil.py {args.suite}')
                )
            try:
                for mode in self.images:
                    group = [row for row in rows if row['image'] == mode and row['verdict'] == 'pending']
                    if group:
                        self.switch(mode)
                        if args.suite == 'nightly-recovery':
                            recovery_rows = [row for row in group if row['id'].startswith(H723_RECOVERY_CASE)]
                            normal_rows = [row for row in group if not row['id'].startswith(H723_RECOVERY_CASE)]
                            if normal_rows:
                                self.run_group(mode, normal_rows, f'{mode}-initial')
                            if recovery_rows:
                                self.verify(mode)
                                self.run_group(mode, recovery_rows, f'{mode}-recovery')
                        else:
                            self.run_group(mode, group, f'{mode}-initial')
                        self.rerun_failed(mode, group)
            finally:
                self.restore()
                self.fixture_lock = None

    def rerun_failed(self, mode, group):
        """Run each failed case of the group once more."""
        def recovery(row):
            return row['id'].startswith(H723_RECOVERY_CASE)

        for index, row in enumerate(group, 1):
            if row['verdict'] == 'fail':
                if not recovery(row) and any(map(recovery, group)):
                    self.reboot('the recovery cases installed updates')
                self.verify(mode)
                self.run_group(mode, [row], f'{mode}-rerun-{index}')

    def prepare_flash(self, port, rows):
        logfile = self.directory / 'flash.log'
        board = self.inventory.main
        if self.kind == 'h723':
            self.note('Building H723 normal app')
            bench_fw.find_stm32_programmer()
            built = bench_fw.build_h723_app(self.directory / 'build-normal.log')
            normal = self.directory / 'normal.bin'
            shutil.copyfile(built.path, normal)
            self.images['normal'] = bench_fw.h723_app_image(normal)
            mmap_file = self.directory / 'memory_map.json'
            shutil.copyfile(bench_fw.H723_FIRMWARE / 'memory_map.json', mmap_file)
            loader = self.directory / 'loader.bin'  # for a rescue of a board whose loader is gone (hw_tests/D-61)
            shutil.copyfile(built.path.with_name('drivelink_h723_loader.bin'), loader)
            image_sha = file_sha(normal)
            if any(row['verdict'] == 'pending' and row['id'].startswith(H723_RECOVERY_CASE) for row in rows):
                # Image B and the startup-fault images, beside normal.bin for --h723-images.
                for mode in ('variant', 'fault', 'hang'):
                    self.note(f'Building H723 {mode} app')
                    built = bench_fw.build_h723_app(self.directory / f'build-{mode}.log', mode)
                    shutil.copyfile(built.path, self.directory / f'{mode}.bin')
            flash = h723_flash(board, self.device, logfile, self.lock, read_json(mmap_file), image_sha)
            return flash, dict(memory_map_sha=file_sha(mmap_file), normal_bin_sha=image_sha,
                               loader_bin_sha=file_sha(loader))
        for name in RUN_IMAGES:
            if name == 'normal' or any(row['image'] == name and row['verdict'] == 'pending' for row in rows):
                mode, image = BUILDS[name]
                self.note(f'Building {name}' + (f' ({mode} on {image})' if image else ''))
                logfile = self.directory / f'build-{name}.log'
                built = (bench_fw.build_app(mode, logfile, image=image) if image
                         else bench_fw.build_app(mode, logfile))
                copy = self.directory / f'{name}.bin'
                shutil.copyfile(built.path, copy)
                self.images[name] = bench_fw.app_image(copy)
        if self.args.ota_baseline:
            self.check_ota_images()
        table = self.directory / 'partition-table.bin'
        # Built with the normal image above; every S3 image shares the 4 MB table.
        shutil.copyfile(bench_fw.partition_table(BUILDS['normal'][1]), table)
        flash = bench_fw.SlotFlash(port, board.device_id, table, logfile, lock=self.lock)
        return flash, dict(partition_sha=file_sha(table))

    def check_ota_images(self):
        a, b = (bench_fw.app_image(path) for path in (self.args.ota_baseline, self.args.ota_candidate))
        if (a.project != 'drivelink_v2' or b.project != a.project
                or a.elf_sha != self.images['normal'].elf_sha or a.elf_sha == b.elf_sha
                or a.version == b.version):
            raise ValueError('OTA requires the built normal baseline and a distinct production candidate')

    def switch(self, mode):
        image = self.images[mode]
        flashed = image.elf_sha != self.active
        self.note(f'{mode}: {"flashing confirmed app slot" if flashed else "ELF already matches"}')
        if flashed:
            # A failed flash leaves the active app unknown until it is read back.
            self.active = None
            self.slot = self.flash.write(self.slot, image)
        elif self.kind == 'h723':
            self.reboot('it may still be in the boot that confirmed this image')
        self.verify(mode)
        self.active = image.elf_sha
        entry = dict(mode=mode, elf_sha=image.elf_sha, version=image.version, flashed=flashed, slot=self.slot)
        if flashed and self.flash.used:
            entry['via'] = self.flash.used
        self.report['boards']['main']['images'].append(entry)

    def reboot(self, reason):
        """Start an ordinary boot: one that confirmed an OTA update has less stack left (hw_tests/D-60)."""
        self.note(f'Rebooting the board: {reason}')
        self.device.reboot(save=False)

    def verify(self, mode):
        if mode == 'hil-app':
            serial_port, _ = open_ready(self.flash.port)
            serial_port.close()
        else:
            _, _, ota = checked_board(self.device, self.inventory.main.device_id, self.kind)
            if ota['running_slot'] != self.slot or ota['elf_sha256'] != self.images[mode].elf_sha:
                raise RuntimeError(f'{mode}: unexpected active firmware or OTA slot')
            verify_snapshot(self.device, self.snapshot)

    def run_group(self, mode, rows, name):
        batch = self.directory / name
        batch.mkdir()
        # `generic` runs normal-image cases: pytest sees the normal image, built on generic.
        marker, firmware = ('normal' if mode == GENERIC else mode), BUILDS[mode][1]
        argv = [*PYTEST, '-s', '--target', 'bench', '--image', marker, '--inventory', str(self.inventory.path),
                '--inventory-sha', self.inventory.sha256, '--run-snapshot', str(self.directory / 'snapshot.json'),
                '--image-sha', self.images[mode].elf_sha, '--image-slot', str(self.slot),
                '--lock-held', '--lock-path', str(self.lock.path), '--cli', str(self.cli),
                '--evidence', str(batch), '--junitxml', str(batch / 'junit.xml')]
        if self.inventory.main.name != 'main' or self.kind == 'h723':
            argv += ['--board', self.inventory.main.name]
        if self.kind == 'esp32s3' and firmware:
            argv += ['--firmware', firmware]
        for probe, path in self.probes.items():
            argv += [f'--probe-{probe}', str(path)]
        recovery_group = self.kind == 'h723' and any(row['id'].startswith(H723_RECOVERY_CASE) for row in rows)
        if recovery_group:
            argv += ['--h723-images', str(self.directory)]
        if getattr(self.args, 'confirm_pins', False):
            argv.append('--confirm-pins')
        if self.args.ota_baseline and mode != GENERIC:
            argv += ['--ota-baseline', str(self.args.ota_baseline.resolve()),
                     '--ota-candidate', str(self.args.ota_candidate.resolve())]
        argv += [str(HIL / row['id']) for row in rows]
        self.note(f'{name}: {len(rows)} selected')
        self.flash.mark(True)  # tests change the layout and may reboot the board
        lock_env = 'DRIVELINK_H723_BENCH_LOCK' if self.kind == 'h723' else LOCK_ENV
        env = {**host_env(), OWNER_ENV: self.lock.info.token, lock_env: str(self.lock.path),
               'DRIVELINK_HIL_CLI_LOG': str(batch / 'cli.jsonl'),
               'DRIVELINK_HIL_LAYOUT_RECOVERY': str(batch / 'layout-recovery.json'),
               'DRIVELINK_HIL_STACK_BASELINE': str(self.stack_file)}
        if self.fixture_lock is not None:
            env[FIXTURE_LOCK_ENV] = str(self.fixture_lock.path)
            env[FIXTURE_OWNER_ENV] = self.fixture_lock.info.token
        # The recovery cases run several installs each, near-capacity one included.
        timeout = 3 * 3600 if recovery_group else 1800
        code = invoke(argv, batch / 'pytest.log', timeout=timeout, env=env)
        if not (batch / 'session.json').is_file() or not (batch / 'junit.xml').is_file():
            raise RuntimeError(f'{name}: pytest infrastructure failed (exit {code}); see {batch}')
        session = read_json(batch / 'session.json')
        deferred = {item['nodeid']: item['reasons'] for item in read_json(batch / 'deferred.json')['deferred']}
        for row in rows:
            if row['id'] not in session['results'] and row['id'] not in deferred:
                continue
            attempt = attempt_result(self.directory, batch, row, session, deferred)
            row['attempts'].append(attempt)
            row['rerun'] = len(row['attempts']) == 2
            outcome = attempt['verdict']
            row['verdict'] = 'pass-after-rerun' if outcome == 'pass' and row['rerun'] else outcome
            if row['rerun'] and outcome == 'deferred':
                row['verdict'] = 'fail'
            row['reasons'].extend(attempt['reasons'])
            row['duration_s'] += attempt['duration_s']
            row['metrics'] = attempt['metrics']
            row['evidence'].extend(attempt['evidence'])
            if 'stacks' in attempt['metrics']:
                minimum = self.report['stacks'].setdefault('main', {}).setdefault(mode, {})
                for task, free in attempt['metrics']['stacks'].items():
                    minimum[task] = min(minimum.get(task, free), free)
        if code not in (0, 1) or session['guard_errors'] or any(row['verdict'] in ('pending', 'error') for row in rows):
            raise RuntimeError(f'{name}: setup, cleanup or evidence failed; see {batch}')

    def restore(self):
        self.note('Restoring normal firmware and verifying the saved board state')
        restore = self.report['restore']
        restore.update(attempted=True, image='normal', image_verified=False, layout_verified=False,
                       disarmed=False, bench_refused=False)
        try:
            if self.kind == 'h723':
                self.dump_silent_board()
                self.flash.flash.allow_existing_dfu = self.recovery.get('mutated', True)
                recovery_selected = any(row['id'].startswith(H723_RECOVERY_CASE) and row['verdict'] != 'deferred'
                                        for row in self.report['tests'])
                if (self.flash.flash.allow_existing_dfu and self.args.suite in H723_RECOVERY_SUITES
                        and recovery_selected and self.fixture_lock is not None
                        and h723_reach_dfu(self.inventory, self.lock, self.directory / 'flash.log')):
                    self.note('The loader was holding; the fixture double NRST brought it into ROM DFU (multi_controller/D-150)')
            restore_board(self.device, self.flash, self.slot, self.images['normal'], self.snapshot, restore,
                          recovery_root=self.directory, kind=self.kind)
        except Exception as exc:
            self.error(exc)
            if not self.recovery.get('mutated', True) and self.unchanged():
                return
            self.retain()
        except BaseException:
            self.error('restore interrupted')
            self.retain()
            raise
        else:
            self.guard.unlink()

    def dump_silent_board(self):
        """Read an H723 that stopped answering over ST-Link before the restore resets it (hw_tests/D-24)."""
        try:
            self.device.connect(timeout=6)
            return
        except AssertionError as exc:
            if not getattr(exc, 'no_reply', False):
                return  # it answered, or another program has its port: the restore will name it
        name = 'swd-dump.json'
        dump = dump_board(self.inventory.path, self.directory / name, 'hil.py dump', self.note)
        if dump:
            self.report['dump'] = dict(file=name, summary=summarize(dump))

    def unchanged(self):
        """Clear the record when nothing changed the board and it still matches preflight."""
        try:
            board_unchanged(self.device, self.snapshot, self.slot, self.recovery['original_sha'], self.kind)
        except Exception as exc:
            self.error(f'unchanged-board check failed: {exc}')
            return False
        self.report['restore']['unchanged_verified'] = True
        self.guard.unlink()
        self.note('No write or test changed the board; it still matches preflight. Recovery record cleared.')
        return True

    def retain(self):
        restore = self.report['restore']
        restore['recovery'] = self.recovery['command']
        self.note(f"Recovery record retained at {self.guard}. Run {restore['recovery']}")


def repair_test_layout(device, recovery_root, device_id):
    if recovery_root is None:
        return False
    records = sorted([*recovery_root.glob('*/layout-recovery.json'),
                      *recovery_root.glob('*/*/aux_recovery.json')])
    if not records:
        return False
    if len(records) != 1:
        raise RuntimeError('multiple test layout recovery records remain; reconcile them before recovery')
    saved = Snapshot.from_json(read_json(records[0]))
    if saved.device_id != device_id:
        raise RuntimeError(f'test recovery record has the wrong device ID: {records[0]}')
    restore(device, saved, allow_safe_mode=True, abort_capture=True)
    records[0].rename(records[0].with_suffix('.restored.json'))
    return True


def restore_board(device, flash, slot, normal, snapshot, result, *, recovery_root=None, kind='esp32s3'):
    try:
        info = device.connect(timeout=6)
    except AssertionError:
        info = None
    if info:
        check_identity(info, snapshot.device_id, kind)
    ota = device('ota-status') if info else None
    if ota and kind == 'h723' and not ota['pending_confirm'] and ota['running_slot'] == ota['boot_slot']:
        # The H723's slot is only the journal's generation bit (multi_controller/D-140): an install
        # that a power cut or a lost host left for the loader to finish may have
        # flipped it. An upload the loader never committed is released first.
        slot = ota['running_slot']
        if ota['state'] != 0:
            device('ota-abort')
            ota = device('ota-status')
    if ota and (ota['running_slot'] != slot or ota['boot_slot'] != slot
                or ota['state'] != 0 or ota['pending_confirm']):
        raise RuntimeError('OTA state or active slot changed; inspect it before recovery')
    if not ota or ota['elf_sha256'] != normal.elf_sha:
        if info and device('status')['arm_state'] != 0:
            # DISARM is always accepted. A latched fault (2) is disarmed, and
            # the reboot after the flash clears the latch.
            try:
                device('disarm')
                wait_until(lambda: device('status')['arm_state'] in (0, 2), 'disarmed or faulted state', timeout=3)
            except AssertionError:
                if (not repair_test_layout(device, recovery_root, snapshot.device_id)
                        or device('status')['arm_state'] not in (0, 2)):
                    raise RuntimeError('device is not disarmed; resolve its state before flashing') from None
        written = flash.write(slot, normal)
        slot = slot if written is None else written
    result['slot'] = slot
    info = device.connect()
    check_identity(info, snapshot.device_id, kind)
    ota = device('ota-status')
    if (ota['elf_sha256'] != normal.elf_sha
            or ota['running_slot'] != slot or ota['boot_slot'] != slot or ota['pending_confirm']
            or ota['state'] != 0):
        raise RuntimeError('normal app identity could not be verified')
    result['image_verified'] = True
    repair_test_layout(device, recovery_root, snapshot.device_id)
    checked_board(device, snapshot.device_id, kind)
    result['disarmed'] = True
    verify_snapshot(device, snapshot)
    result['layout_verified'] = True
    refusal = device('bench-crash', code=5)
    if (refusal.get('result'), refusal.get('detail')) != (1, 9):
        raise RuntimeError(f'normal firmware did not explicitly refuse bench-crash: {refusal}')
    result['bench_refused'] = True


def overall(report):
    values = {row['verdict'] for row in report['tests']}
    if report['errors'] or 'error' in values:
        return 'error'
    if 'fail' in values:
        return 'fail'
    if 'pass-after-rerun' in values:
        return 'pass-after-rerun'
    if 'pass' in values:
        return 'pass'
    return 'pending' if 'pending' in values else 'deferred'


def summary(report):
    counts = Counter(row['verdict'] for row in report['tests'])
    reruns = sum(1 for row in report['tests'] if row.get('rerun'))
    text = ', '.join(f'{number} {name}' for name, number in sorted(counts.items())) or 'no cases'
    return text + (f'; {reruns} rerun' + ('s' if reruns != 1 else '') if reruns else '')


def case_history(root, kind):
    """Count the runs, failures and reruns of every case over the kept runs of a board kind.

    A run counts for a case that started, once for each image it ran on; `failed` is
    its final verdict. A folder without a readable report is left out.
    """
    history = {}
    for path in sorted(root.glob('*/report.json')):
        try:
            report = read_json(path)
            if report['run'].get('board_kind', 'esp32s3') != kind:
                continue
            rows = [(row['id'], row['verdict'], bool(row.get('rerun'))) for row in report['tests'] if row['attempts']]
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            continue
        for case, verdict, rerun in rows:
            counts = history.setdefault(case, dict(runs=0, failed=0, reruns=0))
            counts['runs'] += 1
            counts['failed'] += verdict in ('fail', 'error')
            counts['reruns'] += rerun
    return history


def add_history(report, root, kind):
    """Give each case that failed or was rerun its counts over the kept runs, this one included."""
    unstable = [row for row in report['tests'] if row['attempts'] and (row['rerun'] or row['verdict'] in ('fail', 'error'))]
    history = case_history(root, kind) if unstable else {}
    for row in unstable:
        if row['id'] in history:
            row['history'] = history[row['id']]


def history_line(case, counts):
    return f"{case}: {counts['runs']} runs, {counts['failed']} failed, {counts['reruns']} reruns"


def reruns_cmd(args):
    """List the cases of a board kind that failed or were rerun, the most reruns first."""
    kind = selected_kind(args)
    history = case_history(runs_root(args.lock_path), kind)
    unstable = {case: counts for case, counts in history.items() if counts['failed'] or counts['reruns']}
    for case, counts in sorted((history if args.all else unstable).items(),
                               key=lambda item: (-item[1]['reruns'], -item[1]['failed'], item[0])):
        print(history_line(case, counts))
    print(f'{len(unstable)} of {len(history)} {kind} cases failed or needed a rerun in the kept runs')
    return 0


def run(args):
    affected_base = getattr(args, 'affected', None)
    selection = None
    ci_result = getattr(args, 'ci_result', None)
    kind = selected_kind(args)
    if getattr(args, 'generic', False) and kind != 'esp32s3':
        raise ValueError(f'the {GENERIC} image is ESP32-S3 only')
    if getattr(args, 'suite', None) == 'nightly-recovery' and kind != 'h723':
        raise ValueError('nightly-recovery is H723 only')
    if affected_base is not None:
        selection = select_affected(affected_base, worktree=getattr(args, 'worktree', False), kind=kind)
        for note in selection['notes']:
            print(f'NOTE {note}', flush=True)
        if selection['suite'] is None:
            # Nothing to run: no run folder, no report, no hardware-log row.
            print(f"nothing to run: {selection['reason']}", flush=True)
            if ci_result:
                write_json(ci_result, {'status': 'empty'})
            return 0
        args.suite = selection['suite']
        args.only = selection['only']
        args.generic = selection.get('generic', False)
    elif not getattr(args, 'suite', None):
        args.suite = 'bare'
    lock = BenchLock(board_lock_path(kind, args.lock_path))
    with ExitStack() as stack:
        try:
            stack.enter_context(lock)
        except (BenchLockError, OSError) as exc:
            if ci_result and isinstance(exc, BenchLockError) and exc.owner is not None:
                write_json(ci_result, {'status': 'busy'})
                print('Skipped: bench busy', flush=True)
                return 0
            return run_with_report(args, selection, lock, kind=kind, lock_error=exc)
        return run_with_report(args, selection, lock, kind=kind)


def run_with_report(args, selection, lock, *, kind='esp32s3', lock_error=None):
    directory, report = begin_report(args.suite, lock.path.parent)
    report['run']['board_kind'] = kind
    report['run']['only'] = getattr(args, 'only', None)
    if selection is not None:
        report['run']['affected'] = selection
    runner = Run(args, directory, report)
    write_json(directory / 'report.json', report)
    try:
        if lock_error is not None:
            raise lock_error
        runner.execute(lock)
    except (Exception, KeyboardInterrupt) as exc:
        runner.error('interrupted' if isinstance(exc, KeyboardInterrupt) else exc)
    finally:
        report['run']['ended'] = timestamp().isoformat()
        report['verdict'] = overall(report)
        report['artifacts'] = sorted(path.relative_to(directory).as_posix()
                                     for path in directory.rglob('*') if path.is_file()
                                     and path.name != 'report.json')
        write_json(directory / 'report.json', report)
        add_history(report, directory.parent, kind)  # reads the report just written
        write_json(directory / 'report.json', report)
        for row in report['tests']:
            if 'history' in row:
                print('Kept runs of ' + history_line(row['id'], row['history']))
        print(f"{report['verdict']} ({summary(report)}): {directory / 'report.json'}")
    if ci_result := getattr(args, 'ci_result', None):
        write_json(ci_result, {'status': 'reported', 'report_dir': str(directory),
                               'verdict': report['verdict']})
    return EXIT[report['verdict']]


def file_sha(path):
    import hashlib

    return hashlib.sha256(path.read_bytes()).hexdigest()


def retain_cli(cli, directory):
    """Copy the host CLI into the run folder so recovery uses the same binary."""
    retained = directory / 'host-cli' / Path(cli).name
    retained.parent.mkdir(exist_ok=True)
    shutil.copyfile(cli, retained)
    shutil.copymode(cli, retained)
    return retained


def recorded_cli(record):
    """Return the CLI a recovery record names, refusing one that changed since the run."""
    cli = Path(record['cli'])
    if 'cli_sha256' in record and (not cli.is_file() or file_sha(cli) != record['cli_sha256']):
        raise ValueError(f'recovery CLI {cli} is missing or differs from the run; restore the retained run folder')
    return cli


def run_directory(arg, lock_path=None):
    path = Path(arg)
    if not path.is_absolute() and len(path.parts) == 1:
        path = runs_root(lock_path) / path
    return path.resolve()


def h723_reach_dfu(inventory, lock, log_path, *, open_fixture=None, programmer=None, sleep=sleep,
                   hold_wait_s=None):
    """Bring an H723 that holds in the loader into ROM DFU with the fixture's double NRST (multi_controller/D-150).

    Only when the inventory binds the fixture to the H723, neither the CDC port nor a ROM DFU device is
    present, and the fixture's LED trace shows a loader blink code within `hold_wait_s` (an erased app,
    the 3-fault or 3-hang hold, an image the loader refused). A board still installing, rolling back or
    restarting a fault image shows no hold and is left alone: a double NRST would only resume or restart
    it, and on an unconfirmed image it starts a rollback. Returns whether it pulsed.
    """
    from bench import h723_recovery
    from bench.fixture import open_fixture_for_reset
    from bench.inventory import PortUnavailable

    fixture = inventory.fixture
    if inventory.main.kind != 'h723' or fixture is None or 'h723' not in fixture.reset_targets:
        return False
    if fixture.led_pin is None:
        print('Not sending the fixture double NRST: the inventory binds no H723 LED pin to see a loader hold.')
        return False
    if lock.path != board_lock_path('h723'):
        print(f'Not sending the fixture double NRST: the fixture binding uses {board_lock_path("h723")}, '
              f'not the lock {lock.path} this command holds.')
        return False
    programmer = programmer or bench_fw.find_stm32_programmer()
    hold_wait_s = h723_recovery.HOLD_WAIT_S if hold_wait_s is None else hold_wait_s
    with Path(log_path).open('a', encoding='utf-8') as log:
        try:
            inventory.main.protocol.resolve()
            return False
        except PortUnavailable:
            pass
        if bench_fw.h723_wait_dfu(programmer, inventory.main.device_id, log, timeout=0) is not None:
            return False
        with (open_fixture or open_fixture_for_reset)(inventory, 'h723') as client:
            hold = h723_recovery.StopAt(h723_recovery.BLINKS)
            client.led_trace(fixture.led_pin, hold_wait_s, until=hold)
            if not hold.found:
                print(f'No loader blink code on the H723 LED within {hold_wait_s:g} s (still installing, rolling '
                      'back or starting?): not sending the fixture double NRST.')
                return False
            target = fixture.reset_target_for('h723')
            client.timed_reset_pulse(target)
            sleep(h723_recovery.DOUBLE_GAP_S)  # inside the loader's 0.5 s window
            client.timed_reset_pulse(target)
        if bench_fw.h723_wait_dfu(programmer, inventory.main.device_id, log, timeout=10) is None:
            raise RuntimeError('the fixture double NRST did not bring the H723 into ROM DFU. '
                               + bench_fw.H723_HOLD_HELP)
    return True


def dump_board(inventory_path, path, command, note=print, *, open_probe=None):
    """Save what the H723 still tells over ST-Link to `path`. A dump that isn't possible is noted, nothing more."""
    try:
        with path.with_suffix('.log').open('a', encoding='utf-8') as log, \
                (open_probe or swd.open_probe)('h723', inventory=inventory_path, command=command, log=log) as probe:
            dump = take_dump(probe)
        write_json(path, dump)
    except Exception as exc:  # a restore follows, whatever went wrong here
        note(f'The H723 does not answer, and there is no register dump over ST-Link: {exc}')
        return None
    note(f'The H723 does not answer. {path.name}: {summarize(dump)}')
    return dump


H723_COPY_WAIT_S = 180  # an install or rollback of the largest app takes under two minutes
H723_COPY_POLL_S = 5


def h723_wait_copied(probe, *, sleep=sleep):
    """Wait while the loader copies an app. Returns whether it did.

    Its journal resumes a copy that is cut short, over whatever was written there in the meantime.
    """
    for waited in range(0, H723_COPY_WAIT_S + 1, H723_COPY_POLL_S):
        try:
            copying = loader_copying(read_boot_record(probe))
        except swd.SwdError:
            copying = False  # after a power-up without a loader this ECC RAM can't be read
        if not copying:
            return waited > 0
        if not waited:
            print(f'The loader is copying an app: waiting up to {H723_COPY_WAIT_S} s for it to finish.')
        sleep(H723_COPY_POLL_S)
    raise RuntimeError(f'the H723 loader still copies an app after {H723_COPY_WAIT_S} s; nothing was written. '
                       'Power-cycle the board and run the recovery again')


def h723_rescue(record, guard, device, directory, log_path, *, open_probe=None):
    """Bring back over ST-Link an H723 that USB, ROM DFU and the fixture don't reach, as `recover`'s last step.

    Writes the run's app, and its loader when the board's is missing or too old (hw_tests/D-61), then waits for the app.
    The dump comes first, because the write discards the boot record it reads. The caller checks and restores
    the board as after any other flash. A board that was only busy with an install is waited for and, when it
    answers then, not written here.
    """
    print('Nothing reaches the H723 over USB: going on over ST-Link.')
    loader = directory / 'loader.bin'
    if 'loader_bin_sha' not in record or not loader.is_file():
        loader = None
    elif file_sha(loader) != record['loader_bin_sha']:
        raise ValueError('the saved H723 loader differs from the recorded one')
    with Path(log_path).open('a', encoding='utf-8') as log, \
            (open_probe or swd.open_probe)('h723', inventory=record['inventory'], command='hil.py recover',
                                           log=log) as probe:
        if h723_wait_copied(probe):
            try:
                device.connect(timeout=30)
                print('The board answers again after the copy; nothing was written over ST-Link.')
                return dict(loader_written=False, app_written=False)
            except AssertionError as exc:
                if not getattr(exc, 'no_reply', False):
                    raise
        dump = take_dump(probe)
        write_json(directory / 'recovery-swd-dump.json', dump)
        print(f'recovery-swd-dump.json: {summarize(dump)}')

        def before_loader():
            record['loader_pending'] = True
            write_json(guard, record)

        wrote_loader = bench_fw.h723_swd_rescue(
            probe, directory / 'normal.bin', read_json(directory / 'memory_map.json'), loader,
            loader_pending=record.get('loader_pending', False), before_loader=before_loader)
        if record.pop('loader_pending', None):
            write_json(guard, record)
    print('Wrote the loader and the app.' if wrote_loader else 'Wrote the app; the board keeps its loader.')
    try:
        device.connect(timeout=60)  # the loader checks and adopts the app first
    except AssertionError as error:
        raise RuntimeError('the H723 was written over ST-Link but its app does not answer '
                           f'({str(error)[:200]}). ' + bench_fw.H723_HOLD_HELP) from error
    return dict(loader_written=wrote_loader, app_written=True, dump='recovery-swd-dump.json')


def recover(args):
    directory = run_directory(args.run, args.lock_path)
    kind = selected_kind(args)
    with BenchLock(board_lock_path(kind, args.lock_path)) as lock:
        guard = recovery_path(lock.path, kind)
        record = read_json(guard)
        if Path(record['run']).resolve() != directory:
            raise ValueError(f'{directory} does not own the recovery record at {guard}')
        inventory = load_inventory(record['inventory'], record.get('board'))
        if (inventory.sha256 != record['inventory_sha'] or inventory.unattended_pin_reasons(())
                or inventory.main.kind != kind or record.get('kind', 'esp32s3') != kind):
            raise ValueError('recovery requires the unchanged, unloaded inventory')
        port = inventory.main.protocol.resolve() if kind == 'esp32s3' else None
        cli = device_for(inventory.main, recorded_cli(record), port, directory / 'recovery-cli.jsonl')
        snapshot = Snapshot.from_json(read_json(directory / 'snapshot.json'))
        normal_file = directory / 'normal.bin'
        flash_log = directory / 'recovery-flash.log'
        if kind == 'h723':
            mmap = directory / 'memory_map.json'
            if file_sha(mmap) != record['memory_map_sha'] or file_sha(normal_file) != record['normal_bin_sha']:
                raise ValueError('H723 recovery artifacts differ from the recorded app or memory map')
            normal = bench_fw.h723_app_image(normal_file)
            flash = h723_flash(inventory.main, cli, flash_log, lock, read_json(mmap), record['normal_bin_sha'])
            flash.allow_existing_dfu = record.get('mutated', True)
            try:
                if flash.allow_existing_dfu and h723_reach_dfu(inventory, lock, flash_log):
                    print('The loader was holding; the fixture double NRST brought it into ROM DFU (multi_controller/D-150).')
            except Exception as exc:  # the fixture is one route of several
                print(f'The fixture did not bring the board into ROM DFU: {exc}')
        else:
            normal = bench_fw.app_image(normal_file)
            table = directory / 'partition-table.bin'
            if file_sha(table) != record['partition_sha']:
                raise ValueError('S3 recovery partition table differs from the saved table')
            flash = bench_fw.SlotFlash(port, inventory.main.device_id, table, flash_log, lock=lock)
        if (normal.elf_sha != record['normal_sha'] or snapshot.device_id != record['device_id']
                or snapshot.device_id != inventory.main.device_id):
            raise ValueError('recovery artifacts do not match the saved board or firmware')
        flash = GuardedFlash(flash, guard, record)
        restore = {}
        try:
            try:
                restore_board(cli, flash, record['slot'], normal, snapshot, restore, recovery_root=directory, kind=kind)
            except bench_fw.H723Unreachable as exc:
                if not record.get('mutated', True):
                    raise
                print(exc)
                rescue = h723_rescue(record, guard, cli, directory, flash_log)
                restore = {'rescue': rescue}
                restore_board(cli, flash, record['slot'], normal, snapshot, restore, recovery_root=directory, kind=kind)
            message = 'Verified normal image, saved layout, disarm, and bench command refusal.'
        except Exception as exc:
            # Records from before the flag existed count as changed.
            if record.get('mutated', True) or 'original_sha' not in record:
                raise
            board_unchanged(cli, snapshot, record['slot'], record['original_sha'], kind)
            restore.update(unchanged_verified=True, restore_error=str(exc))
            message = ('Normal firmware was not restored, but no write or test changed the board and it '
                       'still matches preflight.')
        write_json(directory / 'recovery-result.json', restore)
        guard.unlink()
    print(message)
    return 0


def read_report(directory):
    report = read_json(directory / 'report.json')
    if (report['schema'] != 1 or report['verdict'] not in EXIT or report['verdict'] != overall(report)
            or report['run']['id'] != directory.name or not report['run']['ended']):
        raise ValueError('invalid run report schema, identity, or verdict')
    root = directory.resolve()  # an 8.3 or linked folder name resolves to its long form
    for name in set(report['artifacts']).union(*(row['evidence'] for row in report['tests'])):
        path = (directory / name).resolve()
        if not path.is_relative_to(root) or not path.is_file():
            raise ValueError(f'invalid evidence path: {name}')
    restore = report['restore']
    if report['verdict'] in ('pass', 'pass-after-rerun') and (
            not all(restore.get(key) is True for key in ('attempted', 'image_verified', 'layout_verified',
                                                        'disarmed', 'bench_refused'))
            or restore.get('image') != 'normal'):
        raise ValueError('passing report lacks verified normal restoration')
    return report


def review(args):
    directory = run_directory(args.run, args.lock_path)
    report = read_report(directory)
    print(f"Evidence verified for {report['run']['id']} ({report['verdict']})")
    return EXIT[report['verdict']]


def draft_log(report, directory, note=''):
    run, board = report['run'], report['boards'].get('main', {})
    counts = Counter(row['verdict'] for row in report['tests'])
    imgs = ', '.join(f"{row['mode']} {row['elf_sha'][:16]}" for row in board.get('images', []))
    steps = ', '.join(f'{number} {name}' for name, number in sorted(counts.items()))
    lowest = [free for tasks in report['stacks'].get('main', {}).values() for free in tasks.values()]
    result = f"{report['verdict']} ({steps or 'no cases'})."
    reruns = sum(1 for row in report['tests'] if row.get('rerun'))
    if reruns:
        result += f" {reruns} test{'s' if reruns != 1 else ''} needed a rerun."
    if lowest:
        result += f' Minimum free stack {min(lowest)} B.'
    if report['restore'].get('bench_refused'):
        result += ' Normal image and layout restored.'
    elif report['restore'].get('unchanged_verified'):
        result += ' Board unchanged since preflight; normal image not restored.'
    elif report['restore']['attempted']:
        result += ' Restore unverified.'
    else:
        result += ' No restore attempted.'
    if note:
        result += ' ' + note
    base = directory.parent
    # The default run folder is build/hil in the primary checkout.
    evidence = (directory.relative_to(base.parents[1]).as_posix()
                if base.name == 'hil' and base.parent.name == 'build' else directory.as_posix())
    fields = [run['started'][:10], f"HIL {run['suite']}",
              f"{run['id']}, {run['git']['sha'][:7]}, {board.get('device_id', '—')} on {board.get('port') or '—'}"
              + (f', {imgs}' if imgs else ''), f'{result} Evidence: {evidence}/report.json']
    return '| ' + ' | '.join(field.replace('|', r'\|').replace('\n', ' ') for field in fields) + ' |'


def log(args):
    directory = run_directory(args.run, args.lock_path)
    report = read_report(directory)
    row = draft_log(report, directory, args.note)
    if args.write:
        original = HARDWARE_LOG.read_text(encoding='utf-8')
        if report['run']['id'] not in original:
            lines = original.splitlines(keepends=True)
            divider = next(i for i, line in enumerate(lines) if line.startswith('|---'))
            lines.insert(divider + 1, row + '\n')
            HARDWARE_LOG.write_text(''.join(lines), encoding='utf-8')
    print(row)
    return 0


ARM_STATES = {0: 'disarmed', 1: 'ARMED', 2: 'fault'}
F411_BOOT = re.compile(r'^aux boot (.+)$', re.MULTILINE)


def describe_board(device, expected_id, kind):
    """What a main board says about itself, in short lines. Only reads."""
    info = device.connect(timeout=10)
    check_identity(info, expected_id, kind)
    state, ota = device('status'), device('ota-status')
    instances = device('instances')
    loops = ', '.join(f"{loop['name']} {loop['rate_hz']} Hz" for loop in info['loops'])
    modules = [f"{row['type']}:{row['instance']} {row['label']}" for row in instances if row['type'] != 5]
    flags = [text for bit, text in ((1, 'pending reboot'), (2, 'layout invalid'), (8, 'SAFE MODE')) if info['flags'] & bit]
    if state['flags'] & 8:
        flags.append('unsaved settings')
    if ota['pending_confirm']:
        flags.append('update waits for confirmation')
    return [f"{info['image']} {info['firmware_version']}, build {info['build_id']}, "
            f"protocol v{info['protocol_version']}, slot {ota['running_slot']}",
            ', '.join([ARM_STATES.get(state['arm_state'], f"arm state {state['arm_state']}"), *flags]),
            f'loops: {loops}; ' + ('modules: ' + ', '.join(modules) if modules else 'no modules')]


def describe_f411(port):
    """The F411's boot line, which it sends again when its console opens with DTR."""
    found = F411_BOOT.findall(capture(port, seconds=3, dtr=True))
    return [found[-1].strip()] if found else ['its console sent no boot line']


def describe_entry(entry, port, args):
    """What a connected board reports, read under its lock."""
    if entry.main is None:
        return ['connected; it reports nothing here']
    try:
        with ExitStack() as locks:
            lock_path = board_lock_path(entry.kind)
            locks.enter_context(BenchLock(lock_path))
            if entry.kind == 'f411':
                locks.enter_context(BenchLock(resource_lock_path('aux-peer')))  # aux_hil_bench.py reads its console
                return describe_f411(port)
            require_recovered(lock_path, entry.kind)
            cli, _ = cli_defaults(args)
            return describe_board(device_for(entry.main, cli, port, None), entry.main.device_id, entry.kind)
    except BenchLockError as exc:
        return [f'busy: {exc}']


def status_all(args):
    """One paragraph per inventory board: what it reports now and its note."""
    for entry in list_boards(workspace.inventory_path(args.inventory)):
        port, lines = None, []
        if entry.port is not None:
            try:
                port = connected_port(entry.port.resolve)
                lines = describe_entry(entry, port, args) if port else []
            except (OSError, ValueError, RuntimeError, AssertionError, KeyError, SystemExit) as exc:
                port, lines = port or 'not found', [f'not read: {exc}']
        state = f'the {entry.kind} entry' if entry.port is None else port or 'absent'
        print(f'{entry.name}{"" if entry.port is None or entry.kind == entry.name else f" ({entry.kind})"}: {state}')
        for line in [*lines, *([f'note: {entry.note}'] if entry.note else [])]:
            print(f'  {line}')
    return 0


def status(args):
    if args.all:
        return status_all(args)
    kind = selected_kind(args)
    lock = BenchLock(board_lock_path(kind, args.lock_path))
    latest = next((path for path in sorted(lock.path.parent.glob('*/report.json'), reverse=True)
                   if read_json(path)['run'].get('board_kind', 'esp32s3') == kind), None)
    state = {'latest': str(latest) if latest else None, 'board_kind': kind}
    owner = read_lock(lock.path)
    state['lock'] = owner.to_dict() if owner else None
    state['recovery_pending'] = recovery_path(lock.path, kind).exists()
    try:
        inventory = inventory_for_args(args)
    except (FileNotFoundError, workspace.WorkspaceError) as error:
        state['inventory'] = f'missing: {error}'
        print(json.dumps(state, indent=2))
        return 2
    ports = available_ports(inventory)
    state.update(bench=inventory.name, inventory_sha=inventory.sha256, ports=ports)
    try:
        with lock:
            if inventory.main.kind != kind:
                raise RuntimeError('selected board kind changed while acquiring the lock')
            require_recovered(lock.path, kind)
            if ports['main']:
                cli, _ = cli_defaults(args)
                info = device_for(inventory.main, cli, ports['main'], None).connect()
                check_identity(info, inventory.main.device_id, kind)
                state['main'] = info
    except BenchLockError as exc:
        state['lock'] = exc.owner.to_dict() if exc.owner else str(exc)
    except (ValueError, RuntimeError, AssertionError) as exc:
        state['probe'] = str(exc)
    print(json.dumps(state, indent=2))
    return 0


def release_check(sha, root):
    """Find a passing, unfiltered nightly of `sha` on both S3 release images.

    Returns (run id, None) for the newest one, or (None, reason). A report
    counts only when `review` accepts it, it ran every nightly case from a
    clean checkout and passed, and every normal-image case that passed on
    r8-xip also passed on generic (the OTA case runs on r8-xip only).
    """
    reasons = []
    for path in sorted(root.glob('*/report.json'), reverse=True):
        try:
            run = read_json(path)['run']
            if (run['suite'] != 'nightly' or run.get('board_kind', 'esp32s3') != 'esp32s3'
                    or run['git']['sha'] != sha):
                continue
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            continue
        name = path.parent.name
        try:
            report = read_report(path.parent.resolve())
        except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
            reasons.append(f'{name}: invalid report: {exc}')
            continue
        run = report['run']
        only = run.get('only') or (run.get('affected') or {}).get('only')
        passed = {image: {row['id'] for row in report['tests']
                          if row['image'] == image and row['verdict'] in ('pass', 'pass-after-rerun')}
                  for image in RELEASE_IMAGES}
        missing = sorted(node for node in passed['normal'] - passed[GENERIC] if not node.startswith('test_ota.py::'))
        if run['git']['dirty']:
            reasons.append(f'{name}: run from a checkout with uncommitted changes')
        elif only:
            reasons.append(f'{name}: filtered nightly (-k {only!r})')
        elif report['verdict'] not in ('pass', 'pass-after-rerun'):
            reasons.append(f"{name}: {report['verdict']}")
        elif not passed['normal'] or not passed[GENERIC]:
            reasons.append(f'{name}: no passing case on ' + ', '.join(i for i in RELEASE_IMAGES if not passed[i]))
        elif missing:
            reasons.append(f'{name}: passed on r8-xip but not on {GENERIC}: ' + ', '.join(missing))
        else:
            return name, None
    return None, ('; '.join(reasons) if reasons else f'no nightly report for {sha[:12]}')


def release_check_cmd(args):
    sha = output(['git', 'rev-parse', '--verify', f'{args.rev}^{{commit}}'])
    run_id, reason = release_check(sha, runs_root(args.lock_path))
    images = ' and '.join(BUILDS[name][1] for name in RELEASE_IMAGES)
    if run_id:
        print(f'release check passed: nightly {run_id} passed on {images} at {sha[:12]}')
        return 0
    print(f'release check failed for {sha[:12]}: {reason}. A release needs a passing nightly on {images}.')
    return 1


def affected_cmd(args):
    kind = selected_kind(args)
    selection = select_affected(args.base, worktree=args.worktree, kind=kind)
    if args.json:
        print(json.dumps(selection, indent=2))
    else:
        print(f"suite: {selection['suite'] or 'none'}")
        print(f"only: {selection['only'] or '(none)'}")
        if kind != 'h723':
            print(f"generic: {'bare cases also run on ' + GENERIC if selection.get('generic') else 'no'}")
        print(f"reason: {selection['reason']}")
        for note in selection['notes']:
            print(f'note: {note}')
        for path in selection['matched']:
            print(f'  {path}')
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    for name in ('run', 'status', 'lock', 'unlock', 'recover', 'review', 'log', 'affected', 'release-check',
                 'reruns'):
        command = sub.add_parser(name)
        if name in ('run', 'status', 'lock', 'unlock', 'recover', 'affected', 'reruns'):
            command.add_argument('--inventory', type=Path, help='inventory override (default: configured bench)')
            command.add_argument('--board', help='main-board inventory entry (defaults to the ESP32-S3)')
        if name in ('run', 'status'):
            command.add_argument('--cli', type=Path)
        if name == 'status':
            command.add_argument('--all', action='store_true',
                                 help='every board: the firmware, layout and arm state it reports, and its inventory note')
        if name == 'reruns':
            command.add_argument('--all', action='store_true', help='also the cases that never failed')
        if name != 'affected':
            command.add_argument('--lock-path', type=Path, help='absolute shared lock; run folders sit beside it')
        if name in ('recover', 'review', 'log'):
            command.add_argument('run')
        if name == 'run':
            command.add_argument('--suite', choices=SUITES, default=None)
            command.add_argument('--only', help='pytest -k selection expression')
            command.add_argument('--affected', metavar='BASE',
                                 help='select suite and cases from git changes against BASE')
            command.add_argument('--worktree', action='store_true',
                                 help='with --affected, include uncommitted working-tree changes')
            command.add_argument('--probe-async', type=Path)
            command.add_argument('--probe-link', type=Path)
            command.add_argument('--stack-baseline', type=Path)
            command.add_argument('--ota-baseline', type=Path)
            command.add_argument('--ota-candidate', type=Path)
            command.add_argument('--build-host', action='store_true',
                                 help='validate and build Windows host tools while holding the bench lock')
            command.add_argument('--confirm-pins', action='store_true',
                                 help='confirm per-run approval to drive the wired H723 M10b fixture')
            command.add_argument('--ci-result', type=Path,
                                 help='write the bench outcome and exact report directory as JSON')
            command.add_argument('--generic', action='store_true',
                                 help=f'also run the bare normal-image cases on the {GENERIC} S3 image '
                                      '(bare and bare-bench; nightly always does)')
        if name == 'log':
            command.add_argument('--write', action='store_true')
            command.add_argument('--note', default='')
        if name == 'affected':
            command.add_argument('base', help='git base revision (compared via BASE...HEAD)')
            command.add_argument('--worktree', action='store_true',
                                 help='include uncommitted working-tree changes')
            command.add_argument('--json', action='store_true')
        if name == 'release-check':
            command.add_argument('rev', nargs='?', default='HEAD',
                                 help='commit to check (default HEAD); needs a passing nightly on both images')
    args = parser.parse_args(argv)
    if args.command == 'status' and args.all and (args.board or args.lock_path):
        parser.error('--all covers every board; leave out --board and --lock-path')
    if args.command == 'run':
        if bool(args.ota_baseline) != bool(args.ota_candidate):
            parser.error('--ota-baseline and --ota-candidate must be supplied together')
        if args.affected and (args.suite is not None or args.only is not None):
            parser.error('--affected cannot be combined with --suite or --only')
        if args.worktree and not args.affected:
            parser.error('--worktree requires --affected')
        if args.generic and (args.affected or args.suite not in (None, 'bare', 'bare-bench', 'nightly')):
            parser.error('--generic needs --suite bare, bare-bench or nightly; --affected decides it itself')
        if args.suite is None and not args.affected:
            args.suite = 'bare'
    try:
        if args.command in ('lock', 'unlock'):
            kind = selected_kind(args)
            path = board_lock_path(kind, args.lock_path)
            owner = BenchLock(path).clear_stale() if args.command == 'unlock' else read_lock(path)
            print(json.dumps(dict(path=str(path), owner=owner.to_dict() if owner else None,
                                  recovery_pending=recovery_path(path, kind).exists()), indent=2))
            return 0
        return {'run': run, 'status': status, 'review': review, 'log': log,
                'recover': recover, 'affected': affected_cmd,
                'release-check': release_check_cmd, 'reruns': reruns_cmd}[args.command](args)
    except (OSError, ValueError, RuntimeError, KeyError, TypeError, AssertionError,
            config.Unavailable, subprocess.SubprocessError) as exc:
        print(f'ERROR {exc}', file=sys.stderr)
        return 3


if __name__ == '__main__':
    sys.exit(main())
