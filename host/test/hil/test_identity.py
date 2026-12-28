"""Device identity and async rename HIL tests."""
from __future__ import annotations

import pytest

from bench import Vdev
import identity_smoke


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-IDENTITY',), generic=True)
def test_identity(request, bench):
    if bench.target == 'vdev':
        assert bench.vdev_path is not None
        with Vdev(bench.vdev_path, '--device-id', '02444c010203') as proc:
            identity_smoke.run(
                bench.cli_path,
                proc.endpoint,
                probe=bench.probe_async,
                expected_id='02444c010203',
            )
        return

    device = request.getfixturevalue('device')
    identity_smoke.run(
        bench.cli_path,
        device.endpoint,
        probe=bench.probe_async,
        expected_id=bench.inventory.main.device_id,
        cli=device,
    )
