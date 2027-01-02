#include "drivelink/update/plan.hpp"

#include <algorithm>
#include <array>

#include "drivelink/protocol/aux_update_codec.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/kept_plan.hpp"
#include "drivelink/update/method.hpp"
#include "dfu_method.hpp"
#include "record_json.hpp"

namespace drivelink::update {
namespace {
constexpr char kGenericMain[] = "esp32s3"; // for a blank board (distribution/D-DU6-3)
constexpr char kRestartAgent[] = "sudo systemctl restart drivelink-agent";

bool has(const std::vector<Method> &list, Method method) { return std::ranges::find(list, method) != list.end(); }

// The image fits how the aux is wired. A bus that isn't known fits nothing: a wrong image can't be reached afterwards.
bool fits(const std::optional<AuxBus> &wired, const PackageRecord &record)
{
    return wired && record.target.bus && fitsBus(*wired, *record.target.bus);
}

std::string nameOf(const Index &index) { return "the channel " + std::string(channelName(index.channel)); }

// Throws UpdateError(NoVersion).
const IndexVersion &versionOf(const Index &index, const std::string &version)
{
    const auto *const entry = index.version(version);
    if (!entry) {
        throw UpdateError(Code::NoVersion, nameOf(index) + " has no version " + version);
    }
    return *entry;
}

Item itemOf(const IndexVersion &entry, const IndexPackage &package)
{
    if (!package.record) {
        throw UpdateError(Code::NoVersion, entry.version + " has a package that this DriveLink can't read: " + package.name);
    }
    // The index's own rule: a firmware package has one download.
    return {std::nullopt, {}, Candidate{*package.record, false, entry.withdrawn}, package.downloads.at(0), nullptr};
}
Item itemOf(const std::shared_ptr<const FirmwarePackage> &file)
{
    return {std::nullopt, {}, Candidate{file->record, true, std::nullopt}, std::nullopt, file};
}

void addDownload(Plan &plan)
{
    uint64_t size = 0;
    for (const auto &item : plan.items) {
        size += item.download ? item.download->size : 0;
    }
    if (size != 0) {
        plan.steps.push_back({.kind = StepKind::Download, .text = "Download " + std::to_string((size + 1023) / 1024) + " KB and check it."});
    }
}

class Planner
{
  public:
    Planner(const InstalledApp &app, const Device &device, const Request &request, const Index *index, Methods methods)
        : m_installed(installedOn(app, device)), m_device(device), m_request(request), m_index(index), m_methods(methods)
    {
    }

    Plan make()
    {
        if (m_request.main_file || (m_request.recover && m_request.aux_files.contains(*m_request.recover))) {
            return finish(nullptr); // files alone
        }
        if (!m_index) {
            throw UpdateError(Code::NoVersion, "there is no list of versions to choose from");
        }
        const auto wanted = m_request.version.empty() && m_request.recover ? versionOfMain() : m_request.version;
        if (!wanted.empty()) {
            return named(wanted);
        }
        return newest();
    }

  private:
    Plan named(const std::string &version) const
    {
        const auto &entry = versionOf(*m_index, version);
        if (!offers(entry)) {
            throw UpdateError(Code::NoVersion, version + " has no firmware for this board");
        }
        return finish(&entry);
    }

    // The newest that this program can operate (distribution/D-DU4b-3). Without one, the plan for the newest says why. Never
    // an older one than the device has, unless that was withdrawn (distribution/D-DU4b-8).
    Plan newest() const
    {
        const auto &now = m_device.info.firmware_version;
        const auto *const installed = m_index->version(now);
        const bool back = installed && installed->withdrawn;
        const IndexVersion *first = nullptr;
        bool older = false;
        for (const auto &entry : m_index->versions) {
            if (entry.withdrawn || !offers(entry)) {
                continue;
            }
            if (!back && isOlder(entry.version, now)) {
                older = true;
                continue;
            }
            first = first ? first : &entry;
            auto plan = finish(&entry);
            if (!plan.refused() && !plan.assessment.find(Reason::UpdateApp)) {
                return plan;
            }
        }
        if (!first && older) {
            auto plan = finish(nullptr);
            plan.notes.push_back("The device has " + now + ", which is newer than " + nameOf(*m_index) +
                                 ". Name a version to go back to it.");
            return plan;
        }
        if (!first) {
            throw UpdateError(Code::NoVersion, nameOf(*m_index) + " has no firmware for this board");
        }
        return finish(first);
    }

