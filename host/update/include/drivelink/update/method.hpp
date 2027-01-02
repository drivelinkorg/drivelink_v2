#pragma once
#include "drivelink/ota.hpp"
#include "drivelink/update/http.hpp"
#include "drivelink/update/plan.hpp"

// How firmware gets onto a controller (distribution/design.md, §10). Every way reports the same.
namespace drivelink::update {
struct Link // to a main controller, also through an agent
{
    std::string endpoint;
    SessionOptions options{};
};
struct MethodProgress
{
    std::string phase; // a fixed word: `write`, `erase`, `verify`, ...
    uint64_t done = 0, size = 0;
    std::string ask{}; // what the user has to do now, in sentences; empty for nothing. It waits for that.
};
using MethodReport = std::function<void(const MethodProgress &)>;
// A way to a board on a cable, through the loader in its ROM.
constexpr bool overCable(Method method) { return method == Method::SerialRom || method == Method::Dfu; }
struct Job
{
    const Item &item;
    const FirmwarePackage &firmware; // the files of `item`, checked
    const Link &link;
    MethodReport progress{};
    CancelCheck cancelled{};
    // Called by a cable method with its FoundBoard::id: right before the first change to the board, if it has anything to
    // change, and when everything is on the board and checked. Whether the firmware answers comes later. Both again when it
    // has to write once more.
    std::function<void(const std::string &board)> changes{}, complete{};
};

class UpdateMethod
{
  public:
    UpdateMethod() = default;
    UpdateMethod(const UpdateMethod &) = delete;
    UpdateMethod &operator=(const UpdateMethod &) = delete;
    virtual ~UpdateMethod() = default;

    virtual Method id() const = 0;
    // Boards in their loader that show by themselves, without a reset. None for the ways over a link.
    virtual std::vector<FoundBoard> find() const { return {}; }
    // Whether it can work with what is at this endpoint. The ways over a link take every one.
    virtual bool takes(std::string_view) const { return true; }
    // Whether it can install on a main that answers at this endpoint.
    virtual bool takesDevice(std::string_view endpoint) const { return takes(endpoint); }
    // Reads what the board at a port is. It resets one that isn't in its loader, and lets it start again, or sets
    // FoundBoard::in_loader. Only for a board that the user named (distribution/D-DU6-2). With `give_driver` Windows gets a driver
    // for it first, if it needs one. Nothing for a way that has no such boards.
    virtual std::optional<FoundBoard> look(const std::string & /*port*/, bool /*give_driver*/, const MethodReport & /*progress*/,
                                           const CancelCheck & /*cancelled*/) const
    {
        return std::nullopt;
    }
    // What it does to the controller of `item`, and what that erases. Pure.
    virtual Step plan(const Item &item) const = 0;
    // Writes the firmware and waits until the controller runs it. Returns what was verified, as a sentence. A cancelled
    // job leaves the controller as afterFailure() says. Throws UpdateError or Error.
    virtual std::string run(const Job &job) const = 0;
    // What the controller runs after a failure, and what the user does then.
    virtual std::string afterFailure(const Item &item) const = 0;
};
struct MethodSettings
{
    bool tcp = false; // a cable method takes tcp:// too, for an emulator. No shipped program sets it.
    std::chrono::seconds patience{60}; // for the user's hand at a button
};
// Those of this build. A new way is added here and nowhere else. The first one that can do an installation does it.
std::vector<std::unique_ptr<const UpdateMethod>> makeMethods(const MethodSettings &settings);
Methods methods(); // with the settings of every shipped program
const UpdateMethod *methodOf(Methods among, Method id); // or nullptr
} // namespace drivelink::update
