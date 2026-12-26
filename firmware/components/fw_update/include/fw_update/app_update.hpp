#pragma once

#include "drivelink/protocol/sha256.hpp"
#include "fw_update/flash.hpp"
#include "fw_update/journal.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace fw_update {

enum class [[nodiscard]] UpdateStatus : uint8_t {
    Ok = 0,
    Io,            ///< The Store failed a read, program, erase or journal append.
    InvalidState,  ///< Out of order, or an install is already requested.
    InvalidSize,   ///< Zero, too big, or a write past the announced size.
    BadImage,      ///< The read-back differs from what was written, or has no descriptor.
};

/// What the app reports as the OTA slots (multi_controller/D-140): the logical slot is the
/// journal's generation bit.
struct SlotInfo {
    uint8_t running = 0;   ///< The generation that runs now.
    uint8_t selected = 0;  ///< The generation the next boot runs.
    bool pending = false;  ///< The running image is on its unconfirmed trial boot.
    uint32_t capacity = 0; ///< Largest image the loader can install.
};

/// The app's half of the update contract: stream an image into the staging
/// slot, check it, request the install, and confirm the trial boot. The
/// loader's runBoot() does the rest. Pure; the caller serialises it with any
/// other user of the Store.
class AppUpdate {
public:
    AppUpdate(Store& store, const StoreLayout& layout, uint32_t app_capacity)
        : m_store(store), m_layout(layout), m_app_capacity(app_capacity) {}

    UpdateStatus info(SlotInfo& out);
    /// Starts a new upload of `size` bytes. Staging sectors are erased as
    /// writes reach them.
    UpdateStatus begin(uint32_t size);
    /// Appends the next bytes of the upload.
    UpdateStatus write(std::span<const uint8_t> bytes);
    /// Reads back staged bytes (below what was written).
    UpdateStatus read(uint32_t offset, std::span<uint8_t> out);
    /// Reads the whole upload back from the Store and checks it against what
    /// was written (SHA-256) and for an app descriptor.
    UpdateStatus finish();
    /// Records InstallRequested for the finished upload. The loader installs
    /// it at the next boot.
    UpdateStatus select();
    /// Drops an upload that is not selected.
    UpdateStatus abort();
    /// Keeps the trial image (no-op when nothing is pending).
    UpdateStatus confirm();

    /// The running image is on its trial boot. False with Io when the
    /// journal cannot be read.
    static UpdateStatus unconfirmed(Store& store, const StoreLayout& layout, bool& out);

    uint32_t capacity() const;

private:
    UpdateStatus load(Journal& journal);

    Store& m_store;
    StoreLayout m_layout;
    uint32_t m_app_capacity;
    bool m_open = false;
    bool m_finished = false;
    uint32_t m_size = 0;
    uint32_t m_written = 0;
    uint32_t m_erased = 0;  ///< Bytes of staging erased since begin().
    drivelink::protocol::Sha256 m_sha;
    Sha256Digest m_written_sha{};
    ImageInfo m_staged;
    std::array<uint8_t, Store::kPageSize> m_page{};
};

}  // namespace fw_update
