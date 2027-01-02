#include "drivelink/update/compatibility.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

#include "drivelink/ota.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "record_json.hpp"

namespace drivelink::update {
namespace {

std::string number(unsigned value) { return std::to_string(value); }

class Assessor
{
  public:
    Assessor(const Installed &installed, const AssessOptions &options) : m_installed(installed), m_options(options) {}

    void main(const Candidate &candidate, const std::vector<WantedAux> &wanted)
    {
        const auto &record = candidate.record;
        const auto &now = m_installed.main;
        common(candidate, now ? &*now : nullptr, std::nullopt);
        core(record);
        memory(record, now ? *now : InstalledMain{}, std::nullopt);
        if (now) {
            if (!m_options.brings_loader) {
                loader(record, *now);
            }
            settings(record, *now);
        }
        for (const auto &aux : m_installed.auxes) {
            if (std::ranges::find(wanted, aux.instance, &WantedAux::instance) == wanted.end()) {
                keptAux(aux, record);
            }
        }
        const auto core = now && now->core != 0 ? std::optional(now->core) : std::nullopt;
        result.main_methods = methods(record, core && updates(*core), core, std::nullopt);
    }

    void aux(const WantedAux &wanted, const std::optional<Candidate> &main)
    {
        const auto &record = wanted.firmware.record;
        const auto now = std::ranges::find(m_installed.auxes, wanted.instance, &InstalledAux::instance);
        common(wanted.firmware, now == m_installed.auxes.end() ? nullptr : &*now, wanted.instance);
        if (now != m_installed.auxes.end()) {
            wiring(*now, record);
            memory(record, *now, wanted.instance);
            if (main && now->version.empty()) {
                // The main would be installed, and then this aux couldn't be.
                silent(*now, main->record, Verdict::NeedsFirst);
            }
        }
        // Only the app's version has to be the main's.
        const bool bootloader = record.methods == std::vector{Method::AuxRecover};
        if (main && !bootloader) {
            besideMain(wanted.instance, record, main->record.version, main->record.speaks.aux_link);
        } else if (m_installed.main && !bootloader) {
            besideMain(wanted.instance, record, m_installed.main->version, auxLinkOf(*m_installed.main));
        }
        // An aux comes after the main, so the main that is installed first decides whether it can be reached.
        const auto core = main ? main->record.speaks.core.value_or(appCore())
                               : m_installed.main ? std::optional(m_installed.main->core) : std::nullopt;
        result.aux_methods.push_back(methods(record, core == newestCore(), core, wanted.instance));
    }

    void app(const Candidate &candidate)
    {
        const auto &record = candidate.record;
        if (!(record.system == m_installed.app.system)) {
            add(Verdict::Refused, Reason::OtherSystem,
                "This package is for " + record.system.name() + ", and this computer is " + m_installed.app.system.name() + ".");
        }
        source(candidate, std::nullopt);
        if (isOlder(record.version, m_installed.app.version)) {
            add(Verdict::FitsWithNote, Reason::OlderVersion,
                record.version + " is older than the installed " + m_installed.app.version + ".");
        }
        if (m_installed.main && record.speaks.core && *record.speaks.core != m_installed.main->core) {
            add(Verdict::FitsWithNote, Reason::BoardsNeedUpdate,
                *record.speaks.core > m_installed.main->core
                    ? "The connected device needs a firmware update afterwards."
                    : "This version can't operate the connected device, whose firmware is newer.");
        }
        if (m_installed.agent && record.speaks.agent && *record.speaks.agent != m_installed.agent->agent) {
            add(Verdict::FitsWithNote, Reason::AgentNeedsRestart,
                "The agent on the robot has to be updated and restarted too. The restart disarms every device.");
        }
    }

    Assessment finish()
    {
        std::ranges::stable_sort(result.findings, [](const Finding &a, const Finding &b) {
            return a.level != b.level ? a.level > b.level : a.level == Verdict::NeedsFirst && a.reason < b.reason;
        });
        result.verdict = result.findings.empty() ? Verdict::Fits : result.findings.front().level;
        return std::move(result);
    }

  private:
    void add(Verdict level, Reason reason, std::string text, std::optional<uint8_t> aux = {}, std::string version = {})
    {
        result.findings.push_back({level, reason, std::move(text), aux, std::move(version)});
    }

