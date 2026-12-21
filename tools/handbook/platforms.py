"""Build the platform matrix from validated board, image and target data."""

from __future__ import annotations

import json
import re
from collections import defaultdict

from . import catalog
from .kconfig import ReferenceError


H723 = "firmware/targets/stm32h723"
H723_MEMORY = f"{H723}/memory_map.json"
H723_PLATFORM = f"{H723}/platform.json"
CAPTURE_LIMITS = "firmware/components/core_os/capture_limits.json"
CAPTURE_HEADER = "firmware/components/core_os/include/core_os/gen/capture_limits.hpp"
H723_HEADER = f"{H723}/config/platform_limits.hpp"
MAIN_BOARDS = {"esp32s3": "esp32s3_devkit", "stm32h723": "weact_mini_stm32h723"}


def fact(value, path):
    return {"value": value, "source": {"path": path}}


def _positive_int(data, key, source):
    value = data.get(key)
    if type(value) is not int or not 0 < value < 2**32:
        raise ReferenceError(f"{source}: {key} must be a positive 32-bit integer")
    return value


def target_facts(root):
    capture = json.loads((root / CAPTURE_LIMITS).read_text(encoding="utf-8"))
    h723_platform = json.loads((root / H723_PLATFORM).read_text(encoding="utf-8"))
    h723_memory = json.loads((root / H723_MEMORY).read_text(encoding="utf-8"))
    return {
        "s3FallbackCapture": fact(_positive_int(capture, "esp32s3_fallback_bytes", CAPTURE_LIMITS), CAPTURE_LIMITS),
        "vdevDefaultCapture": fact(_positive_int(capture, "native_default_bytes", CAPTURE_LIMITS), CAPTURE_LIMITS),
        "h723CpuHz": fact(_positive_int(h723_platform, "cpu_hz", H723_PLATFORM), H723_PLATFORM),
        "h723Capture": fact(_positive_int(h723_memory, "capture_ring_bytes", H723_MEMORY), H723_MEMORY),
        "h723Memory": fact({key: h723_memory[key] for key in ("flash", "ram", "nor")}, H723_MEMORY),
    }


def _image_choice(fragments, pattern, image):
    """Select a numeric choice value in SDKCONFIG_DEFAULTS order."""
    selected = None
    for rows in fragments:
        options = [(row, m) for row in rows if (m := re.fullmatch(pattern, row["name"]))]
        enabled = [(row, m) for row, m in options if row["value"] is True]
        if len(enabled) > 1:
            raise ReferenceError(f"{image}: multiple enabled choices for {pattern}")
        if enabled:
            selected = enabled[0]
        elif selected and any(row["name"] == selected[0]["name"] for row, _ in options):
            selected = None
    if selected is None:
        raise ReferenceError(f"{image}: expected one enabled choice for {pattern}")
    row, match = selected
    return {"value": int(match[1]), "source": row["source"]}


def s3_image_limits(image_settings, kconfig_rows):
    """Read the platform limits from each release image's declared inputs."""
    payload = next(row for row in kconfig_rows if row["name"] == "UART_COMM_MAX_PAYLOAD")
    payload_default = {"value": payload["default"], "source": payload["source"]}
    images = []
    for image in image_settings["images"]:
        name = image["name"]
        fragments = [image_settings["fragments"][path] for path in image["fragments"]]
        clock = _image_choice(fragments, r"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_(\d+)", name)
        flash = _image_choice(fragments, r"CONFIG_ESPTOOLPY_FLASHSIZE_(\d+)MB", name)
        options = {row["name"]: row for rows in fragments for row in rows}
        override = options.get("CONFIG_UART_COMM_MAX_PAYLOAD", payload_default)
        value = override["value"]
        low, high = payload["range"]
        if type(value) is not int or not low <= value <= high:
            raise ReferenceError(f"{name}: UART payload must be an integer from {low} to {high}")
        images.append(dict(image, cpuHz={**clock, "value": clock["value"] * 1_000_000},
                           flashMiB=flash, uartPayloadBytes={"value": value, "source": override["source"]}))
    return images


