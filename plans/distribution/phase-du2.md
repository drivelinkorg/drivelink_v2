# DU2 — Versions, package record, index format, packages for all controllers

The plan for phase DU2 of [Distribution](roadmap.md#du2--versions-package-record-index-format-packages-for-all-controllers),
agreed on 2027-01-02. Progress, results and the handoff are in the PR description. It implements design §3, §4 and the
format of §5, with D-21, D-23, D-29, D-31, D-34 and D-35 to D-38.

**Goal:** every supported controller has a checked package with a record of what it is and what it fits, CI uploads all
of them, `main` builds have versions with an order, and DU3 and DU4a have one format of the index to build on.

**Not in scope:** writing or signing a real index, publishing anything, creating keys (DU3); reading records in C++ (DU4a);
any change to what a firmware does.

**Size:** about 3600 lines. Difficulty 6, importance 9.

## Steps

1. **Main version.** `tools/version.py` and `cmake/DriveLinkVersion.cmake` take
   `<next patch>-main.<count>+g<sha7>` from `DRIVELINK_VERSION_FULL`, and only for the patch after `VERSION`.
   `version.py --main` prints it for a clean commit. Debian writes it as `<next patch>~main.<count>+g<sha7>`. CI computes it once, in
   the job `changes`, for a push to `main`, and gives it to every job that builds.
   *Tests:* both readers on the same table of forms, 31 characters, the order release < Main < next release for dpkg, package names,
   the guide's version check, the GUI's version test.
2. **Package record.** A JSON schema for `package.json` and `tools/package_record.py`: makes a record, checks it against the schema
   and the files, and reads the version numbers from the code. It fails when it doesn't find one.
   *Tests:* good and bad records; a C++ test compares the numbers the tool read with the constants.
3. **S3 aux descriptor** (D-31). The three aux images carry the DriveLink descriptor with their board and the image names
   `s3aux_spi`, `s3aux_i2c` and `s3aux_i2c_100khz`, stamped as in the main's build. Nothing else in the aux changes.
   *Tests:* stamping; an S3 main refuses an aux image; the host names its bus.
4. **Firmware packages.** One shared core for `package_fw.py`, `package_h723.py` and the new packager of the aux images. Names:
   `drivelink-firmware-<version>-<image>` (D-36). An F411 package holds the bootloader of its bus, the app and the
   installed-image record. Symbols go in `drivelink-symbols-<version>-<image>.zip` (D-29). `flash_args.json` stays for the guide and QEMU.
   *Tests:* each package from made-up builds, refused builds (bench image, wrong version, wrong image, too large), the
   F411's record against the one of `bench_fw.py`.
5. **USB ID gate.** The F411 build gets the H723's check for a release build, from one shared file. A record says whether its
   package may go in a public channel: not with a test ID, and not for the S3 aux before DU12 (D-37).
   *Tests:* the gate refuses the test IDs, the records say so.
6. **App records.** One for the Windows installer and one for each Ubuntu release and architecture, beside the packages. The ROS
   packages get none (D-38).
   *Tests:* in the tests of both packagers.
7. **Index format** (D-35). Schema, the signed file, `packaging/channels/keys.json` with no key yet, `tools/channel_index.py` to check
   an index, and test vectors for DU3 and DU4a with the published keys of RFC 8032.
   *Tests:* valid, changed, wrong key, key of the other channel, spare key, unknown format, withdrawn version, a package that isn't public.
8. **CI and docs.** Uploads of all packages, the release job, `docs/`, the READMEs and the deferred check of the S3 aux.
   *Tests:* the workflow tests.

## Gate

- `ci:full`.
- One CI run of this PR with a Main version forced by a temporary commit, which is removed before the review.
- `tools/compare_code.py` shows equal code for both mains and the F411. The S3 aux differs only by its descriptor.

## Bench

None: equal code for the mains and the F411, and the S3 aux falls under D-31. Its check is the file
`plans/hardware-checks/s3-aux-descriptor.md` for DU12. If the comparison shows any other difference, the user decides.

## Exit criteria

- Each of the three S3 main, the H723, the three F411 and the three S3 aux images has a package with a checked record, and CI uploads them.
- A test fails when a version number in the code and the record differ.
- The release job's rules pass with the new packages, and the guide's flasher, its download table and QEMU work as before.
- The index format has vectors that a second implementation can use.
