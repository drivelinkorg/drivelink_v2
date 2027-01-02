"""Runs the cases of a vdev test at the same time."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import tempfile
import traceback
from unittest import SkipTest


def run_cases(cases, args, prefix):
    """Call each `case(args, folder)` in a thread with an empty folder of its own, and print its verdict.

    Returns the exit code: every case runs to its end, also after another one failed. A case that raises
    unittest.SkipTest shows as SKIP.
    """
    failed = 0
    with tempfile.TemporaryDirectory(prefix=prefix) as root, ThreadPoolExecutor(len(cases)) as pool:
        running = {}
        for case in cases:
            folder = Path(root) / case.__name__
            folder.mkdir()
            running[case.__name__] = pool.submit(case, args, folder)
        for name, done in running.items():
            try:
                print('PASS', done.result(), flush=True)
            except SkipTest as reason:
                print('SKIP', name, reason, flush=True)
            except Exception:  # every case gets its verdict
                failed += 1
                print('FAIL', name, traceback.format_exc(), flush=True)
    return 1 if failed else 0
