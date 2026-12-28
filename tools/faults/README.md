# Fault catalog (`tools/faults.py`)

Faults planted on purpose, each with the software tests that must notice it. An entry that holds shows
that these tests fail when the behavior they guard is broken. Such proofs let a hardware case leave the bench part of a pull request
(simulation/D-5, simulation/D-36). The design is in
[plans/simulation/design.md](../../plans/simulation/design.md#10-fault-catalog).

## Commands

```text
python tools/faults.py check                 # every entry is complete and its old text matches once
```

## Files

| File | Holds |
|---|---|
| `catalog/<area>.yaml` | The entries of an area |
| `cases.yaml` | The hardware cases: areas, behaviors and what stays on hardware |

The tests are in `tools/tests/test_faults.py`.

## An entry

```yaml
area: core                       # the file's name, and an area of cases.yaml
entries:
  - id: FC-CORE-01
    behavior: REVERT brings back the saved device name.
    fault:
      file: firmware/components/core/src/core.cpp
      old: |-                    # matches once in the file
        m_name = cfg.name;
            if (!m_pending.active()) {
      new: |-
        if (!m_pending.active()) {
    tests:                       # every one of them must fail
      - runs: native
        file: firmware/test/native/tests/test_core_persistence.cpp
        case: Device name is live while armed, SAVE persists, REVERT restores and reset clears
      - runs: vdev
        file: host/test/hil/test_identity.py
        case: test_identity
        body: [host/test/identity_smoke.py]
    covers: [S3-06/revert]
    history: none
    history_reason: No defect of REVERT is recorded.
```

| Field | Rule |
|---|---|
| `id` | `FC-<AREA>-<number>`, unique. A deleted entry's number is not used again |
| `fault.file` | C or C++ code that a board runs, under `firmware/components`, `firmware/platforms`, `firmware/targets`, `aux_controller`, `protocol`, `hwcaps` or `vendor/xio_fusion`. Tests, native backends, simulations, mocks and generated files are refused |
| `fault.old`, `fault.new` | The old text matches once, whatever the file's line ends are |
| `tests[].runs` | `native`, `aux-native` or `host` (a doctest case), or `vdev` (a pytest case of the HIL suite on vdev) |
| `tests[].case` | The whole name. The file defines it once, so a renamed test fails in `check` |
| `tests[].body` | For a pytest case, the files with its steps: a change to one runs the entry |
| `fails_by` | How the tests fail: `assertion` (when left out), `crash`, `timeout` or `build`. All but the first need a `fails_reason` |
| `covers` | Behaviors of `cases.yaml` as `<case>/<behavior>`. An empty list needs a `covers_reason` |
| `history` | Past defects of the behavior, each with `defect` (a sentence) and the number of its `issue` or `pr`. Or `none`, with a `history_reason`. The text stands on its own: folders under `plans/` are deleted one day |

Write `file:` and `body: [...]` on one line each and without quotes. CI reads the names from the lines, because the job that
selects the others has no PyYAML. `check` compares them with the parsed file.

## The case table

Each case of `cases.yaml` has its `areas`, its pytest `node`, its `behaviors` (a short name and a sentence each) and
`keep`: what stays on hardware, and why. `behaviors: null` says that nobody has gone through the case yet, and counts
as open (simulation/D-52).

## The copy

A fault is never planted in the checkout. `build/faults/tree/` gets the files of the working tree: tracked ones as they
are now, and new ones that git doesn't ignore, without symlinks. The next run compares contents and writes only what differs, so builds stay
incremental, and a fault that a cut-off run left there is taken back first. A lock refuses a second run in the
same checkout. Deleting `build/faults/` costs only the next build.
