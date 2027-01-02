#pragma once
#include "drivelink/protocol/ota_image.hpp"
#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

inline void sealOtaFixture(std::vector<uint8_t> &bytes,size_t segment_bytes) {
    const size_t end=bytes.size()-32;
    uint8_t checksum=0xef;
    for (size_t i=32;i<32+segment_bytes;++i) { checksum^=bytes[i]; }
    bytes[end-1]=checksum;
    const auto digest=drivelink::protocol::sha256(std::span(bytes).first(end));
    std::copy(digest.begin(),digest.end(),bytes.begin()+end);
}

// The S3 devkit's hwcaps table hash (hwcaps/include/drivelink/hwcaps/gen/boards.hpp),
// which a native core reports; it changes whenever the hwcaps registry, the MCU's
// table or the board does, and host/test/test_ota.cpp checks it against the
// generated value.
inline constexpr uint32_t kOtaFixtureHwcapsHash=0x4FCF3050U;

// Structurally valid unsigned app for native simulation; contains no executable
// firmware and must never be flashed. Real hardware uses an IDF-built .bin.
inline std::vector<uint8_t> otaFixture(size_t data_bytes=4096,uint8_t seed=1,
                                       uint16_t board_id=1,uint32_t hwcaps_hash=kOtaFixtureHwcapsHash,
                                       std::string_view image="esp32s3",
                                       std::string_view version="native-candidate") {
    namespace p=drivelink::protocol;
    data_bytes=std::max<size_t>(256+p::kAppDescriptorBytes,(data_bytes+3)&~size_t(3));
    const size_t end=(32+data_bytes+16)&~size_t(15);
    std::vector<uint8_t> bytes(end+32,0);
    bytes[0]=0xe9;bytes[1]=1;bytes[12]=9;bytes[23]=1;
    drivelink::protocol::wire::Writer w(bytes.data()+24,8);w.appendU32Le(0x3c000020);w.appendU32Le(static_cast<uint32_t>(data_bytes));
    drivelink::protocol::wire::Writer d(bytes.data()+32,256);d.appendU32Le(0xabcd5432);
    std::copy(version.begin(),version.end(),bytes.begin()+48);
    for (size_t i=0;i<32;++i) { bytes[32+144+i]=static_cast<uint8_t>(seed+i); }
    p::wire::Writer descriptor(bytes.data()+288,p::kAppDescriptorBytes);
    descriptor.appendBytes(p::kAppMagic.data(),p::kAppMagic.size());
    descriptor.appendU8(p::kAppDescriptorVersion);descriptor.appendU8(1);
    descriptor.appendU16Le(board_id);descriptor.appendU32Le(hwcaps_hash);
    descriptor.appendBytes(bytes.data()+48,32);
    descriptor.appendBytes(bytes.data()+176,8);
    descriptor.appendBytes(bytes.data()+176,32);
    descriptor.appendBytes(reinterpret_cast<const uint8_t *>(image.data()),image.size());
    for (size_t i=288+p::kAppDescriptorBytes;i<32+data_bytes;++i) { bytes[i]=static_cast<uint8_t>(i+seed); }
    sealOtaFixture(bytes,data_bytes);
    return bytes;
}

// An STM32H723 app as the loader expects it: a raw binary that starts with the
// vector table and carries the app descriptor in its first 4 KiB. No ESP header,
// so only the descriptor identifies it. Never to be flashed, like otaFixture().
inline std::vector<uint8_t> h723OtaFixture(uint16_t board_id,uint32_t hwcaps_hash,size_t size=8192,uint8_t seed=11,
                                           std::string_view version_text="0.3.2-h723") {
    namespace p=drivelink::protocol;
    std::vector<uint8_t> bytes(size);
    for (size_t i=0;i<size;++i) { bytes[i]=static_cast<uint8_t>((i*7+seed)&0x7f); }
    p::wire::Writer vectors(bytes.data(),8);vectors.appendU32Le(0x24050000);vectors.appendU32Le(0x08020199);
    p::wire::Writer d(bytes.data()+716,p::kAppDescriptorBytes);
    d.appendBytes(p::kAppMagic.data(),p::kAppMagic.size());d.appendU8(p::kAppDescriptorVersion);d.appendU8(3);
    d.appendU16Le(board_id);d.appendU32Le(hwcaps_hash);
    std::array<uint8_t,32> version{};std::copy(version_text.begin(),version_text.end(),version.begin());d.appendBytes(version.data(),version.size());
    std::array<uint8_t,32> elf{};for (size_t i=0;i<elf.size();++i) { elf[i]=static_cast<uint8_t>(seed+i); }
    d.appendBytes(elf.data(),8);d.appendBytes(elf.data(),elf.size());
    std::array<uint8_t,16> image{};std::copy_n("stm32h723",9,image.data());d.appendBytes(image.data(),image.size());
    return bytes;
}

inline std::vector<uint8_t> otaFormat1Fixture() {
    namespace p=drivelink::protocol;
    constexpr size_t data_bytes=4096, descriptor_offset=288, descriptor_bytes=88;
    auto bytes=otaFixture(data_bytes);
    bytes[descriptor_offset+p::kAppMagic.size()]=1;
    // The old descriptor ends after the ELF digest. Replace the image-name
    // field with ordinary segment data and preserve the ESP image checksums.
    for (size_t i=descriptor_offset+descriptor_bytes;i<32+data_bytes;++i) {
        bytes[i]=static_cast<uint8_t>(i+1);
    }
    sealOtaFixture(bytes,data_bytes);
    return bytes;
}
