"""The output drive levels (pin_drive/D-1), shared by the protocol and hwcaps generators.

A level's number is its place in DRIVE_LEVELS. The numbers are wire values: the
`<pin>.drive` params hold them. `drivelink::hwcaps::DriveLevel` mirrors them, checked by
a native test (protocol/test/test_pin_needs.cpp).
"""

from __future__ import annotations

AUTO = "auto"
DRIVE_LEVELS = (AUTO, "low", "medium", "high", "very_high")
FIXED_LEVELS = DRIVE_LEVELS[1:]
