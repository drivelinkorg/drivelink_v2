# Bind the cached binary to its build mode so --no-build catches copied
# or stale app binaries even if the CMake cache itself looks correct.
file(SHA256 "${IMAGE}" image_sha256)
file(WRITE "${IMAGE}.mode" "${MODE}\n${image_sha256}\n")
