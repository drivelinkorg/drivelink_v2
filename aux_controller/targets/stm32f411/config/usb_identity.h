#pragma once

// Shared pid.codes test identity for private development only, distinct from
// the H723's 0x0010. This pair is not unique. Replace it with an assigned
// identity before distribution: DRIVELINK_F411_RELEASE_ARTIFACT refuses this
// one, and the package record keeps the package out of the public channels.
#define DRIVELINK_USB_VID 0x1209
#define DRIVELINK_USB_PID 0x000F
#define DRIVELINK_USB_PRODUCT "DriveLink WeAct BlackPill STM32F411"
