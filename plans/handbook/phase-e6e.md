# Engineering Handbook — Phase E6e plan

Clean up the workflow and development docs: `docs/bench.md`,
`docs/development.md`, `docs/setup.md`, `docs/pi-setup.md`,
`docs/architecture.md`, `docs/agent-workflow.md`, `docs/README.md`, the root
`README.md` and `CLAUDE.md`, the READMEs under `tools/`,
`packaging/apt/README.md` and DriveLink's own eight skills. About 42,000
words. Design §9 and §10; decisions D-17, D-18, D-46 to D-51.

One session, no Part 2, no bench. **Base:** `handbook-e6` (D-51), which
holds `aux_controller-phase-10a` (#338): `docs/bench.md` must still serve
its bench steps B0 to B5. E6b, E6c and E6d run beside this phase, so only
this phase's files change, apart from links to a renamed heading. The
orchestrating session agreed this scope before the start; the choices below
were taken in this session.

## Rules of the cleanup

- **Meaning (D-17, D-50).** Every contract, limit, error code, ordering rule
  and constraint stays. A reworded safety rule keeps its conditions, limits
  and ordering; the PR lists each one, old and new.
- **Workflow rules.** `CLAUDE.md`, `docs/agent-workflow.md` and the skills
  change in wording only: no rule, approval point, permission, limit, wait
  time, check or ordering. The PR lists each reworded rule, old and new.
- **History out (D-18).** No phase IDs as narrative, no "since", no plans of
  later phases. Decision IDs stay, qualified.
- **Headings.** A renamed heading that the hardware checklist links keeps
  its old anchor as an `<a id>` above it, so the checklist and the frozen
  records still land there.
- **Facts.** A statement that disagrees with the code is fixed and listed.
  Code that looks wrong is reported, not changed.
- **Not touched:** the five skills copied from jscpd, and generated files.

## What leaves `docs/bench.md`

A one-off section goes only when the hardware log and checklist keep its
evidence and pass criteria, and no current test, open checklist entry or
step of #338 uses it. By that test:

- **Kept, shortened:** the aux bench on the S3 main (HIL Phase E), the
  startup-test images and their blink codes (the open startup and loader
  hold checks), USB-loss DISARM (its rerun is open), the OTA power cuts,
  recovery while pending, the fixture recovery suite, the H723's aux harness
  with the S3 and the F411, the bootloader cases, `pair`, the UART host link.
- **Deleted:** the steps of finished bring-ups that a HIL case now runs or
  whose result is logged (the first M7a, M7b, M7c, M9a and M9b runs), old
  stack marks, and the wiring state of Harness v1 before its qualification.

## Steps

1. **Plan record.** This file, the roadmap link, the status row, a draft PR.
2. **`docs/bench.md`.** Current bench, rules and procedures; the repeated
   `aux_hil_bench.py` commands become one form and a table of cases.
3. **`docs/development.md`.** The validation notes and the CI section split
   into short bullets under subheadings; facts checked against
   `tools/validation/`, `ci.yml` and `docs.yml`.
4. **New READMEs** for `tools/gen/`, `tools/hwcaps/` and
   `tools/validation/`, from the code; index lines; their `pending` entries
   deleted.
5. **Other docs:** `docs/setup.md` (its marked blocks unchanged),
   `docs/architecture.md`, `docs/pi-setup.md`, the root `README.md`,
   `tools/dup`, `tools/genlib`, `tools/handbook` and `packaging/apt`.
6. **Rules and skills:** `CLAUDE.md`, `docs/agent-workflow.md`, eight skills.
7. **Meaning check:** `agent_docs.py compare`, each file read old against
   new, every loss explained in the PR; the decision index regenerated.

## Gate

`python tools/agent_docs.py check`, `tools/tests/test_agent_files.py`,
`tools/tests/test_dev.py` and `test_setup_steps.py` (they read these docs),
and `python tools/validate.py affected --base origin/handbook-e6`. No
`ci:full`, no bench.

## Exit criteria

- No E6e entry in `pending`; the `docs` check passes.
- No phase ID as narrative in the area's docs.
- Every token `compare` reports as lost has an explanation in the PR.
- Every reworded safety or workflow rule is in the PR, old and new.

**Size:** about 3000–4500 changed lines, one PR (agreed before the start).
Ratings unchanged (D 5, I 7).
