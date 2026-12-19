#pragma once

// Bounds-checked USB UTF-16LE string descriptor builders shared by every STM32
// target (usb_descriptors.cpp) and tested natively without TinyUSB or CMSIS.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace stm32_usb {

/// USB string descriptor bDescriptorType (USB 2.0 Table 9-5).
inline constexpr uint8_t kUsbDescStringType = 0x03u;

/// Maximum characters encoded into a string descriptor buffer (64 uint16_t
/// words = 128 bytes total, well under the 255-byte USB bLength ceiling).
inline constexpr std::size_t kMaxUsbStringChars = 63u;

/// Encodes a single 16-bit language ID (e.g. 0x0409 for en-US) into `dst`.
/// Returns nullptr if `dst` has fewer than 2 words.
inline const uint16_t* encodeLangIdDescriptor(std::span<uint16_t> dst, uint16_t lang_id) noexcept
{
    if (dst.size() < 2u) {
        return nullptr;
    }
    dst[0] = static_cast<uint16_t>((uint16_t{kUsbDescStringType} << 8) | 4u);
    dst[1] = lang_id;
    return dst.data();
}

/// Encodes ASCII `text` into a USB UTF-16LE string descriptor in `dst`,
/// truncating to `dst.size() - 1` characters so writes never exceed `dst`.
inline const uint16_t* encodeAsciiStringDescriptor(std::span<uint16_t> dst, std::string_view text) noexcept
{
    if (dst.empty()) {
        return nullptr;
    }
    const std::size_t max_chars = std::min<std::size_t>(dst.size() - 1u, 126u);
    const std::size_t length = std::min(text.size(), max_chars);
    for (std::size_t i = 0; i < length; ++i) {
        dst[i + 1u] = static_cast<uint8_t>(text[i]);
    }
    dst[0] = static_cast<uint16_t>((uint16_t{kUsbDescStringType} << 8) | static_cast<uint16_t>(2u * (length + 1u)));
    return dst.data();
}

/// Encodes `bytes` as lower-case hexadecimal into a USB UTF-16LE string
/// descriptor in `dst`, stopping at `(dst.size() - 1) / 2` bytes so writes
/// never exceed `dst`.
inline const uint16_t* encodeHexStringDescriptor(std::span<uint16_t> dst, std::span<const uint8_t> bytes) noexcept
{
    if (dst.empty()) {
        return nullptr;
    }
    constexpr std::string_view kDigits = "0123456789abcdef";
    const std::size_t max_chars = std::min<std::size_t>(dst.size() - 1u, 126u);
    const std::size_t max_bytes = max_chars / 2u;
    const std::size_t count = std::min(bytes.size(), max_bytes);
    for (std::size_t i = 0; i < count; ++i) {
        const uint8_t byte = bytes[i];
        dst[2u * i + 1u] = static_cast<uint8_t>(kDigits[byte >> 4]);
        dst[2u * i + 2u] = static_cast<uint8_t>(kDigits[byte & 0x0fu]);
    }
    const std::size_t length = 2u * count;
    dst[0] = static_cast<uint16_t>((uint16_t{kUsbDescStringType} << 8) | static_cast<uint16_t>(2u * (length + 1u)));
    return dst.data();
}

} // namespace stm32_usb
