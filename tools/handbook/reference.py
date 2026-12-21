#!/usr/bin/env python3
"""Generate the settings and platform references. Use --check to detect drift."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from genlib import driver
from hwcaps import model as hwcaps_model
from handbook import catalog, markdown, platforms, settings
from handbook.kconfig import ReferenceError


ROOT = Path(__file__).resolve().parents[2]
GUIDE_DATA = "guide/src/data/generated.json"
COMMAND = "python tools/handbook/reference.py"


def _json(value):
    return json.dumps(value, ensure_ascii=False, indent=2) + "\n"


def _model(root):
    protocol_dir = root / "protocol/defs"
    types = hwcaps_model.load_protocol_types(protocol_dir)
    hwcaps = hwcaps_model.load_hwcaps_defs(root / "hwcaps/defs", root / "vendor", protocol_dir)
    catalogs = catalog.load(root, types)
    facts = platforms.target_facts(root)
    kconfig_rows = settings.build_settings(root)
    image_rows = settings.image_settings(root)
    boards = {board["name"]: board for board in hwcaps["boards"]}
    cores = {mcu["name"]: mcu["cores"] for mcu in hwcaps["mcus"]}
    physical_boards = [dict(boards[name], cores=cores[boards[name]["mcu"]])
                       for name in platforms.MAIN_BOARDS.values()]
    data = {
        "settings": {
            "schemaVersion": 1,
            "parameters": settings.protocol_settings(types, catalogs, physical_boards),
            "kconfig": kconfig_rows,
            "imageSettings": image_rows,
        },
        "platforms": {"schemaVersion": 1,
                      "targets": platforms.build(hwcaps, catalogs, facts, image_rows, kconfig_rows)},
    }
    return data, catalogs, facts


def sections(root=ROOT):
    """Return the two pure sections also used by Guide preparation."""
    try:
        return _model(root)[0]
    except (OSError, KeyError, ValueError, hwcaps_model.SpecError) as exc:
        raise ReferenceError(str(exc)) from exc


def _outputs(data, catalogs, facts):
    return {
        "docs/settings.md": markdown.settings_doc(data["settings"]),
        "docs/platforms.md": markdown.platforms_doc(data["platforms"]["targets"]),
        catalog.NATIVE_FIXTURE: catalog.native_header(catalogs["esp32s3"]),
        catalog.VDEV_FIXTURE: _json(catalogs["vdev"]),
        **platforms.firmware_headers(facts),
    }


def run(root, out, check):
    try:
        data, catalogs, facts = _model(root)
        outputs = _outputs(data, catalogs, facts)
        guide_path = out / GUIDE_DATA
        guide = json.loads(guide_path.read_text(encoding="utf-8"))
        if not isinstance(guide, dict):
            raise ReferenceError(f"{guide_path}: expected a JSON object")
    except (OSError, KeyError, ValueError, hwcaps_model.SpecError) as exc:
        print(f"handbook reference: {exc}", file=sys.stderr)
        return 2

    stale_sections = [key for key, value in data.items()
                      if json.dumps(guide.get(key), sort_keys=True) != json.dumps(value, sort_keys=True)]
    if stale_sections and not check:
        outputs[GUIDE_DATA] = _json({**guide, **data})
    status = driver.sync(outputs, out, (), check, COMMAND)
    if check and stale_sections:
        print(f"stale: {GUIDE_DATA} ({', '.join(stale_sections)})")
        print(f"Run `{COMMAND}` and commit the result.", file=sys.stderr)
        return 1
    return status


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail if an output is stale and write nothing")
    parser.add_argument("--root", type=Path, default=ROOT, help=argparse.SUPPRESS)
    parser.add_argument("--out", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    return run(args.root, args.out or args.root, args.check)


if __name__ == "__main__":
    sys.exit(main())
