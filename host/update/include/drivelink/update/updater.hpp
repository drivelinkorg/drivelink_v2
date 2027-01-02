#pragma once
#include "drivelink/update/cache.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/kept_plan.hpp"
#include "drivelink/update/method.hpp"

// The whole way from a channel to a device that runs its firmware. The app, the CLI and the agent use this.
namespace drivelink::update {
// Where lists and files come from.
struct Source
{
    Keys keys = builtInKeys();
    HttpOptions http{};
    std::function<std::string(Channel)> address = indexAddress;
    // Where a file is instead of at its address in the index, for a test's server without a certificate. No shipped
    // program sets it. The file's size and SHA-256 are checked all the same.
    std::function<std::string(const std::string &url)> moved{};
};
struct Listing
{
    Index index;
    std::string offline; // why this is the kept list and not the newest one; empty for the newest
};

struct RunOptions
{
    std::filesystem::path backup_file; // empty: a new name in the folder for backups
    // `step` is an index of Plan::steps.
    std::function<void(size_t step, const MethodProgress &)> progress{};
    CancelCheck cancelled{};
};
struct StepResult
{
    size_t step = 0;
    std::string verified; // a sentence
};
struct RunFailure
{
    size_t step = 0;
    std::exception_ptr error; // an UpdateError or an Error
    std::string next;         // what the user does now
};
struct RunResult
{
    std::vector<StepResult> done;
    std::filesystem::path backup; // empty for none
    std::optional<RunFailure> failure;
};

class Updater
{
  public:
    Updater(InstalledApp app, Source source = {}, Folders folders = userFolders(), Methods methods = update::methods());

    // The newest list, or the kept one when the network or the website fails. Throws UpdateError: NoVersion for a channel
    // that has none yet, and every refusal of a wrong list.
    Listing list(Channel channel, const CancelCheck &cancelled = {}) const;
    Plan plan(const Device &device, const Request &request, const Index *index) const;
    // Looks at the board on a serial port, which resets it: only when the user asked for this port. Throws UpdateError: Port,
    // NoBoard, OtherChip, Secured, Flash or Cancelled.
    FoundBoard look(const std::string &port, const MethodReport &progress = {}, const CancelCheck &cancelled = {}) const;
    // What began on this board and didn't end well.
    std::optional<KeptPlan> kept(const std::string &board) const { return m_kept.find(board); }
    // For a board without a link; see update::planBoard(). Uses what is kept for it. `id` stands for a board that wasn't
    // looked at, and may be empty.
    Plan planBoard(const std::string &port, const FoundBoard *board, const std::string &id, const Request &request, const Index *index) const;
    // The firmware of every item, downloaded where needed and checked. Throws UpdateError. Server with the status 404
    // means that the list is old (see listIsOld()): get it again and plan again.
    std::vector<FirmwarePackage> load(const Plan &plan, const RunOptions &options) const;
    // Every step, the backup included. Stops at the first failure and says in the result what happened. Throws only when
    // nothing was changed: UpdateError(Refused, NeedsFirst, Armed or OtherDevice), and Error for a device that doesn't
    // answer. Nothing else may use the device's port meanwhile. For a plan of planBoard(), `link` is its serial port. An
    // installation over a cable that doesn't end well is kept for its board.
    RunResult run(const Plan &plan, const std::vector<FirmwarePackage> &firmware, const Link &link,
                  const RunOptions &options) const;

    const InstalledApp &app() const { return m_app; }
    const Cache &cache() const { return m_cache; }
    Methods methods() const { return m_methods; }

  private:
    void check(const Plan &plan, const Device &device) const;
    void prepare(const Plan &plan, const Link &link, const RunOptions &options, RunResult &result) const;

    InstalledApp m_app;
    Source m_source;
    Folders m_folders;
    Methods m_methods;
    ChannelStore m_channels;
    KeptPlans m_kept;
    Cache m_cache;
};
// A Main build that left the list is deleted, so a download from an old list answers 404.
bool listIsOld(const UpdateError &error);
} // namespace drivelink::update
