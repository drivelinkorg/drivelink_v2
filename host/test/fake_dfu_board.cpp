#include "fake_dfu_board.hpp"

#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>

#include "fake_dfu.hpp"

namespace fake_dfu {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

Data readAll(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
void writeAll(const fs::path &path, const Data &bytes)
{
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// The board between two runs. In board.json: `chip` (h723, f411), `serial`, `in_loader`, and for a test `text` and `rom_id` of another
// chip, `appears_after` (asked so often, it is in its loader), `cut_after` (requests until its cable is pulled), `driver` (`ready`,
// `missing`, or `declined`: missing, and the administrator prompt is declined), `silent`, `confirm_fails` (so often).
class StoredBoard final : public DfuBus, public RunningBoards, public DfuDriver
{
  public:
    explicit StoredBoard(fs::path folder) : m_folder(std::move(folder))
    {
        std::ifstream file(m_folder / "board.json");
        if (!file) {
            return;
        }
        m_state = Json::parse(file);
        m_board.emplace(m_state.at("chip") == "h723" ? kH723 : kF411);
        auto &board = *m_board;
        board.serial = m_state.at("serial");
        board.text = m_state.value("text", board.text);
        board.rom_id = m_state.value("rom_id", *board.rom_id);
        board.silent = m_state.value("silent", false);
        board.lose_after = m_state.value("cut_after", -1);
        board.confirm_fails = m_state.value("confirm_fails", 0);
        board.in_loader = m_state.at("in_loader");
        if (fs::exists(m_folder / "flash.bin")) {
            board.flash = readAll(m_folder / "flash.bin");
            board.nor = readAll(m_folder / "nor.bin");
        }
        if (!board.in_loader) {
            board.reset();
        }
    }
    ~StoredBoard() override
    {
        if (!m_board) {
            return;
        }
        writeAll(m_folder / "flash.bin", m_board->flash);
        writeAll(m_folder / "nor.bin", m_board->nor);
        m_state["in_loader"] = m_board->in_loader;
        m_state["erased"] = m_board->erased.size();
        m_state["running"] = m_board->running.value_or("");
        m_state.erase("cut_after");
        std::ofstream(m_folder / "board.json") << m_state.dump();
    }

    std::vector<DfuBoard> list() const override
    {
        if (!m_board) {
            return {};
        }
        if (const int left = m_state.value("appears_after", 0); left > 0) {
            m_state["appears_after"] = left - 1;
            if (left == 1) {
                m_board->enter();
            }
        }
        auto found = m_board->list();
        if (!found.empty() && m_state.value("driver", "ready") != "ready") {
            found[0] = {m_board->serial, {}, 0, "it has no driver that DriveLink can use", true};
        }
        return found;
    }
    std::unique_ptr<DfuPort> open(const std::string &serial) const override { return m_board->open(serial); }

    std::optional<std::string> build(const DfuChip &chip, const std::string &serial, const Link &link) const override
    {
        return m_board->build(chip, serial, link);
    }
    // vdev stands for the firmware that runs: it takes the command and ends.
    std::string enterLoader(const std::string &serial, const Link &link) const override
    {
        if (!link.endpoint.starts_with("tcp://")) {
            return m_board->enterLoader(serial, link);
        }
        auto entered = connectedBoards().enterLoader(serial, link);
        if (m_board) {
            m_board->enter();
        }
        return entered;
    }
    void confirm(const std::string &serial, const Link &link) const override { m_board->confirm(serial, link); }

    bool mayBeNeeded() const override { return true; }
    void give(const std::string & /*serial*/, const CancelCheck & /*cancelled*/) const override
    {
        if (m_state.at("driver") == "declined") {
            throw UpdateError(Code::Driver, "the administrator prompt was declined, so the board has no driver");
        }
        m_state["driver"] = "ready";
    }

  private:
    fs::path m_folder;
    mutable Json m_state;
    mutable std::optional<FakeStm32> m_board;
};
} // namespace

std::unique_ptr<const UpdateMethod> methodFor(const fs::path &folder, std::chrono::seconds patience)
{
    static const StoredBoard board(folder);
    using std::chrono::milliseconds;
    return dfuMethod(board, board, board, {.loader = milliseconds(500), .settle = milliseconds(50), .answer = milliseconds(500), .journal = milliseconds(0), .pause = milliseconds(10),
                                           .patience = patience, .tcp = true});
}
} // namespace fake_dfu
