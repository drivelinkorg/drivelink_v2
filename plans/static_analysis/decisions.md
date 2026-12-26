# Static analysis — Decisions

Every decision taken with the user, in order. A change adds a row and marks
the old one "superseded by D-n". D-1 to D-18 were taken with the user in the audit
interview and the planning round on 2026-12-25; D-19 to D-25 were proposed in the
plan; D-26 and D-27 were taken with the user after the plan's review, D-28 to D-31 while
planning Q1, D-32 to D-35 while planning Q2a, D-36 to D-39 while planning Q4, D-40 after
Q4's review, D-41 to D-44 while planning Q3, D-45 to D-47 while planning Q2b, and D-48 after
Q2b's review. The evidence is in [design.md](design.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-25 | Scope | Stack-frame limit, shared warnings, `[[nodiscard]]`, sanitizers, layer rules, a small clang-tidy profile, lint of Python, shell and workflows, CodeQL, qmllint for the GUI's style module, and a size and stack trend. Not in scope: qmllint for the whole app (about 2,600 findings), compile-time real-time checks with Clang's function effects, and the tools rejected in design §9. |
| D-2 | 2026-12-25 | Existing findings | Fix every existing finding before a check blocks. Chosen over a baseline of old findings and over checks that only report. |
| D-3 | 2026-12-25 | False positives | An inline suppression that names one rule and gives a reason. Nothing is suppressed by folder, file or a bare marker. |
| D-4 | 2026-12-25 | Large functions | They are split before the complexity limit blocks. Chosen over a ceiling at each function's present score. |
| D-5 | 2026-12-25 | Complexity limit | Cognitive complexity of at most 75 per function. Chosen over 50, which doubles the rewriting of working code, and 100. |
| D-6 | 2026-12-25 | Blocking | Every check that runs on a pull request blocks its merge. The nightly sanitizers (D-7), the weekly CodeQL run on C++ and the size and stack trend report. |
| D-7 | 2026-12-25 | Sanitizers | Nightly only. Chosen over running them on ready PRs, which would lengthen CI. |
| D-8 | 2026-12-25 | Stack frames | At most 1,024 bytes per function on every microcontroller build. Chosen over 512 bytes and over a limit per target. |
| D-9 | 2026-12-25 | Layers | Seven layers (design §5): contracts and pure code; `rtos_util` and `core_os`; services; `core`; modules; platforms; the aux runtime and all targets. A component includes only lower layers. Chosen over merging `rtos_util` into `core_os` and over three coarse layers. |
| D-10 | 2026-12-25 | Layers | The check covers the main and the aux firmware. |
| D-11 | 2026-12-25 | Layers | Every firmware component is assigned to a layer by name. An unassigned one fails the check; it is never skipped. |
| D-12 | 2026-12-25 | Layers | A same-layer dependency needs an exception that is directional, narrow and documented. |
| D-13 | 2026-12-25 | Layers | Circular dependencies are refused, also where exceptions exist. The present cycles are removed first. |
| D-14 | 2026-12-25 | Layers | A platform implementation never depends on another one. This holds for future platforms without a change to the rule. |
| D-15 | 2026-12-25 | Layers | The layer check runs in CI on pull requests. |
| D-16 | 2026-12-25 | Test code | Tests get the shared compiler warnings. clang-tidy and the complexity limit cover product code only. |
| D-17 | 2026-12-25 | Duplication alerts | The jscpd results are no longer uploaded to GitHub code scanning. The gate and the nightly tracking issue report the same copies. |
| D-18 | 2026-12-25 | Order and bench | The checks come first and the function splits last. Bench testing is the final phase, in place of a bare-board run in each phase that changes device behaviour. Exception: a change to boot, update or safety code gets its bench run in its own phase. |
| D-19 | 2026-12-25 | Name | Folder `plans/static_analysis/`, phase prefix `Q`, branches `static_analysis-phase-<id>`. |
| D-20 | 2026-12-25 | One system | Each check is an entry in `tools/validation/`, so selection by changed files, local runs, reports and the `CI passed` job stay as they are. No second gate and no hosted dashboard. |
| D-21 | 2026-12-25 | Local runs | `quick` gains the checks that compile nothing and take seconds: `layers` and `lint`. clang-tidy, sanitizers and CodeQL stay in CI. |
| D-22 | 2026-12-25 | One rule, one tool | Where two tools find the same thing, one owns it (design §2). |
| D-23 | 2026-12-25 | Wait for duplication phases | The splits wait for no phase of code_duplication: its remaining phases (X5, X8, X9a, X9b) don't touch the files that hold the 19 functions. The user's order was to wait where files overlap. |
| D-24 | 2026-12-25 | cppcheck | One run while planning Q5a, to fix its real findings. Not a check: in 146 files it had 31 findings, of which one was real. |
| D-25 | 2026-12-25 | HIL fixture | `fixture/` gets the shared warnings and the frame limit. It isn't in the layer table, because it shares no component with the firmware. |
| D-26 | 2026-12-25 | Layers | A new small component, `os_base`, holds the clock, mutex, event and `TaskTimer`, in layer 2 between `rtos_util` and `core_os`. Include paths stay. Chosen over moving them into `rtos_util`. The aux S3 image needs the clock and can't link `core_os`. |
| D-27 | 2026-12-25 | Bench rule | The root `CLAUDE.md` lets an initiative's `workflow.md` postpone bare-board checks where a recorded user decision says so, never for boot, update or safety changes. Without it, the root rule would override D-18. |
| D-28 | 2026-12-25 | Python lint | ruff blocks on `F`, `E9`, `B` and `RUF100`. `RUF100` finds `noqa` markers that suppress nothing: 105 today, which would come back without it. `B905` stays: each `zip()` says whether its lengths must match. Chosen over the three groups of design §7 alone and over leaving `B905` out. |
| D-29 | 2026-12-25 | Workflow lint | zizmor runs with its regular rules and offline, so a result depends on the commit alone and needs no token. Its `self-repository` rule is off: it asks for `uses: $/...`, which actionlint 1.7.12 refuses. It comes back when actionlint accepts the syntax. Chosen over a minimum severity and over the online rules. |
| D-30 | 2026-12-25 | Lint tools | The four tools come from pip, with their pins in `tools/requirements-lint.txt`, on Windows, in cloud sessions and in CI, and through pipx on a Linux PC. The CI job runs on a plain runner, as `dup` does. No CI image holds them, as the roadmap had planned. |
| D-31 | 2026-12-25 | Suppressions | The rule of D-3 is checked by `tools/lint.py` for the markers of every tool in all first-party source files, before the tools of later phases exist. |
| D-32 | 2026-12-25 | Dropped results | `[[nodiscard]]` goes on the firmware's result types and on every function that returns `core_os::Err` or `esp_err_t`. `Err` is an `int32_t`, so a mark on a type can't cover it: 144 functions, with four dropped results today. Chosen over the types alone and over making `Err` a type of its own. |
| D-33 | 2026-12-25 | Dropped results | What a host `Client` call returns isn't marked: `Client` throws when the device refuses, so about 110 `(void)` casts would say nothing. Host results that report a failure by value are marked. |
| D-34 | 2026-12-25 | Proof of unchanged firmware | A fix that must not change behaviour is checked by comparing the machine code per function before and after, with `tools/compare_code.py`. A difference in boot, update or safety code gets its bench run in the phase; any other gets a checklist row for Q8. Chosen over an extra bench run in every case and over comparing image sizes only. |
| D-35 | 2026-12-25 | Compiler policy | The flags are applied per target by one CMake function, never to a whole ESP-IDF project, whose own components don't pass them. A test fails for a target without it, for a warning flag elsewhere and for an unmarked `Err` function. |
| D-36 | 2026-12-25 | Layers | `os_base` also holds `core_os/types.hpp`, the state of the mutex and event in a header of its own (`core_os/detail/sync_types.hpp`), and the real-time guard (`core_os/realtime.hpp`). Without them `os_base` would depend on `core_os`. Include paths stay. |
| D-37 | 2026-12-25 | Layers | A component's backend in a platform folder ranks as layer 6 but counts with its component when the check looks for cycles. Ranked with its component it couldn't use the platform's drivers; counted alone it would hide the cycles that ran through backends. |
| D-38 | 2026-12-25 | Banned calls | `pdMS_TO_TICKS` is banned in all firmware, not only for small or configurable delays. A text search can't decide those, and `msToTicksCeil` gives the same value for a multiple of 10 ms. Chosen over allowing literals of whole ticks. |
| D-39 | 2026-12-25 | Bench | Q4 gets a Part 2 on the bench PC: the S3's `bare-bench` suite with OTA, the H723's `bare` suite with the bus bench, and the F411 on USB alone. It moves safety and update code (D-18) and the timing code under every loop. The wired aux, generic-image and fixture runs stay in Q8. Chosen over the safety and update cases alone and over adding the wired aux runs. |
| D-40 | 2026-12-26 | Layers | A backend in a platform folder may not use a component above its own component's layer, so `core_os`'s backends can't use `pin_drive` or `bus_master`. Extends D-37, under which only a cycle would show such a dependency. A dependency on its own platform's folders keeps D-37's rule. |
| D-41 | 2026-12-26 | Sanitizers | Address and undefined behaviour share one build; thread has its own, since it can't be combined with address. The address build runs every native, aux, host and agent test, the integration tests and HIL on vdev included, so that vdev, the CLI and the agent are checked too. Chosen over two builds, which double the time, and over unit tests only. |
| D-42 | 2026-12-26 | Sanitizers | Warnings aren't errors in a sanitizer build. Its instrumentation gives false ones, two of them in GCC's own headers, and every pull request compiles the same files with the full policy (D-35). Chosen over exceptions for single warnings. |
| D-43 | 2026-12-26 | Sanitizers | The runs are checks of `tools/validation/` marked nightly: only `--only` and the nightly workflow run them, never `quick`, `affected`, `full` or a job of `ci.yml`. Chosen over commands in the workflow file alone, which departs from D-20 and leaves no local command. |
| D-44 | 2026-12-26 | Sanitizers | A pull request that changes the sanitizer workflow, its tool or its CMake files runs the workflow and posts nothing, as `dup.yml` does. Others never run it, so D-7 holds. Chosen over a first run after the merge. |
| D-45 | 2026-12-26 | Aux link decoders | `decodeState` and `decodeReply` decode into the caller's state, which is unspecified after a refused frame. The versions that decode into a copy on the stack are removed: only tests called them. Chosen over a scratch parameter. |
| D-46 | 2026-12-26 | F411 bootloader | The objects of its `main` become static and its main stack shrinks from 24 KB to 8 KB. Chosen over keeping 24 KB, which costs 17 KB of SRAM, and over a limit of its own, which D-8 rules out. |
| D-47 | 2026-12-26 | Stack frames | The shared CMake function sets the limit on every build that isn't for a desktop operating system, so a new microcontroller has it without a step of its own. |
| D-48 | 2026-12-26 | Diag task stack | The diag reporter's task stack shrinks from 4,096 to 2,288 bytes on the S3 and the H723: the 1,808 bytes its object gained in Q2b, so the RAM estimate stays the same. Chosen by the user over a stricter estimate. The marks measured on both boards in Q2b's Part 2 confirm the size, or it changes there. |
