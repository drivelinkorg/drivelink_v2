#pragma once

#include <filesystem>
#include <fstream>
#include <string>

#include "drivelink/session.hpp"

namespace drivelink {

/// A firmware image file, whole. `what` names it in the errors. The path is
/// UTF-8, as the CLI and GUI pass it: opened as a wide path on Windows, not
/// through the process ANSI code page.
inline Bytes readImageFile(const std::string &utf8_path, uint32_t max_bytes, const std::string &what)
{
    const std::u8string utf8(utf8_path.begin(), utf8_path.end());
    std::ifstream file(std::filesystem::path(utf8), std::ios::binary | std::ios::ate);
    if (!file) {
        throw Error(ErrorKind::Usage, "cannot open " + what);
    }
    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size <= 0 || size > static_cast<std::streamoff>(max_bytes)) {
        throw Error(ErrorKind::Usage, what + " size is out of range");
    }
    Bytes bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size)) {
        throw Error(ErrorKind::Usage, "cannot read " + what);
    }
    return bytes;
}

} // namespace drivelink
