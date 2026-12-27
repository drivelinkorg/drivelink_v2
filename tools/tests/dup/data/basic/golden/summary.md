### Duplication (gate)

**Fails**: 1 new, 1 grown, 1 changed, 1 stale; 4 copy groups (1 known, 0 out of date, 4 in the baseline). 1 near-miss and 1 semantic groups reported. 13.4% of 625 scanned lines are in copies.

| Component | Copy groups | Duplicated lines | `existing` | Change against the baseline |
|---|---:|---:|---:|---|
| (cross-component) | 1 |  | 1 | 1 grown |
| fw/core | 2 | 32 (13.3%) | 1 | 1 grown |
| fw/drv | 2 | 24 (17.1%) | 2 | 1 changed, 1 grown |
| host/gui | 1 | 10 (11.1%) | 1 | 1 grown |
| tools | 1 | 18 (11.6%) | 1 | 1 new, 1 stale |

Details: `dup-report.txt` and `dup-report.json` in the dup reports artifact (`build/dup/<level>/` locally).
