# Windows installer

`drivelink.iss` is an Inno Setup 6 script. [tools/package_win.py](../../../tools/package_win.py) stages the release build and compiles it. The
website, winget and the app's own update all run the same setup with the same `AppId`, so there is one installation. The design is
[distribution/design.md](../../../plans/distribution/design.md), section 14.

It installs for the current user by default; `/ALLUSERS` or the wizard's choice installs for all, with the administrator prompt.

## What it never does

- **It closes no program** (distribution/D-DU10a-3). While a DriveLink window is open or one of the programs in `{app}` runs, it ends with
  exit code 7 (the wizard says why) and has changed nothing. The uninstaller refuses in the same cases. An installation can't be cancelled once it replaces files.
- **It removes only its own files:** those that its list names, `{app}\setup`, and what an interrupted setup left behind. The user's settings,
  the downloads and the update state are not in `{app}`.

## Files in `{app}`

| File | What |
|---|---|
| `installed-files.txt` | Every file of this version, made by `package_win.py`. The next setup removes what only the replaced version had |
| `setup\DriveLink-<version>-setup.exe` | This version's setup and the one it replaced (distribution/D-DU10a-6) |
| `setup\kept.ini` | `scope` (`user` or `all`), `current`, `previous` (can be gone back to), `left` (the version that was gone back from) and `changing` (`1` while files are replaced). `host/update` reads it (`readAppCopy()`) |

The Start menu has **DriveLink - go back** while a previous version is kept. It starts that version's setup, so it also works
when the app doesn't start.

## Order of an installation

1. With `/HANDOFF` it waits for the program that started it to end.
2. It checks that nothing of DriveLink runs.
3. It keeps its own setup, makes the Start menu entry and writes `kept.ini`. From here on, an interrupted installation has a way back,
   and the setup names it when it stops half way. Before, nothing of the version in place has changed.
4. It removes what only the replaced version had. The list on disk names the files of both versions until the last file is copied.
5. It copies the files, the list last.
6. After going back it drops the other setup and the Start menu entry: going back is one step.
7. With `/STARTAPP=1` it opens the app, last, because the app reads `kept.ini`.

Setups of 0.3.2 and before kept nothing, so the first update from one of them has no way back.

## Switches

Besides [Inno Setup's own](https://jrsoftware.org/ishelp/topic_setupcmdline.htm):

| Switch | What |
|---|---|
| `/GOBACK=1` | This is the older version, and the user wants it back. Without `/HANDOFF` it asks first |
| `/STARTAPP=1` | With `/SILENT`: open the app afterwards, as the user who started the update and not as administrator |
| `/HANDOFF=<id>` | A program of DriveLink started this setup and ends now |

**The handover** uses named mutexes, so that the app closes only when the update really begins:

1. The app holds `DriveLink.Handoff.<id>` and the setup file (nobody can write to it), and starts the setup.
2. The setup first makes `DriveLink.Setup.<id>`. By then it runs and a needed administrator prompt was accepted. The app sees it and ends.
3. The setup goes on when `DriveLink.Handoff.<id>` is gone, for at most a minute. If it isn't there at the start, the app was closed
   meanwhile, and the setup ends.

If the setup then changes nothing, it opens the app again. Every window of the app holds `DriveLink.Window`.

## Tests

- `test_package_win` ([tools/tests](../../../tools/tests)): the staging and the list of files.
- `host-app-setup` ([host/test](../../test/README.md)): real installations of small setups made from this script, with an `AppId`, a name and a
  folder of their own (`AppGuid` and `AppTitle`; only tests set them). The interrupted-update fixture sets `PauseAfterTestFile` to pause
  after replacing `changed.txt`, so the test can terminate Setup while later files still contain the previous version.
