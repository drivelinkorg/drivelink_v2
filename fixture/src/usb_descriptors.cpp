#include "tusb.h"

#include "pico/unique_id.h"

#include <cstring>

namespace {

// Interim development VID:PID (multi_controller/D-75), distinct from STM32H723 (1209:0010).
inline constexpr uint16_t kUsbVid = 0x1209;
inline constexpr uint16_t kUsbPid = 0x0011;
inline constexpr uint16_t kUsbBcd = 0x0100;

enum {
    kItfNumCdc = 0,
    kItfNumCdcData = 1,
    kItfNumTotal = 2,
};

inline constexpr uint8_t kEpNumCdcNotif = 0x81;
inline constexpr uint8_t kEpNumCdcOut = 0x02;
inline constexpr uint8_t kEpNumCdcIn = 0x82;
inline constexpr size_t kConfigTotalLen = TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN;

const tusb_desc_device_t kDeviceDesc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = kUsbVid,
    .idProduct = kUsbPid,
    .bcdDevice = kUsbBcd,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

const uint8_t kConfigDesc[] = {
    TUD_CONFIG_DESCRIPTOR(1, kItfNumTotal, 0, kConfigTotalLen, 0x00, 100),
    TUD_CDC_DESCRIPTOR(kItfNumCdc, 4, kEpNumCdcNotif, 8, kEpNumCdcOut, kEpNumCdcIn, 64),
};

const char *const kStringDescArr[] = {
    nullptr,                            // 0: supported language
    "DriveLink",                        // 1: Manufacturer
    "DriveLink HIL Fixture (RP2350)",   // 2: Product
    nullptr,                            // 3: Serial (filled dynamically from unique board ID)
    "DriveLink Fixture CDC",            // 4: CDC Interface
};

uint16_t g_desc_str[32];
char g_serial_hex[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];

} // namespace

extern "C" const uint8_t *tud_descriptor_device_cb(void)
{
    return reinterpret_cast<const uint8_t *>(&kDeviceDesc);
}

extern "C" const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return kConfigDesc;
}

extern "C" const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    size_t char_count = 0;

    if (index == 0) {
        g_desc_str[1] = 0x0409;
        char_count = 1;
    } else {
        const char *str = nullptr;
        if (index == 3) {
            pico_get_unique_board_id_string(g_serial_hex, sizeof(g_serial_hex));
            str = g_serial_hex;
        } else if (index < sizeof(kStringDescArr) / sizeof(kStringDescArr[0])) {
            str = kStringDescArr[index];
        } else {
            return nullptr;
        }

        if (!str) {
            return nullptr;
        }
        char_count = std::strlen(str);
        if (char_count > 31) {
            char_count = 31;
        }
        for (size_t i = 0; i < char_count; ++i) {
            g_desc_str[1 + i] = static_cast<uint16_t>(static_cast<uint8_t>(str[i]));
        }
    }

    g_desc_str[0] = static_cast<uint16_t>((TUSB_DESC_STRING << 8U) | (2U * char_count + 2U));
    return g_desc_str;
}
