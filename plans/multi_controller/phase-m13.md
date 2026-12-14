# M13 — GUI pin pickers and auto-assign

Next: done. The draft PR carries M13 for review.

Difficulty 7, importance 5. Estimate 2,500–3,700 changed lines including tests
and docs. M12c merged in [PR #251](https://github.com/drivelinkorg/drivelink_v2/pull/251).

## Agreed behavior

- Add capability-filtered pin and unit pickers with board-specific names.
- Auto-assign only the marked fields on the selected instance. Reserve fixed
  claims in the pending layout. Let independent assignments proceed when
  another part of the layout is unfinished.
- Use per-node aux board declarations, warn that they are unverified, and
  block known mismatches. Live aux identity verification is deferred.
- Show proposed values and warnings before staging. Invalidate stale proposals.
  Stage in a single pending write under existing disarm and lease checks. Save
  and reboot remain explicit.

## Checklist

- [x] Extend the shared SDK for one instance. Test fixed claims, incomplete
  independent instances, shared-bus dependencies and the strict CLI path.
- [x] Add pickers, aux declarations and a proposal review to Layout. Test
  board labels, compatibility, warnings, fixed choices and solver failures.
- [x] Stage accepted proposals and read back the pending layout. Test cancel,
  stale proposals, lease/armed guards and uncertain writes.
- [x] Verify catalogue lookup in development and packaged builds. Update the
  READMEs, capture focused GUI screenshots, run checks and record the handoff.

## Gate

Run `host-win`, focused virtual device screenshots, catalogue package smoke
tests, `guide` if guide content changes, and `quick` before pushing. Affected
CI is the PR gate. The connected workflow uses virtual devices.

## Local evidence

- Windows `quick` passed all five checks at `1b6db619`. The generator check
  passed with inherited Git command configuration isolated for its tests.
- The Windows installer built and its staged executables passed the package
  smoke checks. The focused Auto-assign scenario rendered both themes at both
  sizes from the development build and from the staged package.
- The connected tests used vdev. Affected amd64 CI covers Linux builds and
  distribution checks as well as the PR's Windows jobs.

## Review fixes

- An unfinished peer's fixed pin or unit keeps its resources. The solver
  reserves an unwritten placeholder for the missing pin, unit or LEDC timer,
  so a unit chosen first is no longer reused. A pin without its unit no longer
  blocks unrelated instances.
- An aux node's own pin picker reserves moved UART link pins. A declaration
  ends when its node is rewired to a bus that does not accept the board.
- Tests cover these cases and a successful stage, one SET after a lost reply
  (vdev now counts SETs) and a reboot between review and staging. An ARM
  between review and staging can only come from another client, because the
  GUI disables ARM while a reboot is pending. The SDK's fresh status check
  covers it, without a dedicated test.
