# T20 — Panel: Python and vdev tests

[Roadmap](roadmap.md#t20--panel-python-and-vdev-tests) · hw_tests decision D-42.

## Steps

1. Add a software test adapter that collects and runs the cases of `tools`, `hil-unit`, and the four `host-hil-vdev-*` CTest entries. Use the existing unittest discovery arguments and offline environment, and preserve pytest's IDs, parameters, and skips. Read the configured host build's CTest entries and narrow them to the selected cases, following SIM6. Tests compare the adapter with the existing collectors and exercise selection and failure reporting.
2. Add a software test controller to the existing workspace extension. Show source locations, single and grouped selection, exclusions, outcomes, output, and cancellation. A missing configured host build affects only vdev. Exercise real VS Code against a fake adapter and test the adapter's process handling separately.
3. Document how to build the vdev programs explicitly and run software tests from the panel. Verify discovery against the CI commands and run the closest local tests and `validate.py quick`.

## Gate

The panel exposes the same case IDs as the CI collectors, including pytest cases that CI skips. A selected case has the same result as the matching CI command. The extension work uses the existing `vscode` check. No `ci:full`.

## Bench

None. vdev runs are software-only.

## Exit criteria

- The software tree reports collection errors by source and stays usable when the host build is missing.
- The panel runs the selected cases and reports individual results and locations. Cancellation ends software subprocesses.
- Existing CI test commands and hardware test behavior are preserved.
