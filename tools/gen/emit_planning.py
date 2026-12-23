"""Emit the host's offline configuration and allocation catalogue."""

import json

from descriptor_hash import common_hash, type_hash
from emit_cpp import type_pin_needs
from model import PLANNING_FILE, check_keys, fail, is_int, load_yaml

PATH = "host/data/planning.json"


def _requires_planning_rules(defs):
    return any(t["type"].startswith(("bus.", "link.")) for t in defs["types"])


def requirements(defs, path):
    """Validate the host-only rules against normalized types without hashing them."""
    if path is None or not path.exists():
        if _requires_planning_rules(defs):
            fail(PLANNING_FILE, "planning.yaml is required when definitions include bus, link, or SPI chip-select types")
        return {}, {}
    rules = load_yaml(path)

    def mapping(where, value):
        if not isinstance(value, dict):
            fail(where, "expected a mapping")
        return value

    where = path.name
    check_keys(where, mapping(where, rules), {"pins", "spi_nodes"}, set())
    types = {t["type"]: t for t in defs["types"]}
    pins = {}
    nodes = {}
    for name, entries in mapping(where, rules.get("pins", {})).items():
        loc = f"{where}: {name}"
        if name not in types:
            fail(loc, "unknown type")
        needs = {p["item"]["name"]: p for p in type_pin_needs(types[name])[0]}
        slots = set()
        for key, rule in mapping(loc, entries).items():
            field = f"{loc}.{key}"
            if key not in needs:
                fail(field, "expected a pin need")
            if rule != "optional":
                if (not is_int(rule) or not 0 <= rule <= 127 or
                        needs[key]["item"]["function"] != "spi_cs" or rule in slots):
                    fail(field, "expected 'optional' or a unique SPI chip-select slot (0..127)")
                slots.add(rule)
            pins[name, key] = rule
    for name, entry in mapping(where, rules.get("spi_nodes", {})).items():
        loc = f"{where}: {name}"
        if name not in types:
            fail(loc, "unknown type")
        check_keys(loc, mapping(loc, entry), {"bus", "slot"}, {"bus", "slot"})
        params = {i["name"]: i for i in types[name]["items"] if i["kind"] == "param" and not i["retired"]}
        bus, slot = (params.get(entry[k]) if isinstance(entry[k], str) else None for k in ("bus", "slot"))
        if not bus or bus["ref"] != "bus" or not slot or slot["type"] != "u8" or slot["ref"]:
            fail(loc, "expected a bus reference and a u8 node slot")
        nodes[name] = {"bus": bus["id"], "slot": slot["id"]}
    if any(is_int(rule) for rule in pins.values()) and not nodes:
        fail(where, "chip-select slots require an SPI node binding")
    return pins, nodes


def catalogue_type(t: dict, rules: dict, nodes: dict) -> dict:
    pins, frequency = type_pin_needs(t)
    remote = any(pin["item"].get("aux_pin", False) for pin in pins)
    pin_entries = []
    for pin in pins:
        item = pin["item"]
        key = (t["type"], item["name"])
        rule = rules.get(key)
        entry = {
            "param": item["id"], "function": item["function"], "group": pin["group"],
            "unit": pin["unit"], "sub_unit": pin["sub_unit"], "remote": item.get("aux_pin", False),
            "required": key not in rules, "spi_slot": rule if is_int(rule) else None,
        }
        if "drive" in item:
            entry["drive"] = item["drive"]
        pin_entries.append(entry)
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
        "pins": pin_entries,
        "frequency": frequency["id"] if frequency else None,
        "remote_node": next(item["id"] for item in items if item["name"] == "node") if remote else None,
        "spi_attachment": nodes.get(t["type"]),
    }


def emit(defs: dict, rules_path=None) -> str:
    rules, nodes = requirements(defs, rules_path)
    content = {
        "version": 2,
        "common_hash": common_hash(defs),
        "types": [catalogue_type(t, rules, nodes) for t in sorted(defs["types"], key=lambda t: t["type_id"])],
    }
    return json.dumps(content, indent=2, ensure_ascii=True) + "\n"