    void source(const Candidate &candidate, std::optional<uint8_t> aux)
    {
        if (candidate.withdrawn) {
            add(Verdict::Refused, Reason::Withdrawn,
                candidate.record.version + " was withdrawn: " + *candidate.withdrawn, aux);
        }
        if (candidate.local) {
            add(Verdict::FitsWithNote, Reason::LocalFile,
                "This file doesn't come from DriveLink's list of versions. Install it only if you trust its source.", aux);
        }
    }

    // What holds for a main and for an aux. `now` is null for a board that doesn't answer.
    void common(const Candidate &candidate, const InstalledController *now, std::optional<uint8_t> aux)
    {
        const auto &record = candidate.record;
        const auto &target = record.target;
        source(candidate, aux);
        if (now && now->mcu != 0 && target.mcu.id != now->mcu) {
            add(Verdict::Refused, Reason::OtherMcu, "This firmware is for another microcontroller (" + target.mcu.name + ").", aux);
            return;
        }
        if (!now || now->board == 0) {
            add(Verdict::FitsWithNote, Reason::ConfirmBoard,
                "The board can't be identified. Check that it is: " + boardNames(target) + ".", aux);
            return;
        }
        if (std::ranges::find(target.boards, now->board, &NamedId::id) == target.boards.end()) {
            add(Verdict::Refused, Reason::OtherBoard, "This firmware is for another board: " + boardNames(target) + ".", aux);
        }
        if (!now->image.empty() && now->image != target.image) {
            add(Verdict::FitsWithNote, Reason::OtherImage,
                "The board runs the image " + now->image + ", and this is " + target.image + ".", aux);
        }
        if (isOlder(record.version, now->version)) {
            add(Verdict::FitsWithNote, Reason::OlderVersion,
                record.version + " is older than the installed " + now->version + ".", aux);
        }
    }

    static std::string boardNames(const FirmwareTarget &target)
    {
        std::string names;
        for (const auto &board : target.boards) {
            names += (names.empty() ? "" : ", ") + (board.title.empty() ? board.name : board.title);
        }
        return names;
    }

    uint8_t appCore() const { return m_installed.app.speaks.core.value_or(protocol::core_wire::kVersion); }

    // Whether the app can operate the firmware afterwards (distribution/D-15, distribution/D-49).
    void core(const PackageRecord &record)
    {
        const auto own = appCore();
        if (!record.speaks.core) {
            add(Verdict::FitsWithNote, Reason::CoreUnknown,
                "The file doesn't say which protocol version it speaks. If this app can't operate it, only an app or "
                "firmware of a matching version helps.");
            return;
        }
        const auto wanted = *record.speaks.core;
        if (wanted != own) {
            otherCore(record, wanted, own);
        }
        agent(wanted);
    }

    void otherCore(const PackageRecord &record, uint8_t wanted, uint8_t own)
    {
        const std::string versions = "It speaks core version " + number(wanted) + ", and this app version " + number(own) + ".";
        if (wanted > own && hasApp(record.version, wanted)) {
            add(Verdict::NeedsFirst, Reason::UpdateApp, "Update DriveLink to " + record.version + " first.", {}, record.version);
            return;
        }
        const auto fits = newestFitting(record.name, own);
        const auto instead = fits.empty() ? std::string{} : " The newest firmware that fits is " + fits + ".";
        if (m_options.allow_core_mismatch) {
            add(Verdict::FitsWithNote, Reason::CoreMismatchAllowed,
                "This app won't be able to operate the device afterwards. " + versions + instead, {}, fits);
        } else if (wanted > own) {
            add(Verdict::Refused, Reason::CoreNewer,
                "This app can't operate this firmware. Update DriveLink first. " + versions + instead, {}, fits);
        } else {
            add(Verdict::Refused, Reason::CoreOlder, "This app can't operate firmware this old. " + versions + instead, {}, fits);
        }
    }

    // The agent goes on running its old version after an upgrade, and takes no device of another core version.
    void agent(uint8_t core)
    {
        if (!m_installed.agent) {
            return;
        }
        const auto app_agent = m_installed.app.speaks.agent.value_or(m_installed.agent->agent);
        if (m_installed.agent->core != core || m_installed.agent->agent != app_agent) {
            add(Verdict::NeedsFirst, Reason::RestartAgent,
                "Update drivelink-agent on the robot and restart it. The restart disarms every device.");
        }
    }

