"""An H723 app image's first bytes for tests: the build description bench_fw reads."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench_fw


def description(identity, version=b'0.3'):
    """The build description of an app for the WeAct MiniSTM32H723 with this 32-byte identity."""
    data = bytearray(bench_fw.SIZE)
    data[:8] = bench_fw.MAGIC
    data[8:12] = bytes((bench_fw.FORMAT, bench_fw.STM32H723, 4, 0))
    data[16:16 + len(version)] = version
    data[bench_fw.FIELDS] = identity[:8] + identity
    return bytes(data)
