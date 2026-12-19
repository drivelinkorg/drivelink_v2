#!/usr/bin/env python3
"""Generate hwcaps C++ registry, MCU and board tables and the board pin docs
from hwcaps/defs/ and vendor/.

Usage:
  python tools/hwcaps/gen.py           regenerate
  python tools/hwcaps/gen.py --check   exit 1 if any generated file is stale (CI)

Internal options for tests: --defs DIR, --vendor DIR, --out DIR.

Needs PyYAML.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import emit_cpp  # noqa: E402
import emit_docs  # noqa: E402
import model  # noqa: E402
from genlib import driver  # noqa: E402  (model.py put tools/ on the path; shared with tools/gen)

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_DEFS = ROOT / "hwcaps" / "defs"
DEFAULT_VENDOR = ROOT / "vendor"

OWNED = (
    (emit_cpp.GEN_MCUS_DIR, "mcu_*.cpp"),
    (emit_cpp.GEN_BOARDS_DIR, "board_*.cpp"),
    (emit_docs.GEN_DOCS_DIR, "*.md"),
)


def generate(defs_dir: Path, vendor_dir: Path) -> dict[str, str]:
    defs = model.load_hwcaps_defs(defs_dir, vendor_dir)
    inc = emit_cpp.GEN_INCLUDE_DIR
    mcus_dir = emit_cpp.GEN_MCUS_DIR

    outputs: dict[str, str] = {
        f"{inc}/registry.hpp": emit_cpp.gen_registry(defs["registry"]),
        f"{inc}/mcus.hpp": emit_cpp.gen_mcus_header(defs["mcus"]),
    }
    for mcu in defs["mcus"]:
        outputs[f"{mcus_dir}/{emit_cpp.mcu_source_name(mcu)}"] = emit_cpp.gen_mcu_source(mcu)

    boards = defs["boards"]
    mcus = {m["name"]: m for m in defs["mcus"]}
    board_values = {e["name"]: e["value"] for e in defs["registry"]["board_ids"]}
    outputs[f"{inc}/boards.hpp"] = emit_cpp.gen_boards_header(boards)
    docs = emit_docs.GEN_DOCS_DIR
    outputs[f"{docs}/README.md"] = emit_docs.gen_index(boards, mcus, board_values)
    for b in boards:
        outputs[f"{emit_cpp.GEN_BOARDS_DIR}/{emit_cpp.board_source_name(b)}"] = emit_cpp.gen_board_source(b)
        outputs[f"{docs}/{emit_docs.board_doc_name(b)}"] = emit_docs.gen_board_doc(b, mcus[b["mcu"]], board_values[b["name"]])
    return outputs


def run(defs_dir: Path, vendor_dir: Path, out_dir: Path, check: bool) -> int:
    try:
        outputs = generate(defs_dir, vendor_dir)
    except model.SpecError as exc:
        print(f"hwcaps gen: {exc}", file=sys.stderr)
        return 2

    return driver.sync(outputs, out_dir, OWNED, check, "python tools/hwcaps/gen.py")


def main(argv: list[str] | None = None) -> int:
    parser = driver.arg_parser(__doc__, DEFAULT_DEFS, ROOT)
    parser.add_argument("--vendor", type=Path, default=DEFAULT_VENDOR, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    return run(args.defs, args.vendor, args.out, args.check)


if __name__ == "__main__":
    sys.exit(main())
