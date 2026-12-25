# CI gate — Design

CI becomes the only gate for a PR, so it has to be quick and trustworthy, and a
session has to be able to do its work on the PC or in the cloud. Decisions are
in [decisions.md](decisions.md), phases in [roadmap.md](roadmap.md).

**Out of scope:** what the release jobs check, the `arm64` cells, the bench and
its rules, and the nightly and deep duplication reports.

## 1. Where the time goes

Measured on 2026-12-24 from `build/validate/summary.json` in the PC's worktrees
and from GitHub's run data.

| What | Figure |
|---|---|
| Last five local `affected` runs | 9, 12, 26, 29 and 50 min |
| Successful PR runs in CI (last 60) | median 10 min, 9 in 10 within 17 min, longest 19 min |
| `gen` on the PC | 195 to 452 s, of which the scripts' own tests 156 to 345 s |
| `native` in the worst mixed run | 777 s, with 60 s in its test step |
| Longest recorded wait for a build slot | 517 s |
| CI, Windows host tests | 11 to 17 min; the longest job in most runs |
| CI, Linux host tests | 8 to 12 min, of which about 105 s render guide screenshots |
| PR runs cancelled by a newer push | 64 of the last 200 |
| Last 12 failed CI runs | 10 include the Windows host tests |

- **Local waiting:** a `build` step holds one of two machine-wide slots, and
  `test` steps within one run never overlap. The report records only the slot
  wait, so the wait for the test lock is invisible.
