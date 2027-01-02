#pragma once
#include "drivelink/update/device.hpp"
#include "drivelink/update/package.hpp"
#include <map>
#include <memory>
#include <span>

// What to install on a device, and the steps in their order (distribution/design.md, §7). Pure.
namespace drivelink::update {
class UpdateMethod;
using Methods = std::span<const std::unique_ptr<const UpdateMethod>>;

// What the user asked for.
struct Request
{
    std::string version; // of the index; empty for the newest that fits (distribution/D-DU4b-3)
    // Files of the user in place of packages of the index. With a file for the main, the auxes need theirs too.
    std::shared_ptr<const FirmwarePackage> main_file{};
    std::map<uint8_t, std::shared_ptr<const FirmwarePackage>> aux_files{}; // by instance
    bool main_only = false;           // leaves the auxes, also when that blocks ARM (distribution/D-DU4b-2)
    bool reinstall = false;           // also what has the version already
    bool allow_core_mismatch = false; // distribution/D-15
    bool backup = true;               // distribution/D-33
    std::optional<uint8_t> recover{}; // this aux alone: its bootloader, then its app
};

// One controller's firmware.
struct Item
{
    std::optional<uint8_t> aux; // the instance; none for the main
    std::string label;          // of the aux
    Candidate firmware;
    std::optional<Download> download;            // from an index
    std::shared_ptr<const FirmwarePackage> file; // from the user
};

enum class StepKind
{
    // The user's, in this order
    UpdateApp,
    RestartAgent,
    UpdateLoader,
    UpdateMain,
    UpdateAux,
    UseCable, // no method of this program can do it
    // The program's
    Download,
    Backup,
    Install,
};
const char *stepName(StepKind kind) noexcept; // `update_app`, ...
struct Step
{
    StepKind kind = StepKind::Install;
    std::string text;              // one or two sentences for the user
    std::string erases{};          // what is lost by it; empty for nothing
    std::string command{};         // what the user runs on the robot
    std::optional<Method> method{}; // of Install
    std::optional<size_t> item{};  // of Install, and of a user's step about an aux that is part of the plan
    std::optional<uint8_t> aux{};
    bool byUser() const { return kind < StepKind::Download; }
};

struct Plan
{
    std::string version; // the one that was chosen; empty for files alone
    std::vector<Item> items;
    Assessment assessment;
    std::vector<Step> steps;        // those of the user first; none when it is refused, or nothing is left to do
    std::vector<std::string> notes; // besides the assessment's
    protocol::DeviceId device{};    // it is made for this device
    bool backup = false;

    bool refused() const { return assessment.verdict == Verdict::Refused; }
    bool upToDate() const { return items.empty() && steps.empty(); }
    const Step *usersStep() const; // the first that the user has to do before the rest, or nullptr
    bool usesFiles() const;        // a file that isn't from DriveLink's list: needs an extra yes (distribution/D-11)
};

// `index` may be null for files alone. Throws UpdateError(NoVersion) when it doesn't have what is asked for.
Plan makePlan(const InstalledApp &app, const Device &device, const Request &request, const Index *index, Methods methods);
// Downloads these packages of a version, or of the newest without one, for no device in particular. Throws
// UpdateError(NoVersion).
Plan planDownload(const Index &index, const std::string &version, const std::vector<std::string> &images);
// For a device that can't be reached, because its agent has another version.
Plan planForAgent(const InstalledApp &app, const InstalledAgent &agent);
} // namespace drivelink::update
