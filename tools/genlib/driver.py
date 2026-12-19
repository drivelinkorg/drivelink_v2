"""The generators' write-or-check driver.

A generator builds {path relative to the output root (with '/'): text} for every
file it owns and passes it to sync(), with the folders whose files are all its own.
sync() writes what changed, removes files the generator no longer produces from
those folders, and prints one line per file. With check=True it writes nothing and
fails instead.
"""

from __future__ import annotations

import argparse
import sys
from collections.abc import Iterable, Mapping
from pathlib import Path


def arg_parser(doc: str, defs: Path, out: Path) -> argparse.ArgumentParser:
    """The options both generators take: --check, and --defs and --out (hidden; for their tests).

    A generator adds its own hidden options (hwcaps: --vendor) before parsing.
    """
    parser = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail if a generated file is stale; write nothing")
    parser.add_argument("--defs", type=Path, default=defs, help=argparse.SUPPRESS)
    parser.add_argument("--out", type=Path, default=out, help=argparse.SUPPRESS)
    return parser


def normalize(text: str) -> str:
    """Text with CRLF line ends turned into LF."""
    return text.replace("\r\n", "\n")


def read_text(path: Path) -> str:
    """The file's text, normalized, or '' when it doesn't exist."""
    return normalize(path.read_text(encoding="utf-8")) if path.exists() else ""


def sync(outputs: Mapping[str, str], out_dir: Path, owned: Iterable[tuple[str, str]], check: bool,
         command: str) -> int:
    """Write every output under out_dir and sweep the owned folders; or, with check, only compare.

    owned holds (folder relative to out_dir, glob pattern) pairs: a file there that
    is not in outputs is an orphan. Prints `updated:`/`removed:` lines, or with check
    `stale:`/`orphan:` lines and the command to run. Returns 1 when check finds a
    stale or orphan file, else 0. Files are written with LF line ends.
    """
    stale: list[str] = []
    for rel, text in outputs.items():
        path = out_dir / rel
        current = read_text(path) if path.exists() else None
        if current == text:
            continue
        stale.append(rel)
        if not check:
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("w", encoding="utf-8", newline="\n") as f:
                f.write(text)

    orphans: list[str] = []
    for directory, pattern in owned:
        d = out_dir / directory
        if d.is_dir():
            for path in sorted(d.glob(pattern)):
                rel = path.relative_to(out_dir).as_posix()
                if rel not in outputs:
                    orphans.append(rel)
                    if not check:
                        path.unlink()

    for rel in stale:
        print(f"{'stale' if check else 'updated'}: {rel}")
    for rel in orphans:
        print(f"{'orphan' if check else 'removed'}: {rel}")
    if check and (stale or orphans):
        print(f"Run `{command}` and commit the result.", file=sys.stderr)
        return 1
    return 0