    bool hasApp(const std::string &version, uint8_t core) const
    {
        const auto *const entry = m_options.index ? m_options.index->version(version) : nullptr;
        const auto *const app = entry && !entry->withdrawn ? entry->package(m_installed.app.system.name()) : nullptr;
        return app && app->record && app->record->kind == Kind::App && app->record->speaks.core == core;
    }

    std::string newestFitting(const std::string &image, uint8_t core) const
    {
        if (m_options.index) {
            for (const auto &entry : m_options.index->versions) { // newest first
                const auto *const package = entry.withdrawn ? nullptr : entry.package(image);
                if (package && package->record && package->record->speaks.core == core) {
                    return entry.version;
                }
            }
        }
        return {};
    }

    void memory(const PackageRecord &record, const InstalledController &now, std::optional<uint8_t> aux)
    {
        const bool same_image = now.image == record.target.image;
        const auto &needs = record.needs;
        if (needs.flash_mb && now.flash_mb && *now.flash_mb < *needs.flash_mb) {
            add(Verdict::Refused, Reason::TooLittleFlash,
                "This firmware needs " + number(*needs.flash_mb) + " MB of flash, and the board has " + number(*now.flash_mb) + " MB.",
                aux);
        } else if (needs.flash_mb && !now.flash_mb && !same_image) {
            add(Verdict::FitsWithNote, Reason::FlashUnknown,
                "This firmware needs " + number(*needs.flash_mb) + " MB of flash. Check that the board has it.", aux);
        }
        if (!needs.psram.empty() && now.psram && *now.psram != needs.psram) {
            add(Verdict::Refused, Reason::OtherPsram, "This firmware needs " + needs.psram + " PSRAM, which the board doesn't have.", aux);
        } else if (!needs.psram.empty() && !now.psram && !same_image) {
            add(Verdict::FitsWithNote, Reason::PsramUnknown,
                "This firmware starts only on a board with " + needs.psram + " PSRAM. Check that the board has it.", aux);
        }
    }

    void loader(const PackageRecord &record, const InstalledMain &now)
    {
        const auto &needs = record.needs;
        if (needs.loader_boot_abi && now.loader_boot_abi && *now.loader_boot_abi < *needs.loader_boot_abi) {
            add(Verdict::NeedsFirst, Reason::UpdateLoader, "The board's loader is too old: install the loader with the firmware over USB.");
        } else if (needs.loader_boot_abi && !now.loader_boot_abi) {
            add(Verdict::FitsWithNote, Reason::LoaderUnknown,
                "The board's loader can't be read. If it is too old, the update goes back by itself, and the loader has "
                "to be installed over USB.");
        }
    }

    // The record of what the main runs now, if the index has it.
    const PackageRecord *runningRecord(const InstalledMain &now) const
    {
        const auto *const entry = m_options.index ? m_options.index->version(now.version) : nullptr;
        const auto *const package = entry ? entry->package(now.image) : nullptr;
        return package && package->record ? &*package->record : nullptr;
    }

    std::optional<uint8_t> auxLinkOf(const InstalledMain &now) const
    {
        const auto *const running = runningRecord(now);
        return running ? running->speaks.aux_link : std::nullopt;
    }

    void settings(const PackageRecord &record, const InstalledMain &now)
    {
        if (!now.saved_layout || !record.stores) {
            return;
        }
        auto layout = now.layout_format;
        auto instances = now.instances_format;
        if (const auto *const running = runningRecord(now); running && running->stores) {
            layout = layout.value_or(running->stores->layout.writes);
            instances = instances.value_or(running->stores->instances.writes);
        }
        const auto unreadable = [](const std::optional<uint8_t> &format, const StoredFormat &stored) {
            return format && std::ranges::find(stored.reads, *format) == stored.reads.end();
        };
        const auto changes = [](const std::optional<uint8_t> &format, const StoredFormat &stored) {
            return format && *format != stored.writes;
        };
        const auto &stores = *record.stores;
        if (unreadable(layout, stores.layout) || unreadable(instances, stores.instances)) {
            add(Verdict::FitsWithNote, Reason::SettingsLost,
                "This firmware can't read the configuration saved on the device and starts with the factory layout.");
        } else if (changes(layout, stores.layout) || changes(instances, stores.instances)) {
            add(Verdict::FitsWithNote, Reason::SettingsFormat,
                "This firmware saves the configuration in another format, which the installed version may not read.");
        } else if ((!layout || !instances) && isOlder(record.version, now.version)) {
            add(Verdict::FitsWithNote, Reason::SettingsUnknown,
                "This older firmware may not be able to read the configuration saved on the device.");
        }
    }

