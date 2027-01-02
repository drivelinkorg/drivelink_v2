# DU3 — Signed index and Main channel

The plan for phase DU3 of [Distribution](roadmap.md#du3--signed-index-and-main-channel), agreed on 2027-01-02. Progress, results
and the handoff are in the PR description. It implements design §5 and §6, with D-6, D-8, D-11, D-12, D-20, D-28, D-35, D-37 and
D-43 to D-45.

**Goal:** a green commit of `main` becomes an installable, signed version once a day, a release is published in one step, and nothing
that is published can be lost because another writer was busy.

**Not in scope:** reading an index in C++ (DU4a), switching a PC to Main (DU10b), pages of the guide, STM32 and S3 aux firmware in a
public channel (D-3, D-37).

**Size:** about 2700 lines. Difficulty 7, importance 9.

## Steps

1. **Index writer** in `tools/`. Adds a version from a folder of packages and their records, withdraws one, keeps the newest 14 of
   Main, raises the sequence, and signs with OpenSSL. What it writes is read back with `channel_index.py`.
   *Tests:* the signature equals the one of `tools/ed25519.py`; add, withdraw and keep; packages that aren't public stay out.
2. **Key script.** The user runs it once. Makes the current and the spare index key of both channels and the apt key for Main, puts the
   secrets into their GitHub environments, writes encrypted backups and the public keys. The Release index key goes into the
   environment `apt-repo` (`v*` tags), the two Main keys into a new one that only `main` can use. The spares go only into the backup.
   *Tests:* a run with a fake `gh` and throwaway keys.
3. **apt for Main.** The suites `noble-main` and `resolute-main` with the same packages as a release (D-45), their own pool folder
   and key. `apt_repo.py verify` checks a tree with both channels.
   *Tests:* real apt against such a tree.
4. **`pages.yml`,** the reusable workflow for the three writers. One job in one concurrency group with `queue: max`: read `gh-pages`, replace
   the caller's part (docs, release or Main), check, push, deploy. `docs.yml` pushes its part too, because a Main publish would
   otherwise put the guide of the last release back. An index with a sequence that isn't higher is refused.
   *Tests:* each part is replaced and the others stay the same to the byte.
5. **`main-channel.yml`,** daily and by hand, as design §6 says. A run that was cut can be started again, and old pre-releases are deleted
   only after the new index is live.
   *Tests:* a fake GitHub: nothing new, a cut publish, clean-up.
6. **Release.** Everything, the docs zip included, goes into a draft that is published last. Then the index and apt are signed and Pages is
   written. `release.py notes` drafts the text for users (D-43).
   *Tests:* no text or an unedited one is refused; the notes start at the last release.
7. **Withdrawal** by hand, for Main from `main` and for Release from a `v*` tag, because only these can read the keys. apt goes back (D-44).
   *Tests:* both channels; no older version left.
8. **Docs and READMEs.**

## Gate

- `ci:full`.
- **Main dry-run,** a job of `main-channel.yml` on each PR that touches it: the packages of the newest green run of `main`, throwaway
  keys, and nothing published. It shows the index, the files of the pre-release, the apt tree, and that the other parts of Pages survive.
- **Release dry-run:** one CI run of this PR with a temporary commit that forces a plain release version, removed before the review.
- The user runs the key script before the merge, because the public keys are part of the PR. After the merge the user starts the first
  publish by hand, and its result is added to the PR.

## Bench

None: no file of a firmware changes.

## Exit criteria

- The dry-runs pass, and the checker accepts both indexes.
- A second run for a published commit does nothing. A run that was cut at any step can be repeated.
- No job outside `v*` tags can read a Release key, and none outside `main` a Main key.
