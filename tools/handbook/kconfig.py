"""Read first-party Kconfig declarations and release sdkconfig fragments."""

from __future__ import annotations

import json
import re
from textwrap import dedent


SYMBOL = re.compile(r"[A-Z][A-Z0-9_]*")
INTEGER = re.compile(r"-?(?:[0-9]+|0[xX][0-9a-fA-F]+)")
QUOTED = re.compile(r'"(?:[^"\\]|\\.)*"')
TYPES = ("bool", "int", "string")


class ReferenceError(ValueError):
    """Invalid input to the handbook reference generator."""


def _value(text, where):
    if text in ("y", "n"):
        return text == "y"
    if INTEGER.fullmatch(text):
        return int(text, 16 if text.lower().lstrip("-").startswith("0x") else 10)
    if QUOTED.fullmatch(text):
        try:
            return json.loads(text)
        except ValueError as exc:
            raise ReferenceError(f"{where}: invalid quoted string {text!r}") from exc
    if SYMBOL.fullmatch(text):
        return text
    raise ReferenceError(f"{where}: unsupported value {text!r}")


def _prompt(text, where):
    if not QUOTED.fullmatch(text):
        raise ReferenceError(f"{where}: expected one quoted prompt")
    return _value(text, where)


def _indent(line):
    return len(line) - len(line.lstrip())


def _property(entry, line, where):
    key, _, value = line.partition(" ")
    value = value.strip()
    if key in TYPES and entry["type"] != "choice":
        if entry["type"] is not None:
            raise ReferenceError(f"{where}: duplicate type declaration")
        entry["type"] = key
        if value:
            _property(entry, f"prompt {value}", where)
        return
    if key == "depends" and value.startswith("on ") and value[3:].strip():
        entry.setdefault("dependsOn", []).append(value[3:].strip())
        return
    if key == "select" and entry["type"] != "choice" and SYMBOL.fullmatch(value):
        entry.setdefault("selects", []).append(value)
        return
    if key in entry:
        raise ReferenceError(f"{where}: duplicate {key} declaration")
    if key == "prompt":
        entry[key] = _prompt(value, where)
    elif key == "default":
        entry[key] = _value(value, where)
    elif key == "range" and entry["type"] == "int":
        bounds = value.split()
        if len(bounds) != 2 or not all(INTEGER.fullmatch(v) for v in bounds):
            raise ReferenceError(f"{where}: expected an integer range")
        entry[key] = [_value(v, where) for v in bounds]
    else:
        raise ReferenceError(f"{where}: unsupported directive {line!r}")


def parse(text, source):
    """Return the declarations in source order, including named choices."""
    rows = []
    names = set()
    menus = []
    choice = None
    entry = None
    lines = text.expandtabs(8).splitlines()
    index = 0
    while index < len(lines):
        raw = lines[index]
        index += 1
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        where = f"{source}:{index}"
        parts = line.split(maxsplit=1)
        keyword, argument = parts[0], parts[1] if len(parts) == 2 else ""
        if keyword == "menu" and choice is None:
            menus.append(_prompt(argument, where))
            entry = None
        elif line == "endmenu" and menus and choice is None:
            menus.pop()
            entry = None
        elif keyword in ("config", "choice"):
            if not SYMBOL.fullmatch(argument) or argument in names:
                raise ReferenceError(f"{where}: invalid or duplicate declaration {argument!r}")
            if keyword == "choice" and choice is not None:
                raise ReferenceError(f"{where}: nested choices are unsupported")
            names.add(argument)
            entry = {"name": argument, "type": None, "menu": list(menus),
                     "source": {"path": source, "line": index}}
            rows.append(entry)
            if keyword == "choice":
                entry.update(type="choice", options=[])
                choice = entry
            elif choice is not None:
                entry["choice"] = choice["name"]
                choice["options"].append(argument)
        elif line == "endchoice" and choice is not None:
            choice = None
            entry = None
        elif entry is None:
            raise ReferenceError(f"{where}: unexpected directive {line!r}")
        elif line == "help":
            first = index
            while index < len(lines) and (not lines[index].strip() or _indent(lines[index]) > _indent(raw)):
                index += 1
            help_text = dedent("\n".join(lines[first:index])).strip()
            if not help_text or "help" in entry:
                raise ReferenceError(f"{where}: empty or duplicate help text")
            entry["help"] = help_text
        else:
            _property(entry, " ".join(parts), where)

    if menus or choice is not None:
        raise ReferenceError(f"{source}: unclosed menu or choice")
    for row in rows:
        where = f"{source}:{row['source']['line']}"
        kind = row["type"]
        default = row.get("default")
        if kind is None:
            raise ReferenceError(f"{where}: missing type for {row['name']}")
        if kind == "choice" and (not row["options"] or ("default" in row and default not in row["options"])):
            raise ReferenceError(f"{where}: choice has no options or its default is not an option")
        if "default" in row and kind in TYPES and type(default) is not {"bool": bool, "int": int, "string": str}[kind]:
            raise ReferenceError(f"{where}: default does not match {kind}")
        if "range" in row:
            low, high = row["range"]
            if low > high or (default is not None and not low <= default <= high):
                raise ReferenceError(f"{where}: invalid range or default outside range")
    return rows


def read_fragment(text, source):
    """Read explicit assignments, including ESP-IDF's unset comment syntax."""
    rows = []
    seen = set()
    for number, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        unset = re.fullmatch(r"# (CONFIG_[A-Z0-9_]+) is not set", line)
        assignment = re.fullmatch(r"(CONFIG_[A-Z0-9_]+)=(.*)", line)
        where = f"{source}:{number}"
        if unset:
            name, value = unset[1], False
        elif assignment:
            name, value = assignment[1], _value(assignment[2], where)
        elif line.startswith("#"):
            continue
        else:
            raise ReferenceError(f"{where}: invalid sdkconfig assignment")
        if name in seen:
            raise ReferenceError(f"{where}: duplicate assignment of {name}")
        seen.add(name)
        rows.append({"name": name, "value": value, "source": {"path": source, "line": number}})
    return rows