    // The main compares the same, but only once it runs.
    void wiring(const InstalledAux &now, const PackageRecord &record)
    {
        const auto wired = now.bus;
        const auto built = record.target.bus;
        if (wired && built && !fitsBus(*wired, *built)) {
            const auto text = [](const AuxBus &bus) {
                return bus.i2c ? "I2C" + (bus.clock_hz == 0 ? std::string() : " with " + number(bus.clock_hz / 1000) + " kHz") : std::string("SPI");
            };
            add(Verdict::Refused, Reason::OtherBus,
                "This firmware is for an aux on " + text(*built) + ", and aux " + number(now.instance) + " is on " + text(*wired) + ".",
                now.instance);
        }
    }

    void silent(const InstalledAux &aux, const PackageRecord &main, Verdict level)
    {
        add(level, Reason::UpdateAux,
            "Aux " + number(aux.instance) + " doesn't answer, so it can't be updated with the main controller. ARM is blocked until it has " +
                main.version + ".",
            aux.instance, main.version);
    }

    // An aux that isn't part of this installation: another version than the main's blocks ARM.
    void keptAux(const InstalledAux &aux, const PackageRecord &main)
    {
        // Main builds between two releases have the same numbers, but the aux link may have changed between them.
        const auto link = m_installed.main ? auxLinkOf(*m_installed.main) : std::nullopt;
        const bool other_link = link && main.speaks.aux_link && *link != *main.speaks.aux_link;
        const auto level = m_options.keep_auxes ? Verdict::FitsWithNote : Verdict::NeedsFirst;
        if (aux.version.empty()) {
            silent(aux, main, level);
        } else if (!sameNumbers(aux.version, main.version) || other_link) {
            add(level, Reason::UpdateAux,
                "Aux " + number(aux.instance) + " has to be updated to " + main.version + " too: ARM is blocked until it is.",
                aux.instance, main.version);
        } else if (!aux.exact_version ? channelOf(main.version) != Channel::Release : aux.version != main.version) {
            otherBuild(aux.instance);
        }
    }

    void besideMain(uint8_t instance, const PackageRecord &record, const std::string &main,
                    const std::optional<uint8_t> &main_link)
    {
        const bool other_link = main_link && record.speaks.aux_link && *main_link != *record.speaks.aux_link;
        if (!sameNumbers(record.version, main) && isOlder(record.version, main)) {
            add(Verdict::NeedsFirst, Reason::UpdateAux,
                "The main controller has " + main + ". Aux " + number(instance) + " needs that version too: another one blocks ARM.",
                instance, main);
        } else if (!sameNumbers(record.version, main) || other_link) {
            add(Verdict::NeedsFirst, Reason::UpdateMain,
                "The main controller has " + main + ". Update it to " + record.version + " first: another version blocks ARM.",
                instance, record.version);
        } else if (record.version != main) {
            otherBuild(instance);
        }
    }

    void otherBuild(uint8_t instance)
    {
        add(Verdict::FitsWithNote, Reason::AuxOtherBuild,
            "Aux " + number(instance) + " may be from another build than the main controller. Install both from the same version.",
            instance);
    }

    // The core version of this app, or of the one that is installed first.
    uint8_t newestCore() const
    {
        const auto *const update = result.find(Reason::UpdateApp);
        const auto *const entry = update && m_options.index ? m_options.index->version(update->version) : nullptr;
        const auto *const app = entry ? entry->package(m_installed.app.system.name()) : nullptr;
        return app && app->record ? app->record->speaks.core.value_or(appCore()) : appCore();
    }

