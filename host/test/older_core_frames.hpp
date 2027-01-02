#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Payloads that the released firmware of older core versions sent, recorded in QEMU
// (docs/qemu.md). They are evidence, so they never change: a new version adds its own
// namespace (protocol/CLAUDE.md).
namespace older_core_frames
{
// v0.3.2, drivelink-firmware-0.3.2.zip, in QEMU, which has no factory MAC.
namespace v12
{
inline constexpr const char *kInfoFactory = // GET_INFO with the factory layout, nothing saved
    "0c0c010100000c0500302e332e32100031326237636137666435343935396665958a0072000040000004020002000700"
    "636f6e74726f6ce80300000101060073656e736f7264000000000000000000000000000000";
inline constexpr const char *kInfoSaved = // the same after SAVE and a restart
    "0c23010100000c0500302e332e32100031326237636137666435343935396665958a0072000040000004020402000700"
    "636f6e74726f6ce80300000101060073656e736f726400000000000000000000064b6565704d6500000000";
inline constexpr const char *kRefusal = // a request of another core version
    "0c00ffff010a";
inline constexpr const char *kDisarm = // DISARM
    "0c0f01030000";
inline constexpr const char *kReboot = // REBOOT
    "0c2101080000";
inline constexpr const char *kRebootToLoader = // REBOOT_TO_LOADER, which v12 does not have
    "0c10010c0109";
inline constexpr const char *kStatusIdle = // OTA STATUS
    "0c1109060000000000000000000000000000000040000002040000000000000000000000000000000000000000000000"
    "000000000000000000000000000012b7ca7fd54959fe602d061c090b12fdf3646420ab71ff513723cc8f75aaa7aa";
inline constexpr const char *kBegin = // BEGIN
    "0c130901000000000000";
inline constexpr const char *kWrite = // the first 512 bytes
    "0c150902000000020000";
inline constexpr const char *kWriteGap = // WRITE at a wrong offset
    "0c140902013100000000";
inline constexpr const char *kStatusReceiving = // after the first 512 of 1024 bytes
    "0c16090600000100000000040000000200000000400000020400000000009a6eb26cf38e8fa8f9b0d98d0073c6552850"
    "2906d99b649e4d6adf294867a89412b7ca7fd54959fe602d061c090b12fdf3646420ab71ff513723cc8f75aaa7aa";
inline constexpr const char *kFinishShort = // FINISH without all bytes
    "0c170903012e";
inline constexpr const char *kFinishBackend = // FINISH of something that is no image
    "0c1909030934";
inline constexpr const char *kStatusError = // after that
    "0c1a090600000300000000040000000400000000400000020403150000059a6eb26cf38e8fa8f9b0d98d0073c6552850"
    "2906d99b649e4d6adf294867a89412b7ca7fd54959fe602d061c090b12fdf3646420ab71ff513723cc8f75aaa7aa";
inline constexpr const char *kAbort = // ABORT
    "0c1b09040000";
inline constexpr const char *kBoot = // Boot, in diag v3
    "0300000400252a23000000000003020000";
inline constexpr const char *kStatusStream = // the status stream
    "0c00070033f72d00000000000000001e0b020007000000010000000000";
} // namespace v12
inline std::vector<uint8_t> frame(std::string_view hex)
{
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        bytes.push_back(static_cast<uint8_t>(std::stoul(std::string(hex.substr(i, 2)), nullptr, 16)));
    }
    return bytes;
}
// The body of an accepted reply.
inline std::vector<uint8_t> body(std::string_view hex)
{
    return frame(hex.substr(2 * 6));
}
} // namespace older_core_frames