    // A recovered aux needs the version of its main.
    std::string versionOfMain() const
    {
        const auto &now = m_device.info.firmware_version;
        if (m_index->version(now)) {
            return now;
        }
        for (const auto &entry : m_index->versions) {
            if (!entry.withdrawn && sameNumbers(entry.version, now)) {
                return entry.version;
            }
        }
        throw UpdateError(Code::NoVersion, "the list has no version that fits the main controller's " + now +
                                               ": name one, or use a file of that version");
    }

    bool offers(const IndexVersion &entry) const
    {
        return m_request.recover ? auxPackage(entry, *m_device.aux(*m_request.recover)) != nullptr : mainPackage(entry) != nullptr;
    }

    // The image that the main runs now, or the one for its board that needs nothing special.
    const IndexPackage *mainPackage(const IndexVersion &entry) const
    {
        const auto &info = m_device.info;
        const auto *const same = info.image.empty() ? nullptr : entry.package(info.image);
        if (same && same->record && !same->record->target.aux) {
            return same;
        }
        const auto found = std::ranges::find_if(entry.packages, [&info](const IndexPackage &package) {
            const auto &record = package.record;
            return record && record->kind == Kind::Firmware && !record->target.aux && record->needs.psram.empty() &&
                   record->target.mcu.id == info.platform.mcu_kind &&
                   findBy(record->target.boards, info.platform.board_id, &NamedId::id);
        });
        return found == entry.packages.end() ? nullptr : &*found;
    }

    // By its board and wiring. An aux that doesn't answer has no board: only a recovery takes that risk.
    const IndexPackage *auxPackage(const IndexVersion &entry, const AuxNode &node) const
    {
        const auto board = node.installed.board;
        const auto found = std::ranges::find_if(entry.packages, [&](const IndexPackage &package) {
            const auto &record = package.record;
            return record && record->kind == Kind::Firmware && record->target.aux && fits(node.installed.bus, *record) &&
                   (board != 0 ? findBy(record->target.boards, board, &NamedId::id) != nullptr
                               : m_request.recover && has(record->methods, Method::AuxRecover));
        });
        return found == entry.packages.end() ? nullptr : &*found;
    }

    std::vector<Item> itemsOf(const IndexVersion *entry) const
    {
        std::vector<Item> items;
        if (m_request.main_file) {
            items.push_back(itemOf(m_request.main_file));
        } else if (entry && !m_request.recover && (m_request.reinstall || entry->version != m_device.info.firmware_version)) {
            items.push_back(itemOf(*entry, *mainPackage(*entry)));
        }
        for (const auto &node : m_device.auxes) {
            if (auto item = auxItem(entry, node)) {
                item->aux = node.installed.instance;
                item->label = node.label;
                items.push_back(std::move(*item));
            }
        }
        return items;
    }

    std::optional<Item> auxItem(const IndexVersion *entry, const AuxNode &node) const
    {
        const auto instance = node.installed.instance;
        if (m_request.recover && *m_request.recover != instance) {
            return std::nullopt;
        }
        if (const auto file = m_request.aux_files.find(instance); file != m_request.aux_files.end()) {
            return itemOf(file->second);
        }
        const auto *const package = entry && !m_request.main_only && !m_request.main_file ? auxPackage(*entry, node) : nullptr;
        if (!package) {
            return std::nullopt;
        }
        // HELLO has only the numbers, which name a release completely and a Main build not.
        // The user installs one over its own cable, and has to get past that step: there the numbers have to do.
        const bool exact = channelOf(entry->version) == Channel::Release || !(package->record && has(package->record->methods, Method::AuxUpdate));
        const bool current = !node.bootloader && exact && sameNumbers(node.installed.version, entry->version);
        if (current && !m_request.reinstall && !m_request.recover) {
            return std::nullopt;
        }
        return itemOf(*entry, *package);
    }

