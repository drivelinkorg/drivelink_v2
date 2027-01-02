#pragma once
// What the Firmware page's model takes from the window's connection (connection_handover.cpp).
#include <drivelink/update/device.hpp>
#include <drivelink/update/error.hpp>
#include <drivelink/update/method.hpp>
#include <QString>
#include <exception>
#include <optional>

namespace drivelink::gui {
// A failure of host/update or of the link, as the user reads it.
struct UpdateFailure {
    QString text,next;
    std::optional<update::Code> code; // none for an error of the link
    bool listIsOld=false;
};
UpdateFailure updateFailure(const std::exception_ptr &error);

// The device and its auxes, or why they can't be read.
struct DeviceRead {
    std::optional<update::Device> device;
    UpdateFailure failure;
};
DeviceRead readForUpdate(Client &client);
} // namespace drivelink::gui
