#pragma once
#include <drivelink/ota.hpp>
#include <QString>
#include <QVariantMap>
#include <optional>

namespace drivelink::gui {
QString byteSize(uint64_t bytes);

// The Device page's Firmware update card from OTA STATUS and the last update
// this GUI recorded for the device. Pure and tested.
struct FirmwareFacts
{
    QString version, buildId;
    std::optional<OtaStatus> status;
    QString lastUpdate;       // "17 Nov 14:02 · 1.4.2 → 2.0.0", from settings
    QString actionBlocked;    // common reason for the explicit actions
    bool layoutInvalid = false;  // GET_INFO reports layout_invalid
};
QVariantMap firmwareView(const FirmwareFacts &);
} // namespace drivelink::gui
