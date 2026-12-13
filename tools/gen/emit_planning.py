"""Emit the host's offline configuration and allocation catalogue."""

import json

from descriptor_hash import common_hash, type_hash
from emit_cpp import type_pin_needs

PATH = "host/data/planning.json"


def catalogue_type(t: dict) -> dict:
    pins, frequency = type_pin_needs(t)
    remote = any(pin["item"].get("aux_pin", False) for pin in pins)
    items = []
    for item in t["items"]:
        if item["retired"] or item["kind"] not in ("param", "signal", "input"):
            continue
        fields = ("id", "name", "kind", "type")
        if item["kind"] == "param":
            fields += ("flags", "unit", "ref", "values", "default_bits")
        entry = {key: item[key] for key in fields}
        if item["kind"] == "param":
            for key in ("min", "max"):
                if item[f"has_{key}"]:
                    entry[f"{key}_bits"] = item[f"{key}_bits"]
        items.append(entry)
    return {
        "id": t["type_id"],
        "name": t["type"],
        "loops": t["loops"],
        "hash": type_hash(t),
        "items": items,
        "pins": [
            {
                "param": pin["item"]["id"],
                "function": pin["item"]["function"],
                "group": pin["group"],
                "unit": pin["unit"],
                "sub_unit": pin["sub_unit"],
                "remote": pin["item"].get("aux_pin", False),
            }
            for pin in pins
        ],
        "frequency": frequency["id"] if frequency else None,
        "remote_node": next(item["id"] for item in items if item["name"] == "node") if remote else None,
    }


def emit(defs: dict) -> str:
    content = {
        "version": 1,
        "common_hash": common_hash(defs),
        "types": [catalogue_type(t) for t in sorted(defs["types"], key=lambda t: t["type_id"])],
    }
    return json.dumps(content, indent=2, ensure_ascii=True) + "\n"
