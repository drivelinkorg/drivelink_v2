# Engineering Handbook — Phase E6c plan

Clean up the hand-written wire specs in `docs/protocol/` and the docs of
`protocol/` and `hwcaps/`. 12 files, about 28,700 words: `core.md`,
`aux-link.md`, `agent.md`, `definitions.md`, `imu.md`, `ota.md`,
`framing.md`, `time.md`, `diag.md`, `protocol/README.md`,
`protocol/CLAUDE.md` and `hwcaps/README.md`. Decisions D-17, D-18, D-47 to
D-51; design §9 and §10.

One session, no Part 2, no bench. Branch `handbook-phase-e6c` from
`handbook-e6`, and the PR targets `handbook-e6` (D-51). Nobody was asked
while planning: the orchestrating session set the rules below, and the
phase's own choices are recorded here and in the PR.

## Rules of the cleanup

- **Contracts.** Every field, offset, size, range, limit, error code, result,
  detail ID, ordering and timing rule stays. Where the wording carries the
  rule, the sentence stays. The change is structure: stable headings, tables,
  short bullets. No wire change.
- **One file per spec.** No spec is split.
- **History out (D-18).** Phase IDs, "since vN", version history tables,
  "removed" and "replaced" narrative and plans of later phases go. A rule that
  history left behind (a reserved number, a format an old record may have)
  stays as a rule. Decision IDs stay, qualified.
- **Headings.** Phase IDs leave the headings, and every link to them is fixed
  in the same commit. Headings without one keep their anchor.
- **Design citations.** "design §n" in `aux-link.md` becomes the stated rule,
  because `plans/aux_controller/` will be deleted.
- **Safety rules (D-47, D-50).** Reworded only with conditions, limits and
  ordering unchanged; the PR lists each one, old and new.
- **Facts.** A spec is corrected only where firmware and host agree with each
  other. If they disagree, the text stays and the PR reports it.
- **Generated text.** `registry.md`, `diag-codes.md` and `types/` change only
  through a generator. The generators' own text carries no phase history. The
  descriptions in `protocol/defs/` do in a few places, but they are part of the
  descriptor hash and partly served on the wire, so they stay and are reported.

## Steps

1. **`core.md`** with the links to its renamed headings.
2. **`aux-link.md`**.
3. **`agent.md`**.
4. **`definitions.md`**.
5. **`imu.md`**.
6. **`ota.md`**.
7. **`diag.md`, `framing.md`, `time.md`**.
8. **`protocol/` and `hwcaps/`** docs.
9. **Meaning check.** `python tools/agent_docs.py compare
   origin/handbook-e6 docs/protocol protocol hwcaps`, every loss explained in
   the PR, and every rewritten file read in full against its old text.

One commit per spec, so the PR can be reviewed file by file.

## Gate

`docs` and `gen`, then `python tools/validate.py affected --base
origin/handbook-e6`. No `ci:full`: no code changes.

## Exit criteria

- No phase ID or history narrative in the area's hand-written docs.
- No citation of the aux controller design.
- Every token `compare` reports as lost has an explanation in the PR.
- The generated files and the descriptor hash are unchanged.

**Size:** about 3000–4500 changed lines, kept in one PR. Ratings unchanged
(D 6, I 8).