    // Whether the host can update a main of this core version over its link. An older one takes only the update itself
    // (distribution/D-1), so its auxes wait for it, and the agent takes none of them yet (DU8).
    bool updates(uint8_t core) const
    {
        if (core >= protocol::core_wire::kVersion) {
            return core <= newestCore();
        }
        return !m_installed.agent && updatesCore(core);
    }

    // The ways of the record that can work here. OTA and the aux updates need the link to the main.
    std::vector<Method> methods(const PackageRecord &record, bool link, const std::optional<uint8_t> &core,
                                std::optional<uint8_t> aux)
    {
        auto found = record.methods;
        std::erase_if(found, [link](Method method) { return !link && method != Method::SerialRom && method != Method::Dfu; });
        if (found.empty()) {
            add(Verdict::Refused, Reason::NoMethod,
                core && !link ? "The device's core version " + number(*core) +
                                    " can't be updated over its link, and this file can't be written over a cable."
                              : "There is no way to install this file here. Use a package instead of a single image.",
                aux);
        } else if (!link && core && found.size() != record.methods.size()) {
            add(Verdict::FitsWithNote, Reason::CableOnly,
                "The device speaks core version " + number(*core) + ", so this works only over a cable.", aux);
        }
        return found;
    }

    const Installed &m_installed;
    const AssessOptions &m_options;
    Assessment result;
};

} // namespace

const char *verdictName(Verdict verdict) noexcept
{
    static constexpr std::array names{"fits", "fits_with_note", "needs_first", "refused"};
    return names[static_cast<size_t>(verdict)];
}

const char *reasonName(Reason reason) noexcept
{
    static constexpr std::array names{"other_mcu", "other_board", "other_bus", "other_system", "core_newer", "core_older",
                                      "too_little_flash", "other_psram", "withdrawn", "no_method", "update_app",
                                      "restart_agent", "update_loader", "update_main", "update_aux",
                                      "core_mismatch_allowed", "core_unknown", "confirm_board", "cable_only", "other_image",
                                      "psram_unknown", "flash_unknown", "loader_unknown", "settings_lost",
                                      "settings_format", "settings_unknown", "older_version", "aux_other_build",
                                      "local_file", "boards_need_update", "agent_needs_restart"};
    static_assert(names.size() == static_cast<size_t>(Reason::AgentNeedsRestart) + 1);
    return names[static_cast<size_t>(reason)];
}

const Finding *Assessment::find(Reason reason) const
{
    return findBy(findings, reason, &Finding::reason);
}

bool fitsBus(const AuxBus &wired, const AuxBus &built) noexcept
{
    return wired.i2c == built.i2c && (built.clock_hz == 0 || built.clock_hz == wired.clock_hz);
}

InstalledMain installedMain(const DeviceInfo &info)
{
    InstalledMain main;
    main.mcu = info.platform.mcu_kind;
    main.board = info.platform.board_id;
    main.version = info.firmware_version;
    main.image = info.image;
    main.core = info.protocol_version;
    return main;
}

std::optional<Candidate> candidateOf(const IndexVersion &version, std::string_view name)
{
    const auto *const package = version.package(name);
    if (!package || !package->record) {
        return std::nullopt;
    }
    return Candidate{*package->record, false, version.withdrawn};
}

Assessment assess(const Installed &installed, const Wanted &wanted, const AssessOptions &options)
{
    const auto check = [](const Candidate &candidate, bool aux) {
        if (candidate.record.kind != Kind::Firmware || candidate.record.target.aux != aux) {
            throw std::invalid_argument(candidate.record.name + " is in the wrong place of an installation");
        }
    };
    Assessor assessor(installed, options);
    if (wanted.main) {
        check(*wanted.main, false);
        assessor.main(*wanted.main, wanted.auxes);
    }
    for (const auto &aux : wanted.auxes) {
        check(aux.firmware, true);
        assessor.aux(aux, wanted.main);
    }
    return assessor.finish();
}

Assessment assessApp(const Installed &installed, const Candidate &app)
{
    if (app.record.kind != Kind::App) {
        throw std::invalid_argument(app.record.name + " isn't the app");
    }
    const AssessOptions options;
    Assessor assessor(installed, options);
    assessor.app(app);
    return assessor.finish();
}
} // namespace drivelink::update
