"""What the tests of the runner share: options, made-up cases and reports, and the real cases as collected."""
from argparse import Namespace
import functools
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import hil


class FolderTest(unittest.TestCase):
    """A test with a folder of its own, for the lock and the run folders."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name).resolve()


def run_args(folder, inventory, **options):
    """The options of `hil.py run s3 everything` with its lock and run folders in `folder`."""
    return Namespace(**{**dict(
        command='run', target='s3', groups=['everything'], ids=None, failed=False, changed=None, worktree=False, only=None,
        generic=False, confirm_pins=False, inventory=inventory, lock_path=folder / 'bench.lock', cli=None,
        probe_async=None, probe_link=None, stack_baseline=hil.HIL / 'stack_baseline.json', ota_baseline=None,
        ota_candidate=None), **options})


def case(node, *, group='core', image='normal', needs=('bare',), boards=('esp32s3',), **fields):
    """A case as `pytest --hil-collect` writes it."""
    return {**dict(nodeid=node, group=group, attended=False, needs=list(needs), capabilities=[], image=image, drives=[],
                   checklist=[], targets=['bench'], pool=None, skipped=False, boards=list(boards)), **fields}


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
