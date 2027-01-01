#include "kv_region.hpp"

#include <algorithm>
#include <memory>
#include <vector>

#include "core/link_settings.hpp"
#include "core_os/kv_store.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "lfs_kv.hpp"

namespace {

using core_os::littlefs::LfsKv;

std::vector<uint8_t> &bytes()
{
    static std::vector<uint8_t> all(core_os::littlefs::kBlockSize * core_os::littlefs::kBlockCount, 0xffU);
    return all;
}

int readBytes(void *, uint32_t offset, std::span<uint8_t> out, bool)
{
    std::copy_n(bytes().begin() + offset, out.size(), out.begin());
    return 0;
}

int programBytes(void *, uint32_t offset, std::span<const uint8_t> in)
{
    for (const uint8_t byte : in) {
        bytes()[offset++] &= byte; // the NOR's program only clears bits
    }
    return 0;
}

int eraseBlock(void *, uint32_t offset)
{
    std::fill_n(bytes().begin() + offset, core_os::littlefs::kBlockSize, 0xffU);
    return 0;
}

std::unique_ptr<LfsKv> &fileSystem()
{
    static std::unique_ptr<LfsKv> fs;
    return fs;
}

} // namespace

namespace core_os {

KvStore::KvStore() = default;
KvStore::~KvStore() = default;

Err KvStore::get(const char *ns, const char *key, void *buf, size_t &len)
{
    return fileSystem()->get(ns, key, buf, len);
}

Err KvStore::set(const char *ns, const char *key, const void *data, size_t len)
{
    return fileSystem()->set(ns, key, data, len);
}

} // namespace core_os

namespace h723_kv_seed {

std::span<uint8_t> region() { return bytes(); }

bool mount()
{
    fileSystem() = std::make_unique<LfsKv>(core_os::littlefs::BlockDevice{nullptr, readBytes, programBytes, eraseBlock});
    return fileSystem()->init(false).error == 0;
}

bool seed()
{
    std::ranges::fill(bytes(), uint8_t{0xff});
    fileSystem() = std::make_unique<LfsKv>(core_os::littlefs::BlockDevice{nullptr, readBytes, programBytes, eraseBlock});
    if (fileSystem()->init().error != 0) {
        return false;
    }
    const auto &board = drivelink::hwcaps::kBoardWeactMiniStm32h723;
    core_os::KvStore store;
    auto records = core::linkstore::load(store, board);
    core::LinkSettings link = core::factoryLink(board);
    link.transport = drivelink::hwcaps::LinkTransport::Uart;
    return core::linkValid(link, board) && core::linkstore::writeConfirmed(store, records, link) == core_os::kOk;
}

} // namespace h723_kv_seed
