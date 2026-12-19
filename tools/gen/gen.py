#!/usr/bin/env python3
"""Generate the protocol's C++ headers and docs from protocol/defs/.

Reads protocol/defs/registry.yaml, diag_codes.yaml, system.yaml (the system
items, type 0x00) and one YAML file per module type. Writes:

  protocol/include/drivelink/protocol/gen/registry.hpp    MSG_TYPEs, channel ranges, descriptor hash
  protocol/include/drivelink/protocol/gen/diag_codes.hpp  the diag code table
  protocol/include/drivelink/protocol/gen/types.hpp       the type table
  protocol/include/drivelink/protocol/gen/type_<type>.hpp one descriptor table per type (type_system.hpp for 0x00)
  docs/protocol/registry.md                               the tables between marker comments
  docs/protocol/diag-codes.md                             the code table between marker comments
  docs/protocol/types/<type>.md                           one page per type (system.md for 0x00)
  host/data/planning.json                                offline configuration and allocation catalogue

Usage:
  python tools/gen/gen.py           regenerate
  python tools/gen/gen.py --check   exit 1 if any generated file is stale (CI)

Internal options, for the generator's own tests: --defs DIR reads the YAML from
DIR, and --out DIR writes under DIR (at the same paths) instead of the repo.

Needs PyYAML.
"""

from __future__ import annotations

import sys
from pathlib import Path

import descriptor_hash
import emit_cpp
import emit_docs
import emit_planning
import model
from genlib import driver  # model.py put tools/ on the path; the driver is shared with tools/hwcaps

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_DEFS = ROOT / "protocol" / "defs"

# Directories whose generated files are all owned by the generator: a file
# there that it no longer produces is stale (a removed type).
OWNED = (
    (emit_cpp.GEN_DIR, "type_*.hpp"),
    (emit_docs.TYPES_DOC_DIR, "*.md"),
)


def generate(defs_dir: Path, out_dir: Path) -> dict[str, str]:
    """Return {path relative to out_dir (with '/'): text} for every generated file."""
    defs = model.load_defs(defs_dir)
    hash_value = descriptor_hash.descriptor_hash(defs)
    gen = emit_cpp.GEN_DIR

    outputs: dict[str, str] = {
        f"{gen}/registry.hpp": emit_cpp.gen_registry(defs, hash_value, descriptor_hash.common_hash(defs)),
        f"{gen}/diag_codes.hpp": emit_cpp.gen_diag(defs),
        f"{gen}/types.hpp": emit_cpp.gen_types(defs, {t["type_id"]: descriptor_hash.type_hash(t) for t in defs["types"]}),
        emit_planning.PATH: emit_planning.emit(defs, defs_dir / model.PLANNING_FILE),
    }
    for t in defs["types"]:
        outputs[f"{gen}/{emit_cpp.type_header_name(t)}"] = emit_cpp.gen_type(t)
        outputs[emit_docs.type_doc_path(t)] = emit_docs.type_doc(t)

    outputs[emit_docs.REGISTRY_DOC] = emit_docs.splice(
        driver.read_text(out_dir / emit_docs.REGISTRY_DOC),
        emit_docs.REGISTRY_TEMPLATE,
        emit_docs.REGISTRY_BEGIN,
        emit_docs.REGISTRY_END,
        emit_docs.registry_block(defs, hash_value),
        emit_docs.REGISTRY_DOC,
    )
    outputs[emit_docs.DIAG_DOC] = emit_docs.splice(
        driver.read_text(out_dir / emit_docs.DIAG_DOC),
        emit_docs.DIAG_TEMPLATE,
        emit_docs.DIAG_BEGIN,
        emit_docs.DIAG_END,
        emit_docs.diag_block(defs),
        emit_docs.DIAG_DOC,
    )
    return outputs


def run(defs_dir: Path, out_dir: Path, check: bool) -> int:
    try:
        outputs = generate(defs_dir, out_dir)
    except model.SpecError as e:
        print(f"gen: {e}", file=sys.stderr)
        return 2

    return driver.sync(outputs, out_dir, OWNED, check, "python tools/gen/gen.py")


def main(argv: list[str] | None = None) -> int:
    args = driver.arg_parser(__doc__, DEFAULT_DEFS, ROOT).parse_args(argv)
    return run(args.defs, args.out, args.check)


if __name__ == "__main__":
    sys.exit(main())
