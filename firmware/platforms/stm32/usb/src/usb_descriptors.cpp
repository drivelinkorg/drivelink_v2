// The USB descriptors of an STM32 target's CDC device: one CDC ACM
// interface, the manufacturer "DriveLink", the target's product string and
// VID/PID from its config/usb_identity.h (DRIVELINK_USB_VID,
// DRIVELINK_USB_PID, DRIVELINK_USB_PRODUCT), and the device ID in hex as the
// serial number.

#include "tusb.h"

#include <array>
#include <span>
#include <string_view>

#include "core_os/device_identity.hpp"
#include "stm32_usb/string_descriptor.hpp"
#include "usb_identity.h"

namespace {

constexpr std::string_view kManufacturer = "DriveLink";
constexpr std::string_view kProduct = DRIVELINK_USB_PRODUCT;

static_assert(TUSB_DESC_STRING == stm32_usb::kUsbDescStringType);
static_assert(kManufacturer.size() <= stm32_usb::kMaxUsbStringChars,
              "manufacturer string exceeds USB string descriptor buffer");
static_assert(kProduct.size() <= stm32_usb::kMaxUsbStringChars,
              "DRIVELINK_USB_PRODUCT exceeds USB string descriptor buffer");

constexpr tusb_desc_device_t kDevice{
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = DRIVELINK_USB_VID,
    .idProduct = DRIVELINK_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

constexpr uint8_t kConfig[]{
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(0, 0, 0x81, 8, 0x02, 0x82, 64),
};
std::array<uint16_t, stm32_usb::kMaxUsbStringChars + 1u> string_desc{};

} // namespace

extern "C" const uint8_t* tud_descriptor_device_cb()
{
    return reinterpret_cast<const uint8_t*>(&kDevice);
}

extern "C" const uint8_t* tud_descriptor_configuration_cb(uint8_t index)
{
    return index == 0 ? kConfig : nullptr;
}

extern "C" const uint16_t* tud_descriptor_string_cb(uint8_t index, uint16_t language)
{
    if (index == 0) {
        return stm32_usb::encodeLangIdDescriptor(string_desc, 0x0409u);
    }
    if (language != 0x0409u) {
        return nullptr;
    }
    if (index == 1 || index == 2) {
        return stm32_usb::encodeAsciiStringDescriptor(string_desc, index == 1 ? kManufacturer : kProduct);
    }
    if (index == 3) {
        const auto& identity = core_os::deviceIdentity();
        const auto id_bytes = std::span<const uint8_t>(identity.id.data(),
                                                       std::min<std::size_t>(identity.id_size, identity.id.size()));
        return stm32_usb::encodeHexStringDescriptor(string_desc, id_bytes);
    }
    return nullptr;
}