    Plan finish(const IndexVersion *entry) const
    {
        Plan plan;
        plan.version = entry ? entry->version : "";
        plan.items = itemsOf(entry);
        plan.device = m_device.info.device_id;
        Wanted wanted;
        for (const auto &item : plan.items) {
            if (item.aux) {
                wanted.auxes.push_back({*item.aux, item.firmware});
            } else {
                wanted.main = item.firmware;
            }
        }
        plan.assessment = assess(m_installed, wanted,
                                 {m_index, m_request.allow_core_mismatch, m_request.main_only, m_request.cable});
        // Over its cable the main gets its loader too, also when that is the only way left.
        if (wanted.main && !m_request.cable && !plan.refused()) {
            if (const auto found = ways(plan, 0); !found.empty() && overCable(found.front()->id())) {
                plan.assessment = assess(m_installed, wanted, {m_index, m_request.allow_core_mismatch, m_request.main_only, true});
            }
        }
        if (!plan.refused() && !plan.items.empty()) {
            usersSteps(plan);
            ownSteps(plan);
        }
        notes(plan);
        return plan;
    }

    static std::optional<StepKind> usersStep(Reason reason)
    {
        switch (reason) {
        case Reason::UpdateApp: return StepKind::UpdateApp;
        case Reason::RestartAgent: return StepKind::RestartAgent;
        case Reason::UpdateLoader: return StepKind::UpdateLoader;
        case Reason::UpdateMain: return StepKind::UpdateMain;
        case Reason::UpdateAux: return StepKind::UpdateAux;
        default: return std::nullopt;
        }
    }

    static void usersSteps(Plan &plan)
    {
        for (const auto &finding : plan.assessment.findings) {
            const auto kind = finding.level == Verdict::NeedsFirst ? usersStep(finding.reason) : std::nullopt;
            if (kind) {
                plan.steps.push_back({.kind = *kind, .text = finding.text,
                                      .command = *kind == StepKind::RestartAgent ? kRestartAgent : "", .aux = finding.aux});
            }
        }
    }

    // The ways that one controller needs, in their order. Empty when this program has none of them.
    std::vector<const UpdateMethod *> ways(const Plan &plan, size_t item) const
    {
        const auto &aux = plan.items[item].aux;
        // The assessment lists the auxes in the order of the plan, without the main.
        const auto &possible = aux ? plan.assessment.aux_methods.at(item - (plan.items[0].aux ? 0 : 1)) : plan.assessment.main_methods;
        const auto way = [&](Method method) { return has(possible, method) ? methodOf(m_methods, method) : nullptr; };
        if (m_request.recover) {
            const auto *const recover = way(Method::AuxRecover);
            const auto *const update = way(Method::AuxUpdate);
            // A single bootloader image has no app beside it.
            return !recover ? std::vector<const UpdateMethod *>{} : update ? std::vector{recover, update} : std::vector{recover};
        }
        for (const auto &method : m_methods) {
            const auto id = method->id();
            // The port of the device is the main's: an aux has a cable of its own.
            if (id != Method::AuxRecover && has(possible, id) &&
                (overCable(id) ? !aux && !m_device.agent && method->takesDevice(m_request.endpoint) : !m_request.cable || aux)) {
                return {method.get()};
            }
        }
        return {};
    }

