"""Descriptor-driven module conformance HIL tests."""
from __future__ import annotations

import pytest

from bench import write_json
from hil._conformance import (
    CORE_PINLESS_TYPES, MODULE_CATALOG, VARIANTS, check_accounting, run_conformance_suite,
)


@pytest.mark.hil(
    group='core',
    needs=('bare',),
    image='normal',
    targets=('vdev', 'bench'),
    every_vdev=True,
    checklist=('HIL-CONFORMANCE',),
)
def test_conformance_pinless(device, bench, evidence, bare):
    """On vdev one run of all types: those with pins too, on the board's documented ones."""
    simulated = bench.target == 'vdev'
    summary = run_conformance_suite(
        device, target='vdev' if simulated else bench.board.conformance_target, mode='all' if simulated else 'pinless',
        pins=bench.pool('gpio') if simulated else (), board=bench.board, catalog=MODULE_CATALOG)
    write_json(evidence.path('conformance_pinless.json'), summary)
    evidence.metric('tested_count', len(summary['tested']))
    evidence.metric('excluded_count', len(summary['excluded']))
    check_accounting(summary)
    tested = {row['name'] for row in summary['tested']}
    assert CORE_PINLESS_TYPES <= tested, sorted(CORE_PINLESS_TYPES - tested)
    if simulated:
        assert not summary['skipped_insufficient_pins'], summary['skipped_insufficient_pins']
        assert {row['variant'] for row in summary['tested'] if row['name'] == 'imu.i2c'} == {
            variant.name for variant in VARIANTS['imu.i2c']}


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
