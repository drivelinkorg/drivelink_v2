# Simulation — Decisions

Decisions taken with the user, in the order taken. Append only: a change adds a
row and marks the old one "superseded by D-n".

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-28 | Success | **The main measure is the share of firmware PRs that merge without a bench run.** PRs waited 2 to 40 h for a bench part of 10 to 60 min (estimate), so saving test minutes alone changes little. Bench hours, the wait and the user's time at the bench are secondary numbers. Open deferred checks, escaped defects and CI time are guards. Chosen over bench hours, the number of replaced cases and the share of defects caught in software. |
| D-2 | 2026-12-28 | Boundaries | **`hw_tests` goes on unchanged beside this initiative.** The audit reuses its inventory and measurements and proposes to keep, shrink or drop each phase that is still planned, `hil_automation` D included. The user decides. Accepted risk: a phase may be built before the audit has judged it. Chosen over holding the fixture phases, pausing `hw_tests` after T6 and keeping the two apart. |
| D-3 | 2026-12-28 | PR gate | **The rule that a firmware PR runs its bench checks may change for named areas,** each backed by the evidence of D-5 and decided by the user. Boot, update and safety code keep today's rule. An occasional full bench run on `main`, started by the user, is the safety net for areas that no longer need a run for each PR. Chosen over batching all bench work and over keeping the rule everywhere. |
| D-4 | 2026-12-28 | Firmware edits | **Production firmware may get edits that keep its behavior, with the bench check deferred,** for example a seam to swap a driver. The check goes to `plans/hardware-checks` and closes with the full bench run of D-3, so no extra bench visit arises. Boot, update and safety code isn't edited in this initiative. Chosen over allowing only identical machine code and over no production edits. |
| D-5 | 2026-12-28 | Evidence | **A hardware case is replaced or reduced only with two proofs:** the software test fails when the fault that the case guards against is injected, and it would have caught the past defects that the case found, or the reason why none apply is written down. Chosen over the fault proof alone, a side-by-side period on the bench and a written argument. |
| D-6 | 2026-12-28 | Users | The simulation serves CI and automated tests, AI coding agents and the user developing on the PC. A documented simulator for DriveLink's end users is out of scope. |
| D-7 | 2026-12-28 | Trials | The audit may try external tools in time-boxed experiments, such as booting a real image in an emulator. The code is thrown away. Commands and results go into the report. Chosen over documentation only and over keeping the code on a branch. |
| D-8 | 2026-12-28 | Trials | Trials run in containers or WSL only, with binaries from the projects' official release pages. Nothing is installed in Windows. Windows support is judged from documentation. |
| D-9 | 2026-12-28 | Tools | Only free, open source tools that run on the PC and in our CI images, without accounts. Cloud simulators such as Wokwi CI are excluded. |
| D-10 | 2026-12-28 | CI | More simulation may add up to 5 min to a PR's median CI time (about 10 min now). Longer or statistical runs go to a nightly job without hardware. |
| D-11 | 2026-12-28 | Focus | The audit covers everything and digs deepest into the bare-board runs of PRs and the wired main and aux pairs, which cost the user the most. |
| D-12 | 2026-12-28 | Extensibility | Tools and architecture are judged against more STM32 parts, more ESP32 parts, and the RP2350 or other families, as main or aux. No specific part is planned. |
| D-13 | 2026-12-28 | Audit | **The audit has three parts that can run at the same time, then a synthesis:** hardware tests and baselines, simulation architecture and parity, external tools and trials. Each is a PR with documents only. Chosen over two phases and over one. |
| D-14 | 2026-12-28 | Audit | The report is short and links one evidence document for each part. The documents of `hw_tests` are cited, not repeated. |
| D-15 | 2026-12-28 | PR gate | **What D-3 protects is the PR that changes boot, update or safety code:** it keeps its bench run. In other areas, boot, update and safety cases may leave the bench part of a PR once software tests meet the evidence of D-5. They stay in the full bench run on `main`. Clarifies D-3. Chosen over keeping these cases in every PR that selects them today, which would leave most firmware PRs with a bench run, and over deciding in SIM1d. From the review of the plans PR. |
| D-16 | 2026-12-28 | Measures | **The baseline of the main measure covers the PRs merged from 2026-12-14 to 2026-12-28.** Counted are PRs with a code change in main or aux firmware, without comment-only changes and sync or promote PRs. PR descriptions are the record since that day. The history of defects covers the whole hardware log. Chosen over a start on 2026-12-08 (the first runner) and on 2026-11-14. |
| D-17 | 2026-12-28 | Measures | **A PR is judged by its record:** bench ran, deferred or skipped, stated as not needed, nothing recorded. Only "not needed" counts as a PR without a bench run. What `hil.py affected` would select today stands beside it. Chosen over judging by the selection rule alone. |
| D-18 | 2026-12-28 | PR gate | **Boot, update and safety code is listed by file.** The core files that boot, arm, disarm, monitor or force outputs count, and the rest of core doesn't. Loader, `fw_update`, OTA, flash and watchdog code count in full. SIM1d confirms the list. Applies D-3 and D-15. Chosen over all of `core` and `core_os`. |
| D-19 | 2026-12-28 | PR gate | **Of the output path, only the shared cutoff logic is safety code:** the aux watchdog and the files that decide on a cutoff or a park. The PWM and timer drivers are an area of their own, judged by whether software can prove what the pin does. Chosen over the whole path down to the pin and over ending at the core. |
| D-20 | 2026-12-28 | Trials | **The trials may also use ArduPilot's patched build of Renode,** besides the official release. An exception to D-8, since the build comes from ArduPilot's server. It runs in a container without network, with its checksum recorded. Chosen over the official release alone. |
| D-21 | 2026-12-28 | Trials | **SIM1c tries the S3 in Espressif's QEMU, and the H723, the F411 and the wired pair of both in Renode,** each with two or three driver faults in a local build that show what emulation notices. Chosen over the two main boards alone, over the H723 alone, and over trials that only boot. |
| D-22 | 2026-12-28 | Audit | **"Adopt" needs a trial:** a gain shown on real DriveLink images, and licence, upkeep and CI time within D-9 and D-10. "Consider" is promising but unproven or costly, "reject" has no gain or breaks a rule. Chosen over verdicts from documentation alone. |
| D-23 | 2026-12-28 | Trials | **SIM1c also tries LabWired** with the S3, H723 and F411 images, by the rules of D-7 and D-8. It turned up in the PR review and lists every controller of ours. Extends D-21. Chosen over a verdict from its documentation and over a phase of its own. |

## What these replace

Nothing yet. D-3 allows a later change to the bench rule in the root `CLAUDE.md` ("Hardware
checks") and in `docs/development.md` ("Checks before a PR"). The text stays as it is until a
phase changes it for a named area with the user's yes.

D-3 fits hw_tests/D-4 and hw_tests/D-5: the full bench run is neither a release gate nor
scheduled.