    std::string cableText(const Item &item) const
    {
        const auto name = item.aux ? "aux " + item.label : std::string("the main controller");
        const auto works = [&](Method method) { return has(item.firmware.record.methods, method) && methodOf(m_methods, method); };
        const bool dfu = works(Method::Dfu);
        if (!dfu && !works(Method::SerialRom)) {
            return "This DriveLink can't install this firmware on " + name + ": use another file.";
        }
        const auto what = item.firmware.record.target.image + " " + item.firmware.record.version;
        return "Connect " + name + " to this computer with a cable of its own, " +
               (dfu ? "put it into its USB loader, and install " + what + " there." : "and install " + what + " over its serial port.");
    }

    void ownSteps(Plan &plan) const
    {
        std::vector<Step> installs;
        for (size_t i = 0; i < plan.items.size(); ++i) {
            const auto &item = plan.items[i];
            const auto found = ways(plan, i);
            if (found.empty()) {
                plan.steps.push_back({.kind = StepKind::UseCable, .text = cableText(item), .item = i, .aux = item.aux});
            }
            for (const auto *const method : found) {
                if (overCable(method->id())) {
                    plan.items[i].board = boardIdOf(m_device.info.device_id);
                }
                auto step = method->plan(item);
                step.kind = StepKind::Install;
                step.method = method->id();
                step.item = i;
                step.aux = item.aux;
                installs.push_back(std::move(step));
            }
        }
        addDownload(plan);
        plan.backup = m_request.backup && !m_device.info.update_only;
        if (plan.backup) {
            plan.steps.push_back({.kind = StepKind::Backup, .text = "Save the configuration of the device to a file."});
        }
        plan.steps.insert(plan.steps.end(), installs.begin(), installs.end());
    }

    void notes(Plan &plan) const
    {
        if (m_device.info.update_only) {
            plan.notes.push_back(otaOlderWarning(m_device.info));
            plan.notes.emplace_back("Auxes can't be seen before the main controller is updated. Look for their updates afterwards.");
        }
        const bool restarts = std::ranges::any_of(plan.items, [](const Item &item) { return !item.aux; });
        if (restarts && m_device.unsaved) {
            plan.notes.push_back("The device has changes that aren't saved. Its restart drops them" +
                                 std::string(plan.backup ? "; the backup has them." : "."));
        }
        for (const auto &node : m_device.auxes) {
            // With a new main, the assessment says it.
            if (!restarts && std::ranges::find(plan.items, node.installed.instance, &Item::aux) == plan.items.end() &&
                !sameNumbers(node.installed.version, m_device.info.firmware_version)) {
                plan.notes.push_back(node.installed.version.empty()
                                         ? "Aux " + node.label + " doesn't answer, so it may need an update or a recovery."
                                         : "Aux " + node.label + " has " + node.installed.version +
                                               " and the main controller another version: ARM is blocked until they match.");
            }
        }
    }

    Installed m_installed;
    const Device &m_device;
    const Request &m_request;
    const Index *m_index;
    Methods m_methods;
};
// A board on a cable. Its firmware is what it is for, so there is one item and no device.
class BoardPlanner
{
  public:
    BoardPlanner(const InstalledApp &app, const std::string &port, const FoundBoard *board, const Request &request, const Index *index,
                 const KeptPlan *kept, Methods methods)
        : m_app(app), m_port(port), m_board(board && !board->needs_driver ? board : nullptr), m_needs_driver(board && board->needs_driver),
          m_dfu(port.starts_with(kDfuScheme)), m_request(request), m_index(index), m_methods(methods)
    {
        if (m_dfu && request.erase_all) {
            throw std::invalid_argument("no board in DFU is erased completely");
        }
        // What the user names now counts more than what was cut.
        if (kept && m_request.version.empty() && m_request.image.empty() && !m_request.main_file) {
            m_request.image = kept->image;
            m_kept = kept;
        }
    }

