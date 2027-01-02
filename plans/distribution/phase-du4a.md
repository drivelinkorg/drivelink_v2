# DU4a — Find, download, check

The plan for phase DU4a of [Distribution](roadmap.md#du4a--find-download-check), agreed on 2027-01-02. Progress,
results and the handoff are in the PR description. It implements the first part of design §7, and §8, with D-11, D-15, D-22,
D-23, D-27, D-35, D-39 and D-47 to D-51.

**Goal:** a library that finds the versions of a channel, downloads them, checks them and says whether they fit a device,
with the same answers on Windows and Ubuntu. DU4b, DU9a and DU10a build on it.

**Not in scope:** plans, methods, backup and CLI commands (DU4b); speaking older core versions (DU5); keys and a real index (DU3).
No shipped program links the library yet (D-50).

**Size:** about 3500 lines without the vendored sources. Difficulty 7, importance 10.

## Steps

1. **Dependencies and component.** Monocypher 4.0.3 and miniz 3.1.2 in `vendor/` (D-47), libcurl's development package in
   `tools/setup_linux.sh`, `host/update/` with its README in the superbuild.
   *Tests:* the vectors of RFC 8032.
2. **Record and index.** The JSON schemas and `keys.json` are built in, and a small checker takes the same part of JSON Schema as
   `tools/json_schema.py`. The order of checks is the one of the
   [README](../../packaging/channels/README.md#what-a-reader-does), the spare key included. File names and addresses get a
   maximum length in both schemas.
   *Tests:* every case of `vectors.json`, and records that are wrong in each way the README names.
3. **HTTP.** WinHTTP on Windows, libcurl on Ubuntu, behind one interface. HTTPS only, system proxy, resuming, a limit on the size, time
   limits, cancelling, and no header that identifies the user, device or version. Plain HTTP works only to the
   own PC, and only with an option that no shipped program sets.
   *Tests:* a local server that cuts, stalls, sends too much, ignores a range and redirects.
4. **Cache and stored index.** One folder per user, files named by SHA-256, checked before each use, oldest removed above 1 GiB, a file
   appears only when complete. The last good index, its sequence and the spare key that was seen lie in a folder of their own, so
   that clearing the cache doesn't weaken the protection against replay.
   *Tests:* wrong hash, changed file, old index, offline, full disk, two processes at once.
5. **Packages and local files.** Package zips from the cache or a local file, and bare `.bin` files through their descriptor (D-48). Limits
   on sizes and counts, no names outside the record.
   *Tests:* damaged and hostile zips, a package of each controller, bare images.
6. **Compatibility.** One pure function (design §8, D-49) with a verdict and its reasons.
   *Tests:* one table of cases for all controllers.
7. **Docs and CI.** READMEs, `docs/`, the inputs of the checks, and the notices' plan for DU4b.
   *Tests:* `quick`.

## Gate

`ci:full`: new dependencies on every architecture. Every row of design §15 for the record, download and compatibility passes on Windows and
Linux, from a local server.

## Bench

None: no firmware file changes.

## Exit criteria

- Every test vector of `packaging/channels/vectors` gives the same result as in `tools/channel_index.py`.
- A cut download resumes, and a file with a wrong size or hash never appears in the cache.
- The compatibility check covers each verdict of design §8 for all four controllers.
- The installer and the Debian packages are unchanged.
