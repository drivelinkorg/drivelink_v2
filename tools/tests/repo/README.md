# Repository tests

These tests check what the repository holds, not how a tool behaves
(ci_gate/D-18). They read much of the tree, so they aren't in the `tools` check,
which runs only when a tool or a file it reads changes.

| Folder | Checks | Run by |
|---|---|---|
| `code/` | Code and its settings: decision IDs and the index, the QML imports' packages, git's pathspec matching on the real files, the S3 partition table, the guide's sync marker, that each test file under `tools/` belongs to one check | `gen`, which almost every change selects |
| `records/` | Plans, decision logs, skills and agent configs | `docs`, which a change to any of them selects |

```bash
python -m unittest discover -s tools/tests/repo/code
python -m unittest discover -s tools/tests/repo/records
```

A test of a tool's own behaviour goes in `tools/tests/`.