- **CI queueing:** the organisation is on GitHub's free plan, which runs
  [20 standard jobs at once](https://docs.github.com/en/actions/reference/limits).
  A PR that selects every job uses about 22, so one PR can fill the quota and
  others wait. In run 51550571151 jobs that need only `changes` started up to
  five minutes after it.

## 2. Rules for a session (G1)

| When | What runs | Where |
|---|---|---|
| While coding | One target, one filtered test (§3) | The session |
| Before a push | `python tools/validate.py quick` (§4) | The session |
| After a push | The jobs of §5 | CI |
| On a failure | Auto-fix or the session's own watch reports it; the session fixes it and stops after two failed attempts on the same job (D-31) | The session |

- Where Auto-fix is missing or blocked, the session watches CI with one
  background loop (D-31).
- What needs hardware stays as it is: bare-board checks when device behaviour
  changes, and `/bench-run`.
- The rules are written in the root `CLAUDE.md`, `docs/agent-workflow.md` and
  `docs/development.md`. The skills, `README.md`, `docs/setup.md` and
  `tools/doctor.py` name the commands.

## 3. Single tests (G1)

`python tools/dev.py native test "<filter>"`, `aux-native test "<filter>"` and
the existing `host test "<regex>"`:

- Build only the target that holds the test, then run the matching tests.
- **Fail when nothing matches.** doctest reports success for a filter that
  matches no case: the `*SetTiming*` example in `docs/development.md` skips all
  894 tests and passes. G1 also corrects that example.
- Take no build slot and use at most four compile jobs (D-15).

After an edit, the native build took 0 to 14 s in most recorded runs and 92 s
in the slowest. Starting the test program takes 0.1 s.

## 4. `quick`, `gen` and `tools` (G1)

`gen` has no input list, so any code change reruns everything in it. It splits:

| Check | Holds | Runs on |
|---|---|---|
| `gen` | Every generator's `--check`, and the few tests that read the whole repo (such as decision IDs and the CI job inputs) | Almost every change, as today |
| `tools` (new) | The tests of the scripts and generators: `tools/tests`, `tools/gen/tests`, `tools/hwcaps/tests`, `tools/handbook/tests`, `tools/genlib/tests`, and the agent-doc tests now in `docs` | A change to `tools/`, `.github/` or another file those tests read |

- **Inputs:** G1 lists the files each test reads outside `tools/`. `main` runs
  every check, so an input left out shows there after the merge, not never.
- **Parallel:** four test files at a time took about 100 s in total on the PC.
  `test_affected.py` alone takes 70 s, 24 s of it in one test, so it gets faster
  or splits.
- **Isolation:** the runner keeps `unit_test_env()`. Without it a test read the
  PC's real bench inventory and failed.
- **Windows:** a `tools-windows` job runs the same check (D-10). `gen` and the
  tool tests run only on Linux in CI today.
- **`quick`** is `gen`, `docs` and `dup`, within a minute on the PC. It becomes
  what D-2 describes, on every OS, with no compiler needed.

## 5. CI stages (G3)

| Stage | Jobs, when the change affects them |
|---|---|
| Draft | `native-tests`, `docs`, `dup`, `hil-unit`, the tool tests on both systems, `host-linux-tests`, `agent`, `firmware`, `firmware-package`, `aux-s3`, `fw-h723`, `fixture` |
| Ready, or a draft labelled `ci:affected` | All of the above, and `host-windows-tests`, `host-windows-package`, `linux-package`, `linux-install`, `ros`, `ros-deb`, `apt-repo`, `apt-install`, `guide-preview` |
| `ci:full`, `main`, tags | As today |

- **Trigger:** `ready_for_review` joins the `pull_request` types; it is
  [not a default type](https://docs.github.com/en/actions/reference/workflows-and-actions/events-that-trigger-workflows).
  The selection stays in `tools/validation/ci_affected.py`.
- **Merging a draft:** GitHub
  [refuses it](https://docs.github.com/en/pull-requests/collaborating-with-pull-requests/proposing-changes-to-your-work-with-pull-requests/about-pull-requests),
  so a job left out of a draft can't be missed that way.
- **Merging a ready PR early** (D-23): `main`'s ruleset held only `deletion` and
  `non_fast_forward` on 2026-12-24, so GitHub allowed a merge while CI failed or
  still ran. The last job, `CI passed`, is green only when every selected job
  succeeded, and the user makes it required. A draft's last job is called `Draft
  checks passed`, because a check counts for the commit whichever run made it.
  `docs.yml`, the guide's check, is a workflow of its own and isn't covered.
- **Cost:** marking a PR ready runs the draft's jobs again on the same commit.
- **A PR with a bench part** stays a draft until the bench passes, so its Windows
  jobs run late unless it gets `ci:affected`.
- **Shorter runs** (D-22, D-24): `host-integration`, 105 to 115 s, ran alone after
  the other host tests and now runs beside them. `host-hil-vdev`, one CTest of 150
  to 180 s, splits into four. A draft skips the guide screenshots, about 100 s of
  the Linux host job.
- **Targets:** a draft run within 10 min and a ready run within 12 min, when no
  other run is queued. A change that recompiles most of the host misses the second:
  the Windows host job took 17 min with a cold compiler cache.
- **Red `main`** (D-11): the last job of a push to `main` opens, updates or closes
  one issue labelled `main-broken`. A cancelled run changes nothing.

## 6. The failing Windows tests (G2)

| Test | Run | What the log shows |
|---|---|---|
| `gui-tune` | 51559244794 (`main`) | The vdev disarmed with reason 4, `LoopStalled`, after 482 overruns of loop 0; the tune never reached Running |
| `gui-aux-update` | 51553381464 (`main`) | Stopped at its 300 s limit; it normally takes 48 to 56 s |
| `host-hil-vdev`, `test_testgen_mock` | 51549225398 (PR) | The testgen start was refused with Detail 42, `DisarmRaced` |
| `host-concurrency` | 51532117354 (`main`) | A DISARM finished within 50 ms where the test expects it blocked, and the peer's socket was reset (`test_async.cpp:226` and `:42`) |

- **Hypothesis for the first and third:** four CTest workers on the runner's
  four CPUs starve the vdev's real-time loops, which then disarm as designed.
  Not confirmed.
- `host-concurrency` runs alone, so load from other tests doesn't explain it.
  The hang in `gui-aux-update` has no explanation yet.
- **Proof** (D-8): the whole Windows test stage, with its normal four workers,
  20 times with no failure, spread over a few jobs. The step that repeats it is
  removed before the PR is ready.

## 7. Cloud sessions (G4)

Measured on 2026-12-24 in a cloud session whose environment had full network
access. What the session couldn't show is from Anthropic's docs on
[cloud environments](https://code.claude.com/docs/en/cloud-environments), marked
"docs".

| Fact | Effect here |
|---|---|
| Ubuntu 24.04, 4 CPUs, 15 GB RAM, 60 GB free disk, root | The GUI needs Qt 6.10, from Ubuntu 26.04 |
| GCC 13.3, CMake, Ninja, Node 22 and Python 3.13 are there; jscpd, pyserial and ccache are not | Native tests run without a container: one took 96 s from a clean checkout |
| Docker's daemon isn't running; `service docker start` fails, `dockerd` works | The tools start it |
| `base`, `host` and `arm` pull in 9, 28 and 17 s | They are pulled when first needed |
| A container's HTTPS downloads fail until it has the session's CA certificate (`SSL_CERT_FILE`) | It is mounted |
| In the images, a host test took 164 s and `fw-h723` 271 s, both from a clean checkout | Both are usable while coding |
| `ghcr.io` sends downloads to `pkg-containers.githubusercontent.com`, which isn't on the default allowlist (docs); neither is `cdn.playwright.dev` | An environment with limited network access has to add both |
| A setup script in the environment's settings reruns when its text changes or after about two days (docs) | It would lag behind the repo, so a hook in the repo does the setup (D-30) |
| The proxy rejects GraphQL, so `gh pr` and `gh issue` fail; REST reads and writes work | The skills and tools use REST (D-28) |
| `POST /repos/{owner}/{repo}/pulls/{n}/ccr/ready_for_review` marks a PR ready. Only the proxy knows it; its GraphQL refusal names it, the docs don't | `tools/pr.py ready` uses it, and tells the session to ask the user when it is refused |
| Creating a security advisory is refused (403); creating an issue works | agent_feedback/D-29 |
| Playwright's browser download took 22 s | The guide needs no change here (D-29) |

- **CI images** (D-27): on Linux without the toolchain and with Docker,
  `validate.py` and `dev.py` run themselves again in the check's CI image. The
  tag comes from `ci_images.py`, so a session builds with what CI uses. The tag
  changes every month; until CI has built the new one, last month's is used.
- **Setup** (D-30): a SessionStart hook runs `tools/cloud_setup.sh`, and
  `doctor.py --for cloud` reports what is missing.
- **Pull requests** (D-28): `tools/pr.py` holds the commands the skills need, the
  same on the PC and in the cloud.
- **ESP-IDF** builds are left to CI (D-17), and Windows and bench work to the PC.
- One `test_ccache` test failed in cloud containers (#324, #343): it read the
  session's real home folder.