def _board_data(board, mcu):
    fixed = defaultdict(set)
    for pin in mcu["pins"]:
        for alternate in pin["alt_funcs"]:
            fixed[alternate["peripheral"]].add(alternate["unit"])
    pins = {pin["code"]: pin["name"] for pin in mcu["pins"]}
    default_link = board["link_transport"]
    transports = [default_link]
    if default_link != "uart" and board["link_tx"] is not None:
        transports.append("uart")
    return {
        "board": {"id": board["name"], "name": board["title"],
                  "source": {"path": f"hwcaps/defs/boards/{board['name']}.yaml"}},
        "mcu": {"name": mcu["part"], "cores": mcu["cores"], "ramKiB": mcu["ram_kb"],
                "flashKiB": mcu["flash_kb"], "source": {"path": f"hwcaps/defs/mcus/{mcu['name']}.yaml"}},
        "links": {"default": default_link, "available": transports,
                  "uartTx": pins.get(board["link_tx"]), "uartRx": pins.get(board["link_rx"])},
        "peripherals": {"pools": mcu["pools"],
                        "fixedUnits": {key: sorted(units) for key, units in sorted(fixed.items())},
                        "reserved": board["reserved_units"]},
        "externalFlash": board["external_flash"],
    }


def build(hwcaps, catalogs, facts, images, kconfig_rows):
    boards = {board["name"]: board for board in hwcaps["boards"]}
    mcus = {mcu["name"]: mcu for mcu in hwcaps["mcus"]}
    result = {}
    for target, board_id in MAIN_BOARDS.items():
        board = boards[board_id]
        result[target] = _board_data(board, mcus[board["mcu"]])
    result["esp32s3"].update(
        name="ESP32-S3",
        images=s3_image_limits(images, kconfig_rows),
        limits={"captureFallbackBytes": facts["s3FallbackCapture"]},
    )
    result["stm32h723"].update(
        name="STM32H723",
        cpuHz=facts["h723CpuHz"],
        images=[{"name": "stm32h723", "parts": ["loader", "app"],
                 "source": {"path": H723_MEMORY}}],
        memoryRegions=facts["h723Memory"],
        limits={"captureRingBytes": facts["h723Capture"]},
    )
    result["vdev"] = {
        "name": "Virtual device",
        "hostEndpoints": [{"kind": "tcp", "scope": "loopback"}, {"kind": "pty", "scope": "Linux"}],
        "testedBoardProfiles": list(MAIN_BOARDS.values()),
        "source": {"path": "host/vdev/README.md"},
        "limits": {"defaultCaptureBytes": facts["vdevDefaultCapture"]},
    }
    return [dict(row, id=target, moduleTypes=catalogs[target], moduleTypesSource={"path": catalog.MANIFEST})
            for target, row in result.items()]


def firmware_headers(facts):
    return {
        CAPTURE_HEADER: f"""// Generated by tools/handbook/reference.py from {CAPTURE_LIMITS}.
#pragma once

#include <stddef.h>

namespace core_os {{

/// Internal capture budget when there is no PSRAM.
inline constexpr size_t kCaptureFallbackBytes = {facts["s3FallbackCapture"]["value"]}u;
/// Default capture budget of the native backend.
inline constexpr size_t kNativeCaptureBytes = {facts["vdevDefaultCapture"]["value"]}u;

}} // namespace core_os
""",
        H723_HEADER: f"""// Generated by tools/handbook/reference.py from {H723_PLATFORM}.
#pragma once

#include <cstdint>

namespace target_stm32h723 {{

inline constexpr uint32_t kReferenceCpuHz = {facts["h723CpuHz"]["value"]}u;

}} // namespace target_stm32h723
""",
    }
