# G3 — Draft and ready CI, shorter runs, red `main`

The plan for phase G3 of [CI gate](roadmap.md#g3--draft-and-ready-ci-shorter-runs-red-main),
agreed on 2026-12-24. Progress, results and the handoff are in the PR
description. It implements design §5 with D-6, D-11, D-16 and D-22 to D-25.

**Not in scope:** `docs.yml` (the guide's own check, so `CI passed` doesn't cover
it), cloud sessions (G4), what any check tests.

## What planning found

From the logs of runs 51607175937, 51613286793 and 51613814218:

- `host-integration` runs alone after every other test, for 105 to 115 s, only so
  that its output prints live. `host-hil-vdev` takes 170 to 182 s on Windows and
  150 to 154 s on Linux.
- A model of four workers with those times gives this length of the test stage
  (mean of the three runs):

  | | Windows | Linux |
  |---|---|---|
  | Now | 306 s | 294 s |
  | `host-hil-vdev` split | 269 s | 294 s |
  | `host-integration` beside the others | 197 s | 210 s |
  | Both | 188 s | 209 s |

- The guide screenshots take 98 to 103 s of the Linux host job.
- The Windows host job took 609 s with a warm compiler cache and 998 to 1010 s
  without. The ready target of 12 min is out of reach for a change that recompiles
  most of the host.
- `tools/release.py` pushes the version commit straight to `main`, which a required
  check refuses without a bypass.
- GitHub counts a skipped required check as passed, and a check belongs to the
  commit, not to the run. So a job that must not count needs another name.

## Steps

1. **Stages.** `CiJob` says whether a job runs on a draft; `validate.py --affected
   REV --draft` leaves the others out. A git error still selects everything.
   `ci.yml` gets the `ready_for_review` type, and `ci:affected` on a draft selects
   the ready set. Tests: the selection of each stage, a draft job needs only draft
   jobs, the triggers and labels.
2. **Screenshots** (D-24): the Linux host job skips them on a draft. Test: the
   condition, and that `guide-preview` never runs without them.
3. **Host tests** (D-22). `host-integration` runs with the other tests.
   `host-hil-vdev` becomes `host-hil-vdev-aux`, `-motor`, `-signals` (servo, capture,
   test generator) and `-core` (every other file, so a new one is never left out).
   Tests: the plans' steps.
4. **`CI passed`** (D-23): a last job that needs every other one and fails when a
   selected job did not succeed. On a draft it is called `Draft checks passed`, and
   for a label that starts no CI `No CI for this label`. Tests: the decision, and
   that its `needs` hold every job.
5. **Red `main`** (D-11, D-25): `tools/ci_result.py` opens, edits or closes the one
   issue labelled `main-broken` after a push to `main`. A cancelled run, or one
   whose commit is no longer the head of `main`, changes nothing. Tests: each case
   with a fake GitHub. Then one real test issue, closed again.
6. **Docs:** the root `CLAUDE.md`, `docs/development.md`, `docs/agent-workflow.md`,
   the host test docs, the skills that open or finish a PR, and a note for
   agent_feedback AF4. A PR that only waits for the bench gets `ci:affected`.
7. **Proof.** A temporary workflow repeats the test stage 20 times on Windows and
   10 times on Linux, then goes. One draft and one ready run of this PR are
   compared with the targets.

## Gate

The jobs CI selects for the PR (all of them, in `amd64`), and the repeats of step
7. No `ci:full`, no bench.

## Exit criteria

- One run in each stage, with the expected jobs, linked from the PR.
- No failure in the repeats, or its cause explained and fixed.
- The test issue was opened, edited and closed.
- The settings for the merge rule are in the PR; the user makes them after the
  merge.
- No temporary CI file left.
