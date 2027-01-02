# Release texts

One file for each release, `<version>.md`: what changed, for users (distribution/D-20, distribution/D-43). The GitHub release
shows it above GitHub's list of PRs, and the app shows it in its list of versions, as plain Markdown.

1. `python tools/release.py notes <version>` drafts it from the PRs merged since the last release.
2. Write for users what changed for them, and what they have to do. Leave out what they can't notice. Delete the first line,
   which marks the draft.
3. Commit it, or leave it for `python tools/release.py <version>`, which commits it with the version. Without an
   edited text neither that command nor the job `release` on the tag goes on.

The text is part of the signed index, so a correction after the release reaches only the GitHub page, edited by hand there. The tests are in
`tools/tests/test_release.py`.
