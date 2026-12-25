# G4 — Cloud sessions

The plan for phase G4 of [CI gate](roadmap.md#g4--cloud-sessions), agreed on
2026-12-24. Progress, results and the handoff are in the PR description. It
implements design §7 with D-9, D-17 and D-27 to D-30.

**Goal:** in a Claude cloud session, `quick`, single tests, Linux host tests and
H723 builds work with the same commands as on the PC, and the skills can open,
edit and finish a PR.

**Not in scope:** ESP-IDF builds (CI, D-17), Windows and bench work (the PC), the
CI stages (G3), the CI images themselves.

## What the trial found

A cloud session measured design §7 on 2026-12-24, before this plan. The results
are in design §7. What changed the design:

- Docker's client is there, but its daemon must be started (`dockerd`).
- A container needs the session's CA certificate for its downloads, and nothing
  else.
- Pulling an image takes 9 to 28 s, so nothing has to be prepared ahead.
- `quick` lacks only jscpd, and `doctor.py --for quick` also pyserial.
- Marking a PR ready works through a route of Anthropic's proxy.
- Creating a security advisory is refused.

## Steps

1. **CI images** (D-27). A module in `tools/validation/` finds a check's image
   from `CI_IMAGES` and `CI_JOBS`. On Linux without the toolchain and with
   Docker, `dev.py` and `validate.py` run themselves again in that image: the
   checkout at its own path, the user's own id, the caches under
   `~/.cache/drivelink`, and the certificate that `SSL_CERT_FILE` names. In a
   cloud session they start the daemon. When this month's image is missing, last
   month's is used. Tests with a fake Docker: the command line, the choice of
   the image, the fallback, no Docker, no second run inside a container.
2. **`tools/pr.py`** (D-28): the commands the skills need, over
   `tools/github_rest.py`. `tools/phases.py` reads PRs the same way. Tests with a
   fake GitHub.
3. **Setup** (D-30). `tools/cloud_setup.sh` and a SessionStart hook in
   `.claude/settings.json` that runs it in a cloud session only;
   `doctor.py --for cloud`. Tests: the hook's command, no effect outside the
   cloud, the doctor's lines.
4. **`test_ccache`:** the test clears the environment, and the home folder it
   then finds gives the plan a dependency cache. It gets its own home.
5. **Docs:** the skills, `docs/agent-workflow.md`, a new `docs/cloud.md`, and
   the answer to agent_feedback/D-29.
6. **Gate** in a new cloud session on this branch.

## Gate

- In a new cloud session: the hook ran, and `quick`, one `native` test, one Linux
  host test and an H723 build pass. It edits this PR's description with
  `tools/pr.py`.
- The PR selects every CI job in `amd64`. `ci:full` only if
  `tools/setup_linux.sh` or a CI image changes, which isn't planned. No bench run.

## Exit criteria

- The gate passes with no command that only a cloud session needs.
- No skill and no tool uses a `gh` command that needs GraphQL, except
  `tools/pr.py ready` on the PC.
- On Windows and on a Linux PC with the toolchain, `dev.py` and `validate.py`
  behave as before.
