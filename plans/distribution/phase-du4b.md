# DU4b — Plans, methods, backup, CLI

The plan for phase DU4b of [Distribution](roadmap.md#du4b--plans-methods-backup-cli), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements the rest of design §7, the common part of §10, and §12, with D-15,
D-33, D-50, D-51 and [D-DU4b-1 to D-DU4b-7](decisions/DU4b.md).

**Goal:** the CLI finds a version, downloads and checks it, backs up the configuration and installs it, for a main and its auxes as one
set. DU6 and DU7 then only add their methods over a cable.

**Not in scope:** the CLI's `app` commands (DU10a, DU10b), boards in a loader, and going on with a saved plan after an interruption (DU6, DU7),
flashing through the agent (DU8).

**Size:** about 3800 lines. Difficulty 7, importance 10. If steps 1 to 3 pass 2500 lines, the user is asked about splitting off the CLI.

## Steps

1. **Plans.** `host/update/` reads what is installed, the main with its auxes, and turns an assessment into ordered steps: what each does, what it
   erases, and what the user has to do. An agent that still runs its old version gets the command that restarts it, with the warning
   that the restart disarms every device.
   *Tests:* one table of cases, the old agent among them.
2. **Backup.** The configuration as YAML with the device ID, in DriveLink's data folder. It has unsaved changes too, and the plan says that
   the restart drops them. If it fails, nothing is flashed.
   *Tests:* on vdev a backup that restores, and one that can't be written.
3. **Methods.** One interface: find, plan, run with progress, cancel, verify, and what to do after a failure. Behind it OTA, aux update
   and aux recovery of `libdrivelink`.
   *Tests:* one suite for every method with a fake one, then vdev.
4. **CLI.** `versions`, and `firmware find`, `download`, `check`, `install` and `recover`. `drivelink-cli-test` from the same sources takes its
   index address, keys and plain HTTP from the environment.
   *Tests:* on vdev an install from a signed index on a local server; an older device; cancelling; a withdrawn version; an index that is
   old or missing; the shipped program ignores the variables of the test program.
5. **Packages.** libcurl and the certificates for the Debian packages, the notices of Monocypher and miniz in both lists.
   *Tests:* the package and installer smoke tests.
6. **Docs.** READMEs, design §7, §10 and §12, notes for DU6, DU7 and DU9a.
   *Tests:* `quick`.

## Gate

`ci:full`: the packages change on every architecture. The install from a test index passes on Windows and Linux.

## Bench

None: no firmware file changes. The released CLI on real boards is part of DU12.

## Exit criteria

- On vdev, from a test index on Windows and Linux, the CLI finds, downloads, checks, backs up and installs over OTA, and updates an aux.
- No command asks a question. Without `--yes` nothing on a device changes.
- A failed backup or a refusal leaves the device as it was.
- Each failure has a fixed code and the next step in words.
- `drivelink-cli` has no way to take another index, key or plain HTTP.
