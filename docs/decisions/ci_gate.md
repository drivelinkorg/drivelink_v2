> **Frozen record.** Moved unchanged from
> `6625d032:plans/ci_gate/decisions.md` when the initiative finished and never
> edited; its links are not checked (handbook/D-23). Outside `plans/`, cite a
> row as `ci_gate/D-<n>`. The index of every decision log is
> [README.md](README.md).

# CI gate — Decisions

Every decision taken with the user, in order. A change adds a row and marks
the old one "superseded by D-n". D-1 to D-13 were taken in the planning
discussion on 2026-12-24; D-14 to D-17 were proposed in the plan,
D-18 was taken when G1 was planned, D-22 to D-26 when G3 was, and D-27 to D-30
when G4 was. D-31 was taken on 2026-12-25 and D-32 on 2026-12-28. The evidence
is in [design.md](design.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-24 | Gate | CI is the only gate. No rule asks for a local suite before a push. Chosen over a small local gate with `native`, because sessions wait there for the PC's build slots. |
| D-2 | 2026-12-24 | Before a push | A check of about a minute that compiles nothing: generated files, agent docs and duplication. |
| D-3 | 2026-12-24 | While coding | A session builds one target and runs one filtered test where it works, on the PC or in the cloud. A filter that matches no test fails. Suites are left to CI. |
| D-4 | 2026-12-24 | After a push | The session turns on Auto-fix and stops. It is woken by a failure, a conflict or a review comment, and reports to the user when the same job fails after two fix attempts. *Superseded by D-31.* |
| D-5 | 2026-12-24 | Tool tests | The tests of the repo's own scripts leave `gen` for a check of their own that runs only when its inputs change, several test files at a time. |
| D-6 | 2026-12-24 | Draft PRs | A draft runs the quick set: native, docs, duplication, Linux host and firmware. A ready PR runs everything the change affects, on every push. A label runs that on a draft. |
| D-7 | 2026-12-24 | Flaky tests | The causes are found and fixed. Chosen over retrying failed tests, which hides timing bugs, and over taking the tests out of the PR gate. |
| D-8 | 2026-12-24 | Proof | A flaky test counts as fixed after the Windows test stage passes 20 times in CI with no failure. |
| D-9 | 2026-12-24 | Cloud or PC | The user decides for each session. The repo works in both and names no default. |
| D-10 | 2026-12-24 | Windows tools | A small Windows CI job runs the tool tests when their inputs change. It replaces the rule that a new or changed check runs once locally on Windows. |
| D-11 | 2026-12-24 | Red `main` | CI opens or updates one tracking issue with the failed jobs and the commit, and closes it when `main` passes. The user chooses who fixes it. |
| D-12 | 2026-12-24 | Local modes | `quick` becomes the check of D-2. `affected` and `full` stay as optional commands that no rule asks for. |
| D-13 | 2026-12-24 | Initiative | Planned as an initiative, in place of four one-off changes. |
| D-14 | 2026-12-24 | Name | Folder `plans/ci_gate/`, phase prefix `G`, branches `ci_gate-phase-<id>`. |
| D-15 | 2026-12-24 | Single-test command | It extends `tools/dev.py`, which already has `host test [REGEX]`, with `native test` and `aux-native test`. Its build takes no build slot and is capped at four compile jobs. |
| D-16 | 2026-12-24 | Label | The label of D-6 is `ci:affected`. `ci:full` keeps its meaning. |
| D-17 | 2026-12-24 | ESP-IDF in the cloud | ESP-IDF builds are left to CI: the image is 4.3 GB compressed. |
| D-18 | 2026-12-24 | Repository tests | The script tests that check the repository's own content (decision citations, QML imports, skills, plans) live in `tools/tests/repo/`. `gen` runs those about code and `docs` those about plans and skills. Chosen over leaving them in the `tools` check, whose CI jobs would then run on most PRs. |
| D-19 | 2026-12-24 | Native timed waits | On Windows the native backend of `core_os` waits on high-resolution waitable timers, so vdev's loops run at their set rate. Chosen over lower loop rates in the tests, which leave vdev wrong for the next test. |
| D-20 | 2026-12-24 | Refused ARM in tests | Test helpers repeat a command that arms (`arm`, `testgen-run`, `cmd-run`) on Busy/`DisarmRaced` only, which guarantees no effect. The core's safety code stays unchanged. *Superseded by D-32.* |
| D-21 | 2026-12-24 | Loop priority on Windows | The native backend of `core_os` runs its periodic task and timer threads at time-critical priority on Windows, always and not only in tests. At normal load of the CI runner vdev's loops missed over 90 % of their ticks and refused about half of the configuration changes; with it none of 489,199. A loop that hangs occupies one CPU core. |
| D-22 | 2026-12-24 | Host test stage | `host-integration` runs beside the other host tests, and `host-hil-vdev` splits into four CTests. The split alone, as first planned, saves about 35 s on Windows and nothing on Linux; both together save 85 to 120 s. |
| D-23 | 2026-12-24 | Merge rule | `main` requires the job `CI passed`, which is green only when every selected job passed. Repository admins can bypass it, because `tools/release.py` pushes the version commit straight to `main`. The user makes the setting, in a ruleset of its own, because a bypass covers its whole ruleset. On a draft's quick run, and on a PR into another branch, the job has another name, so its result never counts for a merge into `main`. |
| D-24 | 2026-12-24 | Guide screenshots | The Linux host job renders them in every stage but a draft. Chosen over rendering only for `guide-preview`, which would show a broken GUI scenario first on `main`. |
| D-25 | 2026-12-24 | Issue trial | The `main-broken` issue is tried before the merge with one real test issue, made from a past failed run and closed from a past green one. |
| D-26 | 2026-12-24 | Agent tests | The Linux host job skips the tests labelled `agent`, which the `agent` job runs, as the docs already said. CI ran them twice, about 87 s of one worker. |
| D-27 | 2026-12-24 | CI images | On Linux without the toolchain and with Docker, `dev.py` and `validate.py` run themselves again in the check's CI image. Chosen over a separate launcher that sessions must know about. Native tests keep the session's own compiler. |
| D-28 | 2026-12-24 | PR commands | `tools/pr.py` replaces `gh pr` in the skills, over REST, on the PC and in the cloud. Marking a PR ready uses the cloud proxy's own route there and `gh pr ready` on the PC. Chosen over raw `gh api` calls in the skills and over a note for cloud sessions. |
| D-29 | 2026-12-24 | Guide in the cloud | No change to the guide's build: Playwright's download works with full network access, and the docs name the host for limited access. Chosen over a fallback to the installed Chrome, a different version than CI's. |
| D-30 | 2026-12-24 | Cloud setup | A SessionStart hook in the repo's `.claude/settings.json` runs `tools/cloud_setup.sh` in a cloud session and does nothing elsewhere. Chosen over a script in the environment's settings, which reruns only when its text changes or after about two days, and over a step each session runs itself. |
| D-31 | 2026-12-25 | After a push | The session turns on Auto-fix, watches CI and fixes the failures. Where Auto-fix is missing or blocked, it watches with one background loop over `python tools/pr.py checks`. It reports to the user when the same job fails after two fix attempts. Supersedes D-4, under which a session without Auto-fix stopped after its push. |
| D-32 | 2026-12-28 | Refused ARM | The core waits out the disarmed monitor's stop gate, for a bounded time, and attempts the ARM or ACK_FAULT again itself; one that a real disarm cancelled stays refused. No client and no test helper repeats Busy/`DisarmRaced` any more. Supersedes D-20. Chosen over a detail code of its own for the sweep, on which the CLI, the GUI and the ROS plugin would each repeat. |
