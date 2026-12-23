# Engineering Handbook — Phase E7e plan

Write the handbook's Configuration section: what can be set, at which stage,
who checks it, and where the host programs keep theirs. Design §5
(Configuration row), §6 and §15; the shared rules are in
[Running E7a to E8 together](roadmap.md#running-e7a-to-e8-together)
(D-59, D-60).

A guide phase, run in a cloud session. No bench. Base `handbook-e7`; one PR.
The orchestrating session holds the phase's decisions, so the choices below
were taken without a round of questions.

## Pages

All in `guide/src/content/docs/handbook/configuration/`.

| Page | Kind | Covers |
|---|---|---|
| `model` | overview | Build, boot and runtime settings: where each is declared, stored and changed; the three owners (device, host program, build); how to choose the place of a new setting |
| `settings` | exists | Checked against the code; corrected where it differs |
| `validation` | subsystem | The rules a value, a layout and the device settings must meet, in which order, and who checks them: the generator, the host's planner, the device at edit time and at boot |
| `link-trial` | subsystem | The confirmed link and the trial: from SET to confirm or return, fallbacks, the recovery key, what the hosts do |
| `platform-availability` | subsystem | Why a module type, a setting or a value is missing on a platform: module list, board file, image, detected memory, limits |
| `host-settings` | reference | What host programs store and where; precedence; the agent's configuration; the desktop app; environment variables |
| `command-line-options` | reference | The options of the CLI, the desktop app and the virtual device |
| `ros-settings` | reference | Launch arguments, hardware and joint parameters, the diagnostics node, the controllers file |

Persistence and generations stay on the Firmware section's
`saved-configuration`; staging stays on `configuration-changes`; the RAM
estimate on `memory`. This section links to them.

## The host settings inventory

The code that reads a setting is the only complete source, so the inventory
starts there, one search per way of reading:

| Program | Where a setting is read | Search |
|---|---|---|
| Agent | `host/agent/src/config.cpp`: the JSON keys of `parseConfig` and the flags of `parseCommandLine`; defaults in `config.hpp`; the installed file, unit and scripts in `deploy/` | every `key ==` and `name ==` |
| Desktop app | `QSettings` in `host/gui/`; `QCommandLineParser` in `app/main.cpp`; `qEnvironmentVariable`, `qgetenv` | every `value(`, `setValue(` and `addOption(` |
| CLI | the option loop and the commands' own `--` options in `host/cli/src/`; `getenv` | every `"--` |
| Virtual device | the option loop and environment in `host/vdev/src/main.cpp` | every `"--`, `getenv` |
| ROS | `DeclareLaunchArgument`, `declare_parameter`, `parseConnection` and `checkParams` in `drivelink_hardware`, the xacro parameters, `controllers.yaml` | every declaration |
| Libraries | `getenv` in `host/libdrivelink`, `host/config_yaml` | expected: none |

Each hit gets its name, default, range, meaning and where it is stored. The
result is compared with each program's `--help` text and README; a
difference is reported in the PR. Left out: options and variables that exist
only for the repository's own tests and screenshots (named as a group, not
listed), and tools outside `host/`.

## Decisions

- **Three host pages instead of one.** One page would exceed the 1500-word
  guide of the rules file. `host-settings` keeps the fixed path, explains
  storage and precedence, and links to the other two.
- **Host tables are typed**, with the parsing files in `sources:`, since no
  definition file holds these settings. Device and build settings come only
  from `<SettingsTable>`.
- **CLI commands are not settings.** The page lists the options that every
  command shares and the options of single commands; what the commands do is
  the Host software section's.
- **The virtual device's options are included**, since it is a program in
  `host/` that a reader configures the same way.
- **`link-trial` is a subsystem page**, not an explanation: it has settings,
  failures and platform differences of its own.
- **Refusal codes** are named only where the reader meets them. The full
  list stays with the generated protocol reference.
- **Safety.** The section says that a pending reboot or a link trial blocks
  arming, and leaves arming itself to E7f. No page tells the reader to move
  a motor.
- **Links to pages of other phases** that aren't on the branch are left as
  plain words and listed in the PR.

## Steps

1. Plan, roadmap link, draft PR.
2. `model`, `validation`.
3. `link-trial`, `platform-availability`; `settings` checked.
4. Host inventory; `host-settings`, `command-line-options`, `ros-settings`.
5. Glossary terms (Configuration heading), sidebar group, page count in
   `guide/tests/test_build.py`; every diagram viewed in light and dark.
6. `validate.py affected --base origin/handbook-e7`; PR description.

## Gate

The `guide` check. No `ci:full`, no bench. This container can't download
the browser the guide pins, so the local check uses the preinstalled one;
CI checks with the pinned revision.

## Exit criteria

- The seven new pages follow their templates, with valid `kind:` and
  `sources:`, and `settings` agrees with the code.
- Every setting the inventory finds is on a page or in a named exclusion.
- The guide check passes.
- The PR lists the cross-links to add and any agent doc that disagrees with
  the code.

## Size

About 1200–2000 lines, no split. D 5, I 6.