    Plan make()
    {
        if (m_request.main_file) {
            // The name lifts the check of the board in installed(), so the file has to be what the user named (distribution/D-DU7b-7).
            const auto &image = m_request.main_file->record.target.image;
            if (!m_request.image.empty() && m_request.image != image) {
                throw UpdateError(Code::Refused, "the file has the image " + image + ", not " + m_request.image);
            }
            return finish(itemOf(m_request.main_file), "");
        }
        if (m_kept && m_kept->from_file) {
            throw UpdateError(Code::NoVersion, "an installation of a file with " + m_kept->image + " " + m_kept->version +
                                                   " began on this board and didn't end well. Name the file again, or a version");
        }
        if (!m_index) {
            throw UpdateError(Code::NoVersion, "there is no list of versions to choose from");
        }
        if (!m_board && m_request.image.empty()) {
            return beforeLooking();
        }
        chooseImage();
        if (m_kept && m_index->version(m_kept->version)) {
            m_request.version = m_kept->version;
            m_notes.push_back("An installation of " + m_kept->image + " " + m_kept->version + " began on this board and didn't end well. This completes it.");
        } else if (m_kept) {
            m_notes.push_back("An installation of " + m_kept->version + " began on this board and didn't end well. " + nameOf(*m_index) +
                              " has that version no longer.");
        }
        if (m_kept && m_kept->erase_all && !m_request.erase_all) {
            m_notes.emplace_back("It was to erase everything on the board, which this doesn't: what is there of the saved configuration stays. "
                                 "Ask for the full erase again if you want it.");
        }
        return m_request.version.empty() ? newest() : named();
    }

  private:
    Plan beforeLooking()
    {
        Plan plan;
        plan.port = m_port;
        firstSteps(plan);
        plan.steps.push_back({.kind = StepKind::Install,
                       .text = "Install " + (m_request.version.empty() ? "the newest version" : m_request.version) + " of the image that it has" +
                               (m_dfu ? ". A blank board needs its image named." : std::string(", or of ") + kGenericMain + " when it is blank or can't be read.") +
                               (m_request.version.empty() ? " If an installation was cut on this board, this completes it." : ""),
                       .erases = m_request.erase_all ? "Everything on the board, with its saved configuration and its name."
                                                     : "The firmware on the board. Its saved configuration stays.",
                       .method = m_dfu ? Method::Dfu : Method::SerialRom});
        return plan;
    }
    // Before the board is known.
    void firstSteps(Plan &plan) const
    {
        if (m_needs_driver) {
            plan.steps.push_back({.kind = StepKind::Driver, .text = "Give the board on " + m_port + " the USB driver that Windows has. Windows asks for administrator rights."});
        }
        if (!m_board) {
            plan.steps.push_back(lookStep());
        }
    }
    Step lookStep() const
    {
        if (m_dfu) {
            return {.kind = StepKind::Look, .text = std::string("Read what the board in its USB loader is, which changes nothing.") +
                                                    (m_needs_driver ? "" : std::string(" It isn't there yet. ") + kEnterLoader)};
        }
        return {.kind = StepKind::Look, .text = "Reset the board on " + m_port + " into its loader and read what it is. That stops what it runs."};
    }

    void chooseImage()
    {
        if (!m_request.image.empty()) {
            return;
        }
        m_request.image = m_board->installed.image;
        if (m_request.image.empty() && m_dfu) {
            throw UpdateError(Code::NoVersion, "the board is blank or can't be read, and its chip doesn't say which board it is. Name its image" + imagesForChip());
        }
        if (m_request.image.empty()) {
            m_request.image = kGenericMain;
            m_notes.push_back("The board is blank or can't be read, so this is the image for a main controller. An aux needs its own, named with its image.");
        }
    }

