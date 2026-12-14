# M13 — GUI pin pickers and auto-assign

Next: verify the Layout pickers, proposal review and pending staging.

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
- [ ] Add pickers, aux declarations and a proposal review to Layout. Test
  board labels, compatibility, warnings, fixed choices and solver failures.
- [ ] Stage accepted proposals and read back the pending layout. Test cancel,
  stale proposals, lease/armed guards and uncertain writes.
- [ ] Verify catalogue lookup in development and packaged builds. Update the
  READMEs, capture focused GUI screenshots, run checks and record the handoff.

## Gate

Run `host-win`, focused virtual device screenshots, catalogue package smoke
tests, `guide` if guide content changes, and `quick` before pushing. Affected
CI is the PR gate. The connected workflow uses virtual devices.
