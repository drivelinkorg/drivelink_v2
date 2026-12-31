"""Measure the production clock model on TCP, CH343 or Pi GPIO-UART.

Default gates test estimate stability, not absolute clock accuracy. --jitter-us
100 is the deferred Pi target for the p95 held-out low-RTT midpoint residual.
Use --warmup-only for a short workflow dry run. Raw production timestamps and
model snapshots are retained in --report for independent inspection.
"""
import argparse
import json
from pathlib import Path

from bench import Device, is_serial, is_vdev, preflight, run_json

LONG_DURATION_S = 180


def percentile(values, fraction=.95):
    ordered = sorted(values)
    assert ordered, 'no mature measurements'
    return ordered[min(len(ordered)-1, int((len(ordered)-1)*fraction))]


def usable(samples, info):
    """The samples to judge. vdev's time catches up in jumps after a delay of the PC (host/vdev/README.md), and one inside a
    ping makes the device take longer than the whole round trip: the host refuses such a sample, which has no RTT.
    Only a few may have one, and a sample whose device time runs backwards stays in."""
    if not is_vdev(info):
        return samples
    kept = [s for s in samples if s['rtt_us'] is not None or s['esp_tx_us'] - s['esp_rx_us'] <= s['host_rx_us'] - s['host_tx_us']]
    assert len(samples) == 1 or len(kept) >= .8 * len(samples), ('too many jumps of the clock inside pings', samples)
    return kept


def ping(cli, info, tries=3):
    """One accepted time sample; vdev may need another try."""
    for _ in range(tries):
        if samples := usable(cli('time-ping')['samples'], info):
            break
    assert samples and samples[0]['accepted'], samples
    return samples[0]


def run(args, cli=None):
    cli = cli if cli is not None else Device(args.cli, args.endpoint)
    info, _ = preflight(cli)  # fail before mutation on dirty/configured/armed devices
    assert cli('status')['arm_state']==0, 'requires disarmed device'
    capture=cli('capture-status')
    assert capture['state']=='idle' and not capture['configured'], 'requires unconfigured capture'
    try:
        if args.traffic:
            cli('sub-config', 0, 0, 1, '5:0:256', '5:0:257', '5:0:259')
            cli('sub-enable', 0, 'true')
            cli('capture-config', 0, 1, 1024, 512, 'manual', '5:0:256', '5:0:257', '5:0:259')
            cli('capture-arm')
        envelope, = run_json(args.cli, cli.endpoint, 'time-sync', args.duration, timeout=args.duration + 30)
        data = envelope['data']
        Path(args.report).parent.mkdir(parents=True, exist_ok=True)
        Path(args.report).write_text(json.dumps(data, indent=2)+'\n')
        samples = usable(data['samples'], info)
        assert len(samples) >= 3 and all(s['accepted'] for s in samples), 'invalid/insufficient samples'
        assert len(samples)/(len(samples)+data['timeouts']) >= .95, data['timeouts']
        for s in samples:
            assert s['host_rx_us'] >= s['host_tx_us'] and s['esp_tx_us'] >= s['esp_rx_us']
            assert s['mapping_valid'] and s['mapping_generation'] == s['boot_generation'], s
            model = s['model']
            expected = model['host_reference_us'] + model['slope']*(s['esp_rx_us']-model['device_reference_us'])
            assert abs(s['mapped_host_us']-expected) <= 2, (s['mapped_host_us'], expected)
            assert s['mapped_uncertainty_us'] >= model['min_rtt_us']/2, s
        residuals, changes = [], []
        for s in samples:
            m = s['model']
            if s['prior_prediction_us'] is None or not m['drift_valid']:
                continue
            # Held-out: prediction was made before inserting this sample.
            # Its processing midpoint maps at prior slope (reported separately).
            if s['rtt_us'] > m['min_rtt_us']*2+100:
                continue
            midpoint = (s['host_tx_us']+s['host_rx_us'])/2
            prior = s['prior_prediction_us'] + s['prior_slope']*(s['esp_tx_us']-s['esp_rx_us'])/2
            current = m['host_reference_us']+m['slope']*(s['esp_rx_us']-m['device_reference_us'])
            residuals.append(abs(midpoint-prior))
            changes.append(abs(current-s['prior_prediction_us']))
        summary = {'samples': len(samples), 'duration_s': args.duration, 'timeouts': data['timeouts'], 'traffic': args.traffic,
                   'rtt_p95_us': percentile([s['rtt_us'] for s in samples]),
                   'model': samples[-1]['model'], 'report': args.report}
        if not args.warmup_only:
            assert len(residuals) >= 8, 'not enough held-out low-RTT samples'
            summary.update(residual_p95_us=percentile(residuals), prediction_change_p95_us=percentile(changes))
            assert samples[-1]['model']['drift_valid'], summary
            assert summary['residual_p95_us'] <= args.jitter_us, summary
            assert summary['prediction_change_p95_us'] <= args.change_us, summary
        if args.traffic:
            cli('capture-trigger'); cli('capture-wait', 15000)
            captured=cli('capture-read')
            rows=[row['typed_values'] for row in captured['rows']]
            summary['device_overruns']=max(row[1] for row in rows)
            summary['longest_tick_us']=max(row[2] for row in rows)
            if is_serial(cli.endpoint) and not is_vdev(info):
                assert summary['device_overruns']==0, summary
        print('PASS time '+json.dumps(summary))
        return summary
    finally:
        if args.traffic:
            cli('capture-abort');cli('sub-clear',0)
            cli.reboot(save=False)  # clears volatile capture; no saved edits


if __name__ == '__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cli', required=True)
    ap.add_argument('--endpoint', required=True)
    ap.add_argument('--duration', type=int, default=LONG_DURATION_S)
    ap.add_argument('--report', default='build/time-smoke.json')
    ap.add_argument('--traffic', action='store_true')
    ap.add_argument('--warmup-only', action='store_true')
    ap.add_argument('--jitter-us', type=float, default=2000)
    ap.add_argument('--change-us', type=float, default=2000)
    args=ap.parse_args()
    assert 1 <= args.duration <= 3600 and args.jitter_us>0 and args.change_us>0
    run(args)