    // `: f411_spi, f411_i2c`, those of the newest version that has some.
    std::string imagesForChip() const
    {
        for (const auto &entry : m_index->versions) {
            std::string names;
            for (const auto &package : entry.packages) {
                if (!entry.withdrawn && package.record && package.record->kind == Kind::Firmware && package.record->target.mcu.id == m_board->installed.mcu) {
                    names += (names.empty() ? ": " : ", ") + package.name;
                }
            }
            if (!names.empty()) {
                return names;
            }
        }
        return ", or use a file: " + nameOf(*m_index) + " has none for this chip";
    }
    const IndexPackage *packageOf(const IndexVersion &entry) const
    {
        const auto *const package = entry.package(m_request.image);
        return package && package->record && package->record->kind == Kind::Firmware ? package : nullptr;
    }
    Plan named() const
    {
        const auto &entry = versionOf(*m_index, m_request.version);
        const auto *const package = packageOf(entry);
        if (!package) {
            throw UpdateError(Code::NoVersion, entry.version + " has no firmware image " + m_request.image);
        }
        return finish(itemOf(entry, *package), entry.version);
    }
    // The newest that this program can operate, as for a device (distribution/D-DU4b-3).
    Plan newest() const
    {
        std::optional<Plan> first;
        for (const auto &entry : m_index->versions) {
            const auto *const package = entry.withdrawn ? nullptr : packageOf(entry);
            if (!package) {
                continue;
            }
            auto plan = finish(itemOf(entry, *package), entry.version);
            if (!plan.refused() && !plan.assessment.find(Reason::UpdateApp)) {
                return plan;
            }
            first = first ? std::move(first) : std::optional(std::move(plan));
        }
        if (!first) {
            throw UpdateError(Code::NoVersion, nameOf(*m_index) + " has no firmware image " + m_request.image);
        }
        return std::move(*first);
    }

    // The board, for the rules that hold for a device too.
    Installed installed(const PackageRecord &record) const
    {
        Installed installed{m_app, std::nullopt, std::nullopt, {}};
        auto now = m_board ? m_board->installed : InstalledMain{};
        now.saved_layout = now.saved_layout && !m_request.erase_all;
        // An image that the user named may make another board of it: an aux of a main.
        if (now.board != 0 && !m_request.image.empty() && m_request.image != now.image &&
            std::ranges::find(record.target.boards, now.board, &NamedId::id) == record.target.boards.end()) {
            now.board = 0;
            now.saved_layout = false;
        }
        if (record.target.aux) {
            InstalledAux aux;
            InstalledController &controller = aux;
            const InstalledController &read = now; // without what only a main has
            controller = read;
            aux.exact_version = true;
            installed.auxes.push_back(std::move(aux));
        } else {
            installed.main = std::move(now);
        }
        return installed;
    }

    Plan finish(Item item, const std::string &version) const
    {
        Plan plan;
        plan.version = version;
        plan.port = m_port;
        plan.notes = m_notes;
        item.erase_all = m_request.erase_all;
        item.board = m_board ? m_board->id : "";
        const auto &record = item.firmware.record;
        Wanted wanted;
        if (record.target.aux) {
            wanted.auxes.push_back({0, item.firmware});
        } else {
            wanted.main = item.firmware;
        }
        plan.assessment = assess(installed(record), wanted, {m_index, m_request.allow_core_mismatch, true, m_dfu});
        if (record.target.aux && m_request.version.empty() && !m_request.main_file) {
            plan.notes.emplace_back("An aux needs the version of its main controller. Name that version if it isn't this one: another one blocks ARM.");
        }
        plan.items.push_back(std::move(item));
        if (!plan.refused()) {
            steps(plan);
        }
        return plan;
    }

    void steps(Plan &plan) const
    {
        for (const auto &finding : plan.assessment.findings) {
            if (finding.reason == Reason::UpdateApp) {
                plan.steps.push_back({.kind = StepKind::UpdateApp, .text = finding.text});
            }
        }
        firstSteps(plan);
        addDownload(plan);
        const auto &item = plan.items.front();
        const auto found = std::ranges::find_if(m_methods, [&](const auto &method) {
            const auto id = method->id();
            return overCable(id) && has(item.firmware.record.methods, id) && method->takes(m_port);
        });
        if (found == m_methods.end()) {
            plan.steps.insert(plan.steps.begin(), {.kind = StepKind::UseCable,
                                                   .text = "This DriveLink can't install this firmware over " + m_port + ".", .item = 0});
            return;
        }
        auto step = (*found)->plan(item);
        step.method = (*found)->id();
        step.item = 0;
        plan.steps.push_back(std::move(step));
    }

