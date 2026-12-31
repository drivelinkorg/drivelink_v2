# Claude cloud sessions

What differs when a session runs in a Claude cloud environment
(`CLAUDE_CODE_REMOTE=true`) instead of on a PC. The commands are the same
([development.md](development.md)); this page says which of them work and what
happens underneath.

## What works where

| Task | In a cloud session |
|---|---|
| `python3 tools/validate.py quick` | Yes |
| `python3 tools/dev.py native test`, `aux-native test` | Yes, with the session's own compiler |
| `python3 tools/faults.py run`, with entries, `--changed` or `--all` | Yes, in CI's `host` image when the session lacks the host's packages |
| `python3 tools/dev.py host configure`, `build`, `test` | Yes, in CI's `host` image |
| `python3 tools/validate.py --only` with `host-linux`, `agent`, `fw-h723`, `fw-h723-package`, `aux-f411`, `fixture`, `clang-tidy`, `clang-tidy-host`, `clang-tidy-ros`, `faults` or `renode-h723` | Yes, in the image of the check's CI job |
| The guide: `python3 tools/dev.py guide setup`, `build` | Yes, when the environment's network allows it ([below](#the-environment)) |
| `python3 tools/validate.py --only vscode` | Types and Node tests; the test in VS Code when the environment's network allows its download ([below](#the-environment)), otherwise in CI |
| ESP-IDF builds, `ros`, `deb` and the package checks | Leave them to CI (ci_gate/D-17) |
| `qemu-s3` | Leave it to CI: it runs the images that CI's firmware jobs build. `python3 tools/unit_tests.py test_qemu_s3` tests [the runner](qemu.md) |
| `python3 tools/renode_h723.py --models`, and `renode-h723` after `fw-h723` ([renode.md](renode.md)) | Yes, when the environment's network allows the download of Renode from GitHub |
| Windows builds, the GUI on a screen, the bench | On the PC |

`python3 tools/doctor.py --for cloud` checks what these need, `--for guide` the
guide's tools.

## Setup

A SessionStart hook in `.claude/settings.json` runs `tools/cloud_setup.sh`, which
installs jscpd, pyserial and the lint tools and prints one line (ci_gate/D-30). Its log is
`/tmp/drivelink_cloud_setup.log`. Outside a cloud session the hook does nothing.
If the line is missing, run `sh tools/cloud_setup.sh`: the session then started on
a branch without the hook.

## CI's images

On Linux, `dev.py host` and the checks above run themselves again in a container
when their toolchain is missing and Docker is there (ci_gate/D-27). This also
works on a Linux PC. `tools/validation/containers.py` holds the code.

- **First use** starts Docker's daemon (cloud sessions only; its log is
  `/tmp/dockerd.log`) and pulls the image: 10 to 30 s. The first build then takes
  3 to 5 minutes; later ones reuse the build folder and the caches in
  `~/.cache/drivelink/ci-images`.
- **The image** is the one CI uses for this checkout
  ([prebuilt images](development.md#prebuilt-images-images-build-images)), or last
  month's until CI has built the new month's. A branch that changes
  `tools/setup_linux.sh` has none before it merges: leave those checks to CI.
- **A wrong setting,** such as a toolchain path that doesn't exist, stays an error and
  starts no container. `CCACHE_DISABLE=1` also holds in the container.
- **The report** of a check that ran in an image is in
  `build/validate/ci-image/<check>/`; the outer run reports its result.

## GitHub

The session's proxy refuses GraphQL, so `gh pr` and `gh issue` fail. REST works.

- **Pull requests:** `python3 tools/pr.py` finds, reads, opens and edits them, and
  marks a draft ready, on a PC too (ci_gate/D-28). `--help` lists the commands.
- **The attribution line** at the end of a description comes out rewritten when a
  cloud session edits it.
- **Anything else:** `gh api repos/drivelinkorg/drivelink_v2/...`, or
  `tools/github_rest.py` in a script.
- **Refused:** deleting a branch, pushing a tag, and creating a security advisory.
  A security finding goes to the user in the session, never into public text
  ([Feedback](agent-workflow.md#feedback)).

## The environment

The environment's settings are the user's. Nothing has to be set there with full
network access. With limited access, add these allowed domains:

| Domain | Needed for |
|---|---|
| `pkg-containers.githubusercontent.com` | CI's images: `ghcr.io` sends their downloads there |
| `cdn.playwright.dev` | The guide's Chromium |
| `update.code.visualstudio.com`, and the host it sends the download to | VS Code, for the check `vscode` |
