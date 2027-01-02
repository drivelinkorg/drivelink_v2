# DU4b — Decisions

Decisions of phase [DU4b](../phase-du4b.md), taken with the user. Append only.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU4b-1 | 2027-01-02 | Tests | **The tests use a second program, `drivelink-cli-test`, for their own index.** It has the CLI's sources and reads the index address, the keys and the permission for plain HTTP from its environment. It is never installed or packaged, and a test shows that `drivelink-cli` ignores those variables. Answers the open point of D-51. Chosen over a CMake option, which a wrong release build would ship, and over testing only the library. |
| D-DU4b-2 | 2027-01-02 | Mixed versions | **An install stops when it would block ARM because an aux has no package in that version.** The user goes on with `--aux LABEL=FILE` or with `--main-only`. STM32 and ESP32-S3 aux packages aren't public yet (D-3, D-37), so this is the usual case for now. Chosen over going on with a warning, and over updating only the main by default. |
| D-DU4b-3 | 2027-01-02 | CLI | **Without a version, `firmware install` takes the newest that fits,** from the channel of the CLI's own build. A development build uses Main. Chosen over the CLI's own version, and over a version that must be named. |
| D-DU4b-4 | 2027-01-02 | Configuration | **Backups lie in DriveLink's data folder:** `%LOCALAPPDATA%\DriveLink\backups`, or `drivelink/backups` below `$XDG_DATA_HOME` or `~/.local/share`. Nothing deletes them. `--backup FILE` and `--no-backup` override it. Chosen over the documents folder, which is often synced, and over the current folder. |
| D-DU4b-5 | 2027-01-02 | CLI | **No command asks a question, also not without `--json`.** Without `--yes` the commands that flash print the plan, change nothing and exit with 2. A local file also needs `--trust-file`, and another core version `--allow-core-mismatch`. Accepted with the plan. |
| D-DU4b-6 | 2027-01-02 | Phases | The CLI's `app` commands (`app check`, `app update`, `app rollback`) are all built in DU10a and DU10b, because they need the code of the installers. Chosen over `app check` in DU4b. |
| D-DU4b-7 | 2027-01-02 | Phases | Keeping a plan after an interruption (design §10) is built with the first method over a cable, in DU6 and DU7. An OTA that was cut leaves the old firmware running, and an aux update goes on by itself. Accepted with the plan. |
| D-DU4b-8 | 2027-01-02 | CLI | **`firmware install` never goes back to an older version unasked.** A device that is newer than the list stays as it is, and the output says so. Going back needs `--version`. If the device's version was withdrawn, the newest good one is taken. Found in the PR review; chosen over installing the older one with a note. Narrows D-DU4b-3. |
