# Engineering Handbook — Phase E9 plan

Close the initiative: correct the handbook pages that later PRs made wrong,
bring the Guide up to date, link the two, audit the handbook against design
§5 and §6, review accessibility, check the offline zip and move the marker
(D-64, D-65).

A guide phase. No bench. Base `main`; one PR. It describes `main` at
`5c5c97f9`.

## Steps

1. **Handbook corrections.** DISARM now cancels an ARM that is still queued:
   `safety/safety-model`, `safety/troubleshooting`, `safety/state-machines`,
   `host/lost-answers`, `communication/core-operations`. The agent and library
   fixes of #360, #376 and #384: `host/agent-and-leases`, `host/libdrivelink`,
   `host/lost-answers`, `communication/agent-protocol`,
   `communication/ota-protocol`, `communication/aux-updates`,
   `configuration/host-settings`, `configuration/validation`.
2. **Guide: IMU.** `imu.i2c` and its `model` in place of `imu.bno055`; the
   MPU6050 with an `<Incomplete>` box; `imu_orientation` in the ROS pages.
   `concepts/imu`, `pc/imu`, `pc/wire`, `concepts/glossary`,
   `concepts/protocol`, `reference/modules`, `reference/h723`,
   `reference/vdev`, `reference/ros`, `ros/example`, `ros/robot`.
3. **Guide: aux controllers.** The STM32F411 aux, link version 4, the bootloader
   hold and firmware updates from the CLI and the app's Aux page, with an
   `<Incomplete>` box. `concepts/aux-controller`, `reference/gui`,
   `reference/cli`, `reference/diagnostics`, `reference/boards`,
   `troubleshooting`, `guide/screenshots.json`.
4. **Guide: the rest.** Agent changes in `reference/agent`, the CLI's `diag`
   list, and the diagrams that name `imu.bno055` or core v14.
5. **Cross-links.** Each Guide concept page links to the handbook page that
   explains the internals; reference pages where one exists; handbook pages link
   to the Guide's page for the task.
6. **Audit.** Each row of design §5 has its pages; templates, `kind:` and
   `sources:` (design §6); bare decision IDs in the guide's content and
   components.
7. **Accessibility and offline zip.** One axe-core scan of every built page in
   light and dark, and a keyboard check of the sidebar, filters and figures
   (D-65). `guide.py zip`, unzipped outside the repository, served with
   `python -m http.server` and checked.
8. **Close.** The marker moves to `5c5c97f9`; the completion criteria of design
   §13 are recorded in the PR.

Tests: the `guide` check after each step.

Left out: the open PRs (#355, #385, #386), and merged PRs with no effect on a
user (duplication, CI, tests), which the PR lists.

## Gate

Nothing beyond the affected checks. No `ci:full`, no bench.

## Exit criteria

- No page states the behaviour that #360, #376, #378 or #384 replaced.
- No Guide page or diagram names `imu.bno055` as a current type or core v14.
- Every Guide concept page links to the handbook.
- The audit and the axe scan leave no open finding, or the PR names it.
- The zip serves locally. Its upload to a release runs only at a `v*` tag, so
  the first tag checks that part.

## Size

About 1300 to 2200 lines, no split. D 5, I 7.
