# HIL automation — Decisions

Decisions taken with the user, moved here from status.md on 2026-12-14
unchanged. New decisions are added here in the phase PR that takes them.

Decided with the user on 2026-12-07 during the brainstorm.

- **Where runs execute.** A local runner (`tools/hil.py`) on the bench PC,
  plus a self-hosted GitHub runner. The self-hosted runner runs nightly
  and on maintainer-dispatched refs, never on `pull_request`.
- **Fixture.** RP2350 (Pico 2 class), with RP2040 as the fallback.
- **Pin safety.** Standing approval for pins the inventory declares,
  under design §9's conditions. Powered tests still ask per run. The
  wording goes into `CLAUDE.md` and `docs/bench.md` in A3. Until then the
  present rule holds.
- **Loopback.** No DriveLink self-loops. The DriveLink↔fixture harness is
  the loopback. The fixture keeps a self-qualification loop, and the S3↔S3
  aux harness stays (design §11).
- **Branching.** `hil_automation` comes from `aux_controller`. Each phase
  is a PR into it. Superseded on 2026-12-10: the remaining phases branch
  from `main` and open their PRs into `main`.

Decided with the user on 2026-12-10.

- **Fixture for all HIL work.** The RP2350 is the only HIL fixture. It
  replaces the STM32H723 that aux Phase 12 named (roadmap, Phase E; design
  §12.5), so the H723 is free for other work. The planning documents live in `plans/hil_automation/`.

Decided with the user on 2026-12-26.

- **Open checks are files.** `plans/hardware-checklist.md` is replaced by one
  Markdown file per open check in `plans/hardware-checks/`, with its boards,
  equipment and later phase as front matter. The file is deleted when the check
  passes; results go only in the hardware log and the PR. This supersedes the
  single Markdown checklist with an `Automated by:` line per entry (design §7.2).
- **The boards report their own state.** `hil.py status --all` replaces the
  written board state. What a board can't report is a `note` in the local
  inventory, outside the repository.

Decided with the user on 2026-12-27.

- **Phase E and the scheduled bench go to the hardware tests initiative.** Phase E moves there
  in full (hw_tests/D-15). There are no scheduled or dispatched runs any more
  (hw_tests/D-5, hw_tests/D-43). This supersedes "Where runs execute" as far as the self-hosted runner
  goes. Phase D stays here (hw_tests/D-20).

Decided with the user on 2026-12-28.

- **Phase D keeps only its UART endpoint (D3).** The plant emulator (D1) and the BNO055 target (D2)
  are dropped: motor and sensor models grow in the simulation (simulation/D-31). The fixture
  already measures PWM and generates encoder signals, and vdev runs the real IMU code on simulated
  sensors.
