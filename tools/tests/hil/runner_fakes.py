"""What the tests of the runner share: options, made-up cases and reports, and the real cases as collected."""
from argparse import Namespace
from contextlib import contextmanager
import functools
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import hil
from bench import Snapshot, boards, confirm
from bench.inventory import read_bench
from bench.tests.fakes import bench_text, private_locks


class FolderTest(unittest.TestCase):
    """A test with a folder of its own, for the locks, the wiring confirmations and the run folders."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name).resolve()
        private = patch.dict(os.environ, private_locks(self.folder))
        private.start()
        self.addCleanup(private.stop)


def bench_file(folder, *wired, text=None):
    """The example bench file, or `text`, with these harnesses wired."""
    path = folder / 'bench.toml'
    path.write_text(bench_text(*wired, text=text), encoding='utf-8')
    return path


def confirmed(path, name='fixture', by='terminal'):
    """Store a yes to this harness of the bench file, in the lock folder of the test."""
    return confirm.confirm(path, name, by, confirm.question(read_bench(path), name)['digest'])


def run_args(folder, inventory, **options):
    """The options of `hil.py run s3 everything` with its lock and run folders in `folder`."""
    return Namespace(**{**dict(
        command='run', target='s3', groups=['everything'], ids=None, failed=False, changed=None, worktree=False, only=None,
        generic=False, inventory=inventory, lock_path=folder / 'bench.lock', cli=None,
        probe_async=None, probe_link=None, stack_baseline=hil.HIL / 'stack_baseline.json', attended=False, events=False, client=None,
        long=False), **options})


def case(node, *, group='core', image='normal', needs=('bare',), boards=('esp32s3',), **fields):
    """A case as `pytest --hil-collect` writes it."""
    return {**dict(nodeid=node, group=group, attended=False, full_only=False, generic=False,
                   needs=list(needs), capabilities=[], auxes=[], image=image, drives=[],
                   checklist=[], targets=['bench'], pool=None, skipped=False, line=10, boards=list(boards)), **fields}


@functools.cache
def real_cases():
    with tempfile.TemporaryDirectory() as folder:
        return hil.collect(Path(folder), None)


def empty_report(**run):
    return dict(bench={}, boards={}, tests=[], run=run, errors=[], stacks={}, restore={})


def phases(call='passed', *, seconds=1, start=1_800_000_000):
    """The results of one case as the pytest child writes them, `seconds` for each phase."""
    return [dict(phase=name, outcome=call if name == 'call' else 'passed', start=start + index * seconds,
                 stop=start + (index + 1) * seconds, duration_s=seconds, detail='')
            for index, name in enumerate(('setup', 'call', 'teardown'))]


@contextmanager
def fake_bench(folder, fixture_port, ota, *, build, image, pytest):
    """A main board on COM99 that reports `ota`, with fake builds and pytest runs: yields the files
    copied (`copies`) and the restore's mock (`restore`)."""
    copies = []

    def copy(src, dst):
        copies.append((Path(src), Path(dst).name))
        Path(dst).write_bytes(b'stub')

    with patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': fixture_port}), \
            patch.object(hil, 'cli_defaults', return_value=(folder / 'cli.exe', {})), \
            patch.object(boards, 'Device'), \
            patch.object(hil, 'checked_board', side_effect=lambda *a: ({'device_id': '02444c010203', 'loops': []},
                                                                       [], dict(ota))), \
            patch.object(hil, 'snapshot_board', return_value=Snapshot('02444c010203', [], [], [])), \
            patch.object(hil, 'verify_snapshot'), \
            patch.object(hil, 'stack_reference'), \
            patch.object(hil.bench_fw, 'build_app', side_effect=build), \
            patch.object(hil.bench_fw, 'app_image', side_effect=image), \
            patch.object(hil.shutil, 'copyfile', side_effect=copy), \
            patch.object(hil, 'file_sha', return_value='0' * 64), \
            patch.object(hil, 'invoke', side_effect=pytest), \
            patch.object(hil, 'restore_board') as restore:
        yield Namespace(copies=copies, restore=restore)
