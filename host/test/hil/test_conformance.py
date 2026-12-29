"""Descriptor-driven module conformance HIL tests."""
from __future__ import annotations

import pytest

from bench import Device, write_json
from hil._conformance import (
    CORE_PINLESS_TYPES, EXPECTED_UNREGISTERED, MODULE_CATALOG, check_accounting, run_conformance_suite,
)
from hil._helpers import endpoint_for


@pytest.mark.hil(
    group='core',
    needs=('bare',),
    image='normal',
    targets=('vdev', 'bench'),
    checklist=('HIL-CONFORMANCE',),
)
def test_conformance_pinless(request, bench, evidence):
    if bench.board:
        cli, target = request.getfixturevalue('device'), bench.board.conformance_target
    else:
        cli, target = Device(bench.cli_path, endpoint_for(request, bench)), bench.target
    mode = 'all' if target == 'vdev' else 'pinless'
    summary = run_conformance_suite(cli, target=target, mode=mode, board=bench.board, catalog=MODULE_CATALOG)
    write_json(evidence.path('conformance_pinless.json'), summary)
    evidence.metric('tested_count', len(summary['tested']))
    evidence.metric('excluded_count', len(summary['excluded']))
    # vdev registers every type; stricter than the shared map's row until that row is empty.
    check_accounting(summary, {**EXPECTED_UNREGISTERED, 'vdev': frozenset()})
    tested = {row['name'] for row in summary['tested']}
    assert CORE_PINLESS_TYPES <= tested, sorted(CORE_PINLESS_TYPES - tested)


@pytest.mark.hil(
    group='core',
    needs=('bare',),
    image='normal',
    targets=('bench',),
    pool=(1, 'gpio'),
    checklist=('HIL-CONFORMANCE-GPIO',),
)
def test_conformance_gpio(device, bench, evidence):
    pins = bench.pool('gpio')
    summary = run_conformance_suite(device, target=bench.board.conformance_target, mode='gpio', pins=pins,
                                    board=bench.board, catalog=MODULE_CATALOG)
    write_json(evidence.path('conformance_gpio.json'), summary)
    evidence.metric('tested_count', len(summary['tested']))
    evidence.metric('skipped_insufficient_pins', summary['skipped_insufficient_pins'])
    check_accounting(summary)
    if summary['skipped_insufficient_pins']:
        # A pass must mean every local GPIO type was verified.
        evidence.defer(
            f'the {len(pins)} declared unconnected pins do not serve: '
            + ', '.join(f"{name} (needs {need['required']})"
                        for name, need in sorted(summary['skipped_insufficient_pins'].items()))
        )
