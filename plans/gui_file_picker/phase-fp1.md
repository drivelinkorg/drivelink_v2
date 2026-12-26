# FP1 — Shared embedded picker

Build the picker once for the shell and gallery. FP2 and FP3 will connect
the seven existing file workflows.

## Steps

1. Prototype `QFileSystemModel` on Windows Qt 6.12.0 and Ubuntu/WSL Qt
   6.10.2. Check root changes, cache population, missing/slow paths,
   volume discovery and path/URL round-trips. The Qt implementation on
   both versions populates the cache on a thread but checks uncached
   roots synchronously. Record the observed behavior and keep the model
   only if it distinguishes empty from unavailable folders, supports
   responsive navigation and cancellation, and fences obsolete results.
2. Add the typed request, result and filesystem model under `host/gui/`.
   Support one owner-bound Open, Save or Select Folder request at a time,
   standard Places, accepted-folder persistence through `AppSettings`,
   path/URL conversion, browsing/filtering/sorting, folder creation and
   final-path save preflight. Recheck the destination before honoring
   Replace. Add QtTest coverage for native paths, accepted and canceled
   requests, missing/slow I/O, filtering and changed destination state.
3. Add the in-window surface and connect it to `Shell.qml`, the body
   scrim, `SafetyKeys` and the status bar, with no new window or Qt
   module. Implement breadcrumbs, direct entry, responsive Places,
   virtualized rows, keyboard focus and accessibility, and drop to
   select. Cover the focus-scoped Escape contract, DISARM, suppression
   of covered page actions, focus restoration and request invalidation
   with QtTest and vdev. Add the gallery case and describe the request
   contract in the GUI README.
4. Review the gallery at 2560×1440 and 1920×1080 in both themes and at
   the effective minimum and non-default scale. Exercise focus, keyboard
   and drag-and-drop on the Windows and Linux desktops. Check a large
   directory and mounted or removable storage, and live UNC where
   available; document which cases actually ran in the PR.

## Gate and exit

Affected Windows/Linux host and GUI checks, filtered QtTest during
implementation, and `python tools/validate.py quick` before pushing. The
desktop and storage checks above complement CI; no `ci:full` or physical
bench step.

One in-window picker supports all three modes. It returns one valid
absolute local URL or cancellation, with an explicit action to accept.
Late work cannot affect a closed request. DISARM is reachable while the
picker is open or storage is stalled. Escape consumes one picker step
only when focus belongs to the picker; otherwise it follows the
existing shell route. The seven production callers remain on their
current dialogs.

Estimated 2,000–3,500 changed lines; difficulty 8, importance 9.
