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
