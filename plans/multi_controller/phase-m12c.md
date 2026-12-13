# M12c — Configuration and CLI

Next: done. M13 can start after the M12c PR merges.

M12c gives CLI users a read-only way to preview hardware assignments. It builds on the M12b SDK from [PR #250](https://github.com/drivelinkorg/drivelink_v2/pull/250). The estimate is 2,000–3,000 changed lines across code, tests and docs. Difficulty 7, importance 8.

## Agreed behavior

- Without `--output`, run the planner and show the report. Text and JSON reports show the allocation status, diagnostics and each resolved `auto` field.
- Connected planning uses the pending snapshot. It verifies the main board and registry. When aux identity is unavailable, require a declaration for the node being allocated and warn that it is unverified. Refuse known incompatibilities. Defer live aux verification until a read-only identity source is available.
- Offline planning uses the board and optional resolved baseline. An offline patch requires a baseline. CLI board flags override YAML or JSON metadata offline. An optional plan-only `--uart-link-pins TX,RX` overrides the factory UART pair for offline planning.
- `--patch` writes the resolved input shape. `--patch --expand` writes the full effective layout. Output is ordinary YAML with planning metadata removed. Preserve fixed values, explicit nulls and parameter omission in the resolved input shape.
- `optimal` and `feasible` exit 0 and may write a file. `feasible` includes a warning. `infeasible` exits 2 and `exhausted` exits 4. Both leave the output destination untouched. Only allocation fields explicitly marked `auto` resolve.

## Checklist

- [x] Add planning input and CLI options in `host/config_yaml` and `host/cli`. Test board precedence, invalid metadata, baselines, catalogue lookup and UART overrides.
- [x] Connect the SDK to the CLI and emit reports and output. Test all statuses, output shapes and file handling. Prove read-only operation on vdev. Validate, diff and apply full and patch outputs on compatible vdevs.
- [x] Update CLI help, READMEs and the guide. Add package smoke coverage for the CLI and catalogue lookup from another working directory.
- [x] Run the phase checks and record evidence and the M13 handoff.

## Gate

Run `native`, `host-win`, `host-linux` as available, `guide` and the package smoke tests. Run changed checks on Windows where supported and `quick` before pushing. Affected CI is the PR gate. This phase changes host software only and uses vdev for connected checks. Exit when the installed CLI reports in every mode and emits files that the ordinary configuration commands can consume.

## Local evidence

- Windows `quick` passed `host-win`, `native` and `hil-unit` at `ebb43474` and reused unchanged `aux-native` evidence. `gen` passed at `88e3d3a6` with the inherited Git configuration isolated from the test process. The Windows host run verified the restored SDK install smoke.
- `host-linux` passed at `88e3d3a6`. The guide build and checks passed with the final guide edits. The Windows `installer` and Linux `deb` checks passed at `ebb43474`, including offline planning with the packaged catalogue from a scratch directory.
- The affected amd64 CI jobs are the PR gate. The Linux installed-package job checks the CLI invoked by name after package installation.