    const InstalledApp &m_app;
    const std::string &m_port;
    const FoundBoard *m_board; // once it was looked at
    bool m_needs_driver, m_dfu;
    Request m_request;
    const Index *m_index;
    const KeptPlan *m_kept = nullptr;
    Methods m_methods;
    std::vector<std::string> m_notes;
};
} // namespace

const char *stepName(StepKind kind) noexcept
{
    static constexpr std::array names{"update_app", "restart_agent", "update_loader", "update_main", "update_aux",
                                      "use_cable",  "driver",        "look",          "download",      "backup",
                                      "install"};
    static_assert(names.size() == static_cast<size_t>(StepKind::Install) + 1);
    return names[static_cast<size_t>(kind)];
}

const Step *Plan::usersStep() const
{
    const auto found = std::ranges::find_if(steps, &Step::byUser);
    return found == steps.end() ? nullptr : &*found;
}

bool Plan::usesFiles() const
{
    return std::ranges::any_of(items, [](const Item &item) { return item.firmware.local; });
}

Plan makePlan(const InstalledApp &app, const Device &device, const Request &request, const Index *index, Methods methods)
{
    return Planner(app, device, request, index, methods).make();
}

Plan planBoard(const InstalledApp &app, const std::string &port, const FoundBoard *board, const Request &request, const Index *index,
               const KeptPlan *kept, Methods methods)
{
    return BoardPlanner(app, port, board, request, index, kept, methods).make();
}

Plan planDownload(const Index &index, const std::string &version, const std::vector<std::string> &images)
{
    const auto newest = std::ranges::find_if(index.versions, [](const IndexVersion &entry) { return !entry.withdrawn; });
    if (version.empty() && newest == index.versions.end()) {
        throw UpdateError(Code::NoVersion, nameOf(index) + " has no version");
    }
    const auto &entry = version.empty() ? *newest : versionOf(index, version);
    Plan plan;
    plan.version = entry.version;
    for (const auto &image : images) {
        const auto *const package = entry.package(image);
        if (!package || !package->record || package->record->kind != Kind::Firmware) {
            throw UpdateError(Code::NoVersion, entry.version + " has no firmware image " + image);
        }
        plan.items.push_back(itemOf(entry, *package));
    }
    addDownload(plan);
    return plan;
}

Plan planForAgent(const InstalledApp &app, const InstalledAgent &agent)
{
    Plan plan;
    plan.assessment.verdict = Verdict::NeedsFirst;
    const auto newer = [](uint8_t theirs, const std::optional<uint8_t> &own) { return own && theirs > *own; };
    if (newer(agent.agent, app.speaks.agent) || newer(agent.core, app.speaks.core)) {
        plan.steps.push_back({.kind = StepKind::UpdateApp, .text = "The agent on the robot is newer than this DriveLink. Update DriveLink on this computer first."});
    } else {
        plan.steps.push_back({.kind = StepKind::RestartAgent,
                              .text = "The agent on the robot runs an older version. Update the package drivelink-agent there and restart it. "
                                      "An upgrade alone doesn't restart it. The restart disarms every device.",
                              .command = kRestartAgent});
    }
    const auto &step = plan.steps.front();
    plan.assessment.findings.push_back({Verdict::NeedsFirst, step.kind == StepKind::UpdateApp ? Reason::UpdateApp : Reason::RestartAgent,
                                        step.text, {}, {}});
    return plan;
}
} // namespace drivelink::update
