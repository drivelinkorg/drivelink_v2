#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace stm32_boot {

// The loader descriptor: 12 bytes the loader keeps at a fixed offset in its
// own flash sector, so that the app it launches, and the bench tools over ROM
// DFU, can tell which loader-app boot contract (the boot ABI) it follows.
//
//   0..7   magic "DLLOADR\n"
//   8      format: 1 now; a later format keeps bytes 0 to 9 as they are
//   9      boot ABI, 1 or more
//   10..11 zero in format 1; a later format may use them
//
// An app reads only the magic, a nonzero format and the boot ABI, so a newer
// loader with a later format still runs it. A loader from before the
// descriptor has code at that offset, so it reads as boot ABI 0: older than
// every app.
inline constexpr std::array<uint8_t, 8> kLoaderMagic{'D', 'L', 'L', 'O', 'A', 'D', 'R', '\n'};
inline constexpr uint8_t kLoaderDescriptorFormat = 1u;
inline constexpr size_t kLoaderDescriptorBytes = 12u;
using LoaderDescriptorBytes = std::array<uint8_t, kLoaderDescriptorBytes>;

constexpr LoaderDescriptorBytes makeLoaderDescriptor(uint8_t boot_abi) {
    LoaderDescriptorBytes bytes{};
    for (size_t i = 0; i < kLoaderMagic.size(); ++i) {
        bytes[i] = kLoaderMagic[i];
    }
    bytes[8] = kLoaderDescriptorFormat;
    bytes[9] = boot_abi;
    return bytes;
}

/// The boot ABI the descriptor bytes declare; 0 when they hold no descriptor.
constexpr uint8_t loaderBootAbi(std::span<const uint8_t, kLoaderDescriptorBytes> bytes) {
    for (size_t i = 0; i < kLoaderMagic.size(); ++i) {
        if (bytes[i] != kLoaderMagic[i]) {
            return 0u;
        }
    }
    if (bytes[8] == 0u) {
        return 0u;
    }
    return bytes[9];
}

/// Whether an app that needs boot ABI `required` may run under the loader
/// whose descriptor bytes these are. A newer loader keeps the older contracts.
constexpr bool loaderSupports(std::span<const uint8_t, kLoaderDescriptorBytes> bytes, uint8_t required) {
    const uint8_t abi = loaderBootAbi(bytes);
    return abi != 0u && abi >= required;
}

}  // namespace stm32_boot
