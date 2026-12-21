"""Settings shared by the agent reference and the handbook."""

from __future__ import annotations

import re

import s3_images

from . import kconfig


TARGETS = ("esp32s3", "stm32h723", "vdev")
S3 = "firmware/targets/esp32s3"
S3_AUX = "esp32s3-aux"
KCONFIG_TARGETS = {
    "firmware/components/core/Kconfig": ("esp32s3",),
    "firmware/components/diag/Kconfig": ("esp32s3",),
    "firmware/platforms/esp_idf/uart_comm/Kconfig": ("esp32s3",),
    "firmware/platforms/esp_idf/motor_hal/Kconfig": ("esp32s3", S3_AUX),
    "firmware/platforms/esp_idf/rotary_encoder_hal/Kconfig": ("esp32s3", S3_AUX),
    f"{S3}/main/Kconfig.projbuild": ("esp32s3",),
    "aux_controller/targets/esp32s3/main/Kconfig.projbuild": (S3_AUX,),
}
LINK_PARAMS = {"link.baud", "link.tx_pin", "link.rx_pin", "link.transport"}
STORAGE_LABELS = {
    "layout": "Saved layout",
    "link_trial": "Link settings",
    "volatile": "Runtime only",
    "derived": "Read-only",
    "build": "Build configuration",
}
KCONFIG_UNIT = r"(?:bytes|Hz|ms|symbol periods)"


def _storage(type_name, item):
    if type_name == "system" and item["name"] in LINK_PARAMS:
        return "link_trial"
    if "read_only" in item["flags"]:
        return "derived"
    if "persist" in item["flags"]:
        return "layout"
    return "volatile"


def protocol_settings(types, catalogs, physical_boards):
    """Add target availability and storage to the normalized protocol params."""
    rows = []
    for name, definition in types.items():
        targets = (list(TARGETS) if name in ("system", "loop") else
                   [target for target in TARGETS if any(t["name"] == name for t in catalogs[target])])
        for item in definition["items"]:
            if item["retired"] or item["kind"] != "param":
                continue
            row = {key: item[key] for key in
                   ("name", "type", "unit", "min", "max", "default", "values", "flags", "description")}
            if item["ref"] is not None:
                row["ref"] = item["ref"]
            row.update(
                itemId=item["id"], typeId=definition["type_id"], moduleType=name, targets=targets,
                layer="boot" if "reboot_required" in item["flags"] else "runtime",
                storage=_storage(name, item), source={"path": f"protocol/defs/{name}.yaml"},
            )
            if row["storage"] == "link_trial" and item["name"] != "link.baud":
                key = {"link.tx_pin": "link_tx", "link.rx_pin": "link_rx",
                       "link.transport": "link_transport"}[item["name"]]
                row["boardDefaults"] = {
                    board["name"]: {"value": board[key], "source": {"path": f"hwcaps/defs/boards/{board['name']}.yaml"}}
                    for board in physical_boards
                }
            if name == "loop" and item["name"] == "core":
                row["boardValues"] = {
                    board["name"]: [v["name"] for v in item["values"]
                                    if v["name"] == "any" or v["value"] < board["cores"]]
                    for board in physical_boards
                }
            rows.append(row)
    return rows


def build_settings(root):
    rows = []
    for source, targets in KCONFIG_TARGETS.items():
        for row in kconfig.parse((root / source).read_text(encoding="utf-8"), source):
            unit = None
            if row["type"] == "int":
                unit = re.search(rf"(?:\s|\()({KCONFIG_UNIT})\)?$", row.get("prompt", ""))
                if unit is None:
                    unit = re.match(rf"(?:Stack size|Size)\b[^.\n]*\bin ({KCONFIG_UNIT})\b", row.get("help", ""))
            rows.append(dict(row, layer="build", storage="build", targets=list(targets),
                             unit=unit[1] if unit else None))
    return rows


def image_settings(root):
    sources = {}
    images = []
    for image in s3_images.IMAGES:
        fragments = [f"{S3}/{path}" for path in s3_images.defaults(image).split(";")]
        for source in fragments:
            if source not in sources:
                sources[source] = kconfig.read_fragment((root / source).read_text(encoding="utf-8"), source)
        images.append({
            "name": s3_images.name(image), "description": s3_images.DESCRIPTIONS[image],
            "fragments": fragments,
        })
    return {"layer": "build", "targets": ["esp32s3"], "storage": "build",
            "images": images, "fragments": sources}
