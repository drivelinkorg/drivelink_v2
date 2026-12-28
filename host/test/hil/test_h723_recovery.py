"""H723 recovery cases (M9c, multi_controller/D-153): the fixture's NRST and LED read on the unloaded, pinless WeAct.

`hil.py run h723 recovery --confirm-pins` builds the images (A and the adapter's `recovery_images`), holds
`bench-h723.lock` then `fixture.lock`, and passes `--h723-images`. Every case starts and ends on A,
confirmed, in the slot the run started in, with the saved layout; the conftest checks that between
cases. The case logic lives in `bench.h723_recovery`.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

from bench import h723_recovery as rec
from bench import read_json
from bench.boards import adapter
from bench.fixture import open_fixture_for_reset
from bench.lock import board_lock_path, require_board_access
from bench.safety import check_identity

TOOLS = Path(__file__).resolve().parents[3] / 'tools'
IMAGES = ('normal', *adapter('h723').recovery_images)


def recovery(*checklist):
    return pytest.mark.hil(group='recovery', targets=('bench',), needs=('bare', 'fixture', 'loader'), checklist=checklist)


@pytest.fixture(scope='session')
def calibration():
    return {}


@pytest.fixture(scope='module')
def h723_fixture(bench):
    with open_fixture_for_reset(bench.inventory, 'h723') as client:
        yield client


@pytest.fixture
def rig(request, bench, device, h723_fixture, evidence, calibration):
    folder = request.config.getoption('--h723-images')
    if not folder:
        evidence.defer('no --h723-images: run the recovery cases through hil.py')
    folder = Path(folder)
    files = [f'{name}.bin' for name in IMAGES] + ['memory_map.json']
    missing = [name for name in files if not (folder / name).is_file()]
    if missing:
        evidence.defer('missing recovery images: ' + ', '.join(missing))
    if str(TOOLS) not in sys.path:
        sys.path.insert(0, str(TOOLS))
    import bench_fw
    import h723_ota

    board = bench.inventory.main
    images = {name: bench_fw.h723_app_image(folder / f'{name}.bin') for name in IMAGES}
    mmap = read_json(folder / 'memory_map.json')
    lock_path = board_lock_path('h723')
    lock = SimpleNamespace(path=lock_path, info=require_board_access('h723', lock_path))
    log_path, ota_log = evidence.path('dfu.log'), evidence.path('ota.log')
    log_path.touch()
    ota_log.touch()
    programmer = bench_fw.find_stm32_programmer()

    def dfu(name):
        return bench_fw.H723Flash(board, device, log_path, lock, mmap,
                                  {f'{name}.bin': file_sha(images[name].path)})

    def wait_dfu(timeout):
        with log_path.open('a', encoding='utf-8') as log:
            return bench_fw.h723_wait_dfu(programmer, board.device_id, log, timeout=timeout)

    def ota_update(dev, path, elf_sha, *, log=None):
        with ota_log.open('a', encoding='utf-8') as stream:
            return h723_ota.ota_update(dev, Path(path), elf_sha, log=stream,
                                       check=lambda info: check_identity(info, board.device_id, 'h723'))

    slot = request.config.getoption('--image-slot')
    if slot is None:
        slot = device('ota-status')['running_slot']
    rig = rec.Rig(device=device, fixture=h723_fixture, target=bench.inventory.fixture.reset_target_for('h723'),
                  led_pin=bench.inventory.fixture.led_pin, images=images, slot=slot, dfu=dfu,
                  wait_dfu=wait_dfu, ota_update=ota_update, evidence=evidence,
                  capacity=int(mmap['flash']['app']['size_bytes']), calibration=calibration)
    yield rig
    # After a failed check the board may hold, sit in ROM DFU or run B: bring A back before the next
    # case, so one failure does not fail the rest. A no-op when A already runs confirmed.
    rec.restore_a(rig, None)


def file_sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def record(evidence, name, result):
    evidence.metric(name, result)


@recovery('HIL-H723-FIXTURE-QUAL')
def test_h723_fixture_qual(rig, evidence):
    record(evidence, 'qual', rec.fixture_qual(rig))


@recovery('HIL-H723-INSTALL-RESET')
@pytest.mark.parametrize('where', ('early', 'middle', 'late'))
def test_h723_install_reset(rig, evidence, where):
    record(evidence, f'install_reset_{where}', rec.install_reset(rig, where, None))


@recovery('HIL-H723-UNCONFIRMED-ROLLBACK')
def test_h723_unconfirmed_rollback(rig, evidence):
    record(evidence, 'unconfirmed_rollback', rec.unconfirmed_rollback(rig, None))


@recovery('HIL-H723-ROLLBACK-RESET')
@pytest.mark.parametrize('where', ('early', 'late'))
def test_h723_rollback_reset(rig, evidence, where):
    record(evidence, f'rollback_reset_{where}', rec.rollback_reset(rig, where, None))


@recovery('HIL-H723-ERASED-HOLD')
def test_h723_erased_app_hold(rig, evidence):
    record(evidence, 'erased_app_hold', rec.erased_app_hold(rig, None))


@recovery('HIL-H723-STARTUP-HOLD')
@pytest.mark.parametrize('mode', rec.HOLD_FAULTS)
def test_h723_startup_hold(rig, evidence, mode):
    record(evidence, f'{mode}_hold', rec.startup_hold(rig, mode, None))


@recovery('HIL-H723-STARTUP-WATCHDOG')
@pytest.mark.parametrize('mode', rec.WATCHDOG_TASKS)
def test_h723_startup_watchdog(rig, evidence, mode):
    record(evidence, f'{mode}_watchdog', rec.startup_watchdog(rig, mode, None))


@recovery('HIL-H723-SELFTEST')
def test_h723_startup_selftest(rig, evidence):
    record(evidence, 'startup_selftest', rec.startup_selftest(rig, None))


@recovery('HIL-H723-INSTALL-TIME')
def test_h723_install_time_capacity(rig, evidence):
    record(evidence, 'install_time', rec.install_time_capacity(rig, evidence.dir, None))
