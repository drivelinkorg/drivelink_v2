#include "drivelink/update/kept_plan.hpp"

#include "drivelink/update/dfu.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"
#include "json.hpp"

namespace drivelink::update {
namespace {
constexpr size_t kMaxBytes = 4096;
constexpr size_t kIdLength = 12;
} // namespace

std::string boardId(std::string_view text)
{
    std::string id;
    for (const char c : text) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
            id += c;
        } else if (c >= 'A' && c <= 'F') {
            id += static_cast<char>(c - 'A' + 'a');
        } else if (c != ':' && c != '-') {
            return {};
        }
    }
    return id.size() == kIdLength ? id : std::string();
}

std::string boardIdOf(const protocol::DeviceId &device)
{
    const auto serial = dfuSerial(device); // of an STM32 alone
    return serial.empty() ? hex(device) : boardId(serial);
}

std::filesystem::path KeptPlans::pathOf(const std::string &board) const
{
    if (boardId(board) != board || board.empty()) {
        throw UpdateError(Code::Storage, "not the ID of a board: " + board);
    }
    return m_folder / (board + ".json");
}

void KeptPlans::keep(const KeptPlan &plan) const
{
    makeFolder(m_folder);
    writeText(pathOf(plan.board), Json{{"board", plan.board}, {"image", plan.image}, {"version", plan.version},
                                       {"from_file", plan.from_file}, {"erase_all", plan.erase_all}}
                                      .dump());
}

std::optional<KeptPlan> KeptPlans::find(const std::string &board) const
{
    try {
        const auto text = readText(pathOf(board), kMaxBytes);
        const auto json = text ? parseJson(*text) : std::nullopt;
        if (!json || !json->is_object()) {
            return std::nullopt;
        }
        KeptPlan plan{json->at("board").get<std::string>(), json->at("image").get<std::string>(), json->at("version").get<std::string>(),
                      json->at("from_file").get<bool>(), json->at("erase_all").get<bool>()};
        return plan.board == board && !plan.image.empty() && !plan.version.empty() ? std::optional(plan) : std::nullopt;
    } catch (const Json::exception &) {
        return std::nullopt;
    } catch (const UpdateError &) {
        return std::nullopt;
    }
}

void KeptPlans::drop(const std::string &board) const noexcept
{
    try {
        std::error_code ignored;
        std::filesystem::remove(pathOf(board), ignored);
    } catch (...) { // it is only a help
        return;
    }
}
} // namespace drivelink::update
