#include "drivelink/update/method.hpp"

#include <algorithm>
#include <stdexcept>

#include "drivelink/aux_update.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/update/error.hpp"
#include "serial_rom.hpp"

namespace drivelink::update {
namespace {

const FileBytes &fileOf(const Job &job, std::string_view role)
{
    const auto *const file = job.firmware.file(role);
    if (!file) {
        throw UpdateError(Code::Package, "the package " + job.item.firmware.record.name + " has no file with the role " + std::string(role));
    }
    return *file;
}

bool stopped(const CancelCheck &cancelled) { return cancelled && cancelled(); }

// Reports only what changed.
class Reporter
{
  public:
    explicit Reporter(const Job &job) : m_job(job) {}
    void operator()(const char *phase, uint64_t done, uint64_t size)
    {
        if (m_job.progress && (m_phase != phase || m_done != done)) {
            m_phase = phase;
            m_done = done;
            m_job.progress({phase, done, size});
        }
    }

  private:
    const Job &m_job;
    std::string m_phase;
    uint64_t m_done = 0;
};

class Ota final : public UpdateMethod
{
  public:
    Method id() const override { return Method::Ota; }
    Step plan(const Item &item) const override
    {
        return {.text = "Install " + item.firmware.record.version + " on the main controller over its link. It restarts, and "
                        "DriveLink confirms the new firmware once it runs."};
    }
    std::string run(const Job &job) const override
    {
        const auto image = describeOtaImage(fileOf(job, "app"));
        OtaUpdateOptions options;
        options.return_held = true;
        Reporter report(job);
        bool written = false; // the image is complete: then a cancel can leave the new one unconfirmed
        const auto result = [&] {
            try {
                return otaUpdate(job.link.endpoint, job.link.options, image, options,
                                 [&](const OtaProgress &p) {
                                     report("write", p.offset, p.size);
                                     if (p.offset == p.size && !written) {
                                         written = true;
                                         report("restart", 0, 0);
                                     }
                                     return !stopped(job.cancelled);
                                 },
                                 job.cancelled);
            } catch (const Error &error) {
                if (stopped(job.cancelled) && !error.outcome_unknown &&
                    (error.kind == ErrorKind::Usage || error.kind == ErrorKind::Cancelled)) {
                    throw UpdateError(Code::Cancelled, error.what());
                }
                throw;
            }
        }();
        if (!result.holds.empty()) {
            std::string lost;
            for (const auto hold : result.holds) {
                lost += (lost.empty() ? "" : "; ") + otaHoldReason(hold);
            }
            throw UpdateError(Code::HeldBack, "the new firmware runs, but it isn't confirmed: " + lost);
        }
        return "The main controller runs " + image.version + " (build " + image.buildId() + "), confirmed.";
    }
    std::string afterFailure(const Item &) const override
    {
        return "Until the new firmware is confirmed, the device goes back to the old one at a restart. Check which one runs, "
               "then install again.";
    }
};

protocol::aux_update::NodeRef nodeOf(const Item &item)
{
    if (!item.aux) {
        throw std::invalid_argument("this way is for an aux");
    }
    return {protocol::defs::link_aux::kTypeId, *item.aux};
}

// What both ways to an aux through its main share.
class ThroughMain : public UpdateMethod
{
  protected:
    template <typename Work> static AuxUpdateStatus withMain(const Job &job, const AuxImage &image, const Work &work)
    {
        Session session(job.link.endpoint, job.link.options);
        Client client(session);
        (void)client.info();
        Reporter report(job);
        bool cancelled = false;
        try {
            return work(client, image, [&](const AuxUpdateStatus &status) {
                report(auxUpdateStateName(status.state), status.programmed, status.size);
                cancelled = cancelled || stopped(job.cancelled);
                return !cancelled;
            });
        } catch (const Error &error) {
            if (cancelled && !error.outcome_unknown) {
                throw UpdateError(Code::Cancelled, error.what());
            }
            throw;
        }
    }
};

class AuxUpdate final : public ThroughMain
{
  public:
    Method id() const override { return Method::AuxUpdate; }
    Step plan(const Item &item) const override
    {
        return {.text = "Install " + item.firmware.record.version + " on aux " + item.label + " through the main controller.",
                .erases = "The firmware of aux " + item.label + ". If this stops, it waits in its bootloader for the next try."};
    }
    std::string run(const Job &job) const override
    {
        const auto image = describeAuxImage(fileOf(job, "app"));
        (void)withMain(job, image, [&](Client &client, const AuxImage &app, const AuxUpdateProgress &progress) {
            return auxUpdate(client, nodeOf(job.item), app, {}, progress);
        });
        return "Aux " + job.item.label + " answers with the new firmware " + image.version + ".";
    }
    std::string afterFailure(const Item &item) const override
    {
        return "Aux " + item.label + " runs its old firmware or waits in its bootloader, and ARM may be blocked. Install again: it "
               "goes on where it stopped. If the aux doesn't answer, check its power and wiring first, or recover it.";
    }
};

class AuxRecover final : public ThroughMain
{
  public:
    Method id() const override { return Method::AuxRecover; }
    Step plan(const Item &item) const override
    {
        return {.text = "Write the bootloader of aux " + item.label + " again through the main controller. It holds every other aux of "
                        "the bus in reset meanwhile.",
                .erases = "The bootloader of aux " + item.label + ". If this stops, the aux doesn't start until it is recovered again."};
    }
    std::string run(const Job &job) const override
    {
        // A single bootloader image has it as its only file.
        const bool package = job.firmware.file("bootloader") != nullptr;
        const auto image = describeAuxImage(fileOf(job, package ? "bootloader" : "app"));
        if (!isAuxBootloader(image)) {
            throw UpdateError(Code::Image, "the file is " + std::string(image.target.imageName()) + ", not an aux's bootloader");
        }
        (void)withMain(job, image, [&](Client &client, const AuxImage &boot, const AuxUpdateProgress &progress) {
            return auxRecover(client, nodeOf(job.item), boot, {}, progress);
        });
        return "Aux " + job.item.label + " has its bootloader back.";
    }
    std::string afterFailure(const Item &item) const override
    {
        return "Aux " + item.label + " doesn't start without its bootloader. Check its power and the lines boot0 and nrst, then recover "
               "it again.";
    }
};
} // namespace

std::vector<std::unique_ptr<const UpdateMethod>> makeMethods(const MethodSettings &settings)
{
    std::vector<std::unique_ptr<const UpdateMethod>> all;
    all.push_back(std::make_unique<Ota>());
    all.push_back(std::make_unique<AuxUpdate>());
    all.push_back(std::make_unique<AuxRecover>());
    all.push_back(makeSerialRom(settings));
    return all;
}

Methods methods()
{
    static const auto all = makeMethods({});
    return all;
}

const UpdateMethod *methodOf(Methods among, Method id)
{
    const auto found = std::ranges::find_if(among, [id](const auto &method) { return method->id() == id; });
    return found == among.end() ? nullptr : found->get();
}
} // namespace drivelink::update
