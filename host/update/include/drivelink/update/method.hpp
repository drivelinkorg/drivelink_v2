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
};
struct Job
{
    const Item &item;
    const FirmwarePackage &firmware; // the files of `item`, checked
    const Link &link;
    std::function<void(const MethodProgress &)> progress{};
    CancelCheck cancelled{};
};
// A board that is ready for a method without a main's link, such as one in its ROM loader.
struct FoundBoard
{
    Method method = Method::SerialRom;
    std::string port, text; // how to reach it, and what is known of it
};

class UpdateMethod
{
  public:
    UpdateMethod() = default;
    UpdateMethod(const UpdateMethod &) = delete;
    UpdateMethod &operator=(const UpdateMethod &) = delete;
    virtual ~UpdateMethod() = default;

    virtual Method id() const = 0;
    // Boards that only this way can reach. None for the ways over a link.
    virtual std::vector<FoundBoard> find() const { return {}; }
    // What it does to the controller of `item`, and what that erases. Pure.
    virtual Step plan(const Item &item) const = 0;
    // Writes the firmware and waits until the controller runs it. Returns what was verified, as a sentence. A cancelled
    // job leaves the controller as afterFailure() says. Throws UpdateError or Error.
    virtual std::string run(const Job &job) const = 0;
    // What the controller runs after a failure, and what the user does then.
    virtual std::string afterFailure(const Item &item) const = 0;
};
// Those of this build. A new way is added here and nowhere else.
Methods methods();
const UpdateMethod *methodOf(Methods among, Method id); // or nullptr
} // namespace drivelink::update
