---
name: drivelink-tooling
description: Add or change DriveLink development tools, external executable or SDK discovery, worktree configuration, launcher profiles, or CI and bench integration affected by those changes.
---

# DriveLink tooling

Use this skill when a change affects how DriveLink finds, configures, or runs a development tool. Start with the [toolchain locations](../../../docs/development.md#toolchain-locations). For bench changes, also read the [bench instructions](../../../docs/bench.md).

## Trace the entry points

- Name the commands that must work and where they run. Include Windows PowerShell and Git Bash, native Linux or WSL, and the hosted CI jobs that use the change.
- Before changing or removing a helper, executable name, config key, environment variable, or CLI flag, search for the exact old name from the repo root. For example, run `rg -n --hidden -g '!.git' -F -- 'windows_ccache_exe' .`. Read the callers, including inline code in `.github/actions/` and workflow YAML, setup scripts, CMake presets and toolchain files, packaging, IDE tasks, and agent hooks. Preserve an existing caller's contract or migrate the caller and its test in the same change.
- Treat provisioning, discovery, and execution as separate checks. In PR #296 the pinned Windows ccache installed successfully. Both Windows jobs then failed because the composite action still called a deleted Python helper. Reproduce the failing step itself when investigating CI.

## Use the shared environment

- Add machine-specific discovery to [workspace.py](../../../tools/validation/workspace.py). Keep the precedence of explicit argument, environment override, ignored worktree config, machine config, and platform detection. Explain invalid explicit values through the shared fix message. Keep installations, machine paths, and bench state outside Git.
- Put child-process PATH and toolchain setup in [toolchains.py](../../../tools/validation/toolchains.py). Use or extend a profile for `python tools/devenv.py <profile> -- <command>` and reuse it where validation or another tool needs the same environment. Keep CI's provisioned versions and pinned tool paths working. Give Linux and WSL appropriate native defaults or a clear unavailable message for unsupported tools.
- Add the tool to the [doctor](../../../tools/doctor.py) goal that needs it, with a concrete fix. Update the [config example](../../../docs/workspace.example.toml) and toolchain docs when adding a setting. Keep phase-specific dependencies optional outside the phase that needs them.
- For bench tools, reuse shared inventory, board identity and lock resolution. Follow the bench approval rules for hardware actions. Use check-only setup for discovery and get approval before downloading tools or changing installed software or persistent user settings.

## Verify the real caller

- Add focused coverage under `tools/tests/` for the changed behavior. When CI embeds the call, run the relevant action step or exercise its executable body in a regression test with isolated config and outputs. A local validator pass covers only the paths it executes.
- Verify the normal entry point from a fresh worktree using shared config and a fresh shell. Run the relevant doctor goal and exercise the launcher or repo command without hand-editing PATH or adding tool-location flags. For bench lookups, use offline tests or an authorized dry-run.
- Check `python tools/validate.py --affected origin/main` when inputs or job wiring change. Follow the repo's local check rules with the closest `--only` and `affected` before pushing. Record locally verified platforms and entry points in the PR, along with the checks assigned to CI.
