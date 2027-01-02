#include "drivelink/update/updater.hpp"

#include <algorithm>
#include <stdexcept>

#include "dfu_method.hpp"
#include "drivelink/update/backup.hpp"

namespace drivelink::update {

Updater::Updater(InstalledApp app, Source source, Folders folders, Methods methods)
    : m_app(std::move(app)), m_source(std::move(source)), m_folders(std::move(folders)), m_methods(methods),
      m_channels(m_folders.state, m_source.keys, m_source.http), m_kept(m_folders.state / "boards"), m_cache(m_folders.cache, CacheOptions{.http = m_source.http, .free_space = {}})
{
}

Listing Updater::list(Channel channel, const CancelCheck &cancelled) const
{
    try {
        return {m_channels.refresh(channel, m_source.address(channel), cancelled), {}};
    } catch (const UpdateError &error) {
        if (error.code == Code::Server && error.http_status == 404) {
            throw UpdateError(Code::NoVersion, "nothing is published in the channel " + std::string(channelName(channel)) + " yet");
        }
        if (error.code != Code::Network && error.code != Code::Server) {
            throw;
        }
        auto kept = m_channels.last(channel);
        if (!kept) {
            throw;
        }
        return {std::move(*kept), error.what()};
    }
}

Plan Updater::plan(const Device &device, const Request &request, const Index *index) const
{
    return makePlan(m_app, device, request, index, m_methods);
}

std::optional<FoundBoard> Updater::shown(const std::string &port) const
{
    std::vector<FoundBoard> found;
    for (const auto &method : m_methods) {
        if (overCable(method->id()) && method->takes(port)) {
            std::ranges::copy_if(method->find(), std::back_inserter(found),
                                 [&port](const FoundBoard &board) { return board.port == port || port == kDfuScheme; });
        }
    }
    if (found.size() > 1) {
        throw UpdateError(Code::OtherDevice, "several boards are in their USB loader. Name one of them: " + found[0].port + " or " + found[1].port);
    }
    return found.empty() ? std::nullopt : std::optional(std::move(found.front()));
}

FoundBoard Updater::look(const std::string &port, bool give_driver, const MethodReport &progress, const CancelCheck &cancelled) const
{
    for (const auto &method : m_methods) {
        if (!method->takes(port)) {
            continue;
        }
        if (auto board = method->look(port, give_driver, progress, cancelled)) {
            return std::move(*board);
        }
    }
    throw UpdateError(Code::Port, port + " isn't a serial port of this computer");
}

Plan Updater::planBoard(const std::string &port, const FoundBoard *board, const std::string &id, const Request &request,
                        const Index *index) const
{
    // The serial of an STM32 is its ID.
    const auto named = id.empty() && port.starts_with(kDfuScheme) ? boardId(port.substr(kDfuScheme.size())) : id;
    const auto kept = m_kept.find(board ? board->id : named);
    return update::planBoard(m_app, port, board, request, index, kept ? &*kept : nullptr, m_methods);
}

std::vector<FirmwarePackage> Updater::load(const Plan &plan, const RunOptions &options) const
{
    size_t step = 0;
    while (step < plan.steps.size() && plan.steps[step].kind != StepKind::Download) {
        ++step;
    }
    uint64_t before = 0;
    uint64_t size = 0;
    for (const auto &item : plan.items) {
        size += item.download ? item.download->size : 0;
    }
    std::vector<FirmwarePackage> firmware;
    for (const auto &item : plan.items) {
        if (!item.download) {
            firmware.push_back(*item.file);
            continue;
        }
        auto download = *item.download;
        if (m_source.moved) {
            download.url = m_source.moved(download.url);
        }
        m_cache.fetch(download,
                      [&](uint64_t done, uint64_t) {
                          if (options.progress) {
                              options.progress(step, {"download", before + done, size});
                          }
                      },
                      options.cancelled);
        before += item.download->size;
        firmware.push_back(openPackage(m_cache.read(*item.download), &item.firmware.record));
    }
    return firmware;
}

// The device is still the one that the plan was made for.
void Updater::check(const Plan &plan, const Device &device) const
{
    if (device.info.device_id != plan.device) {
        throw UpdateError(Code::OtherDevice, "another device answers than the one the plan was made for");
    }
    if (device.armed) {
        throw UpdateError(Code::Armed, "the device is armed");
    }
}

// The device itself, while it still answers: whether it is the right one, and the backup.
void Updater::prepare(const Plan &plan, const Link &link, const RunOptions &options, RunResult &result) const
{
    Session session(link.endpoint, link.options);
    Client client(session);
    const auto device = readDevice(client);
    check(plan, device);
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        if (plan.steps[i].kind != StepKind::Backup) {
            continue;
        }
        auto path = options.backup_file;
        if (path.empty()) {
            path = backupPath(m_folders.backups, device.info,
                              std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
        }
        writeBackup(path, readConfiguration(client));
        result.backup = path;
        result.done.push_back({i, "The configuration is saved."});
    }
}

RunResult Updater::run(const Plan &plan, const std::vector<FirmwarePackage> &firmware, const Link &link,
                       const RunOptions &options) const
{
    if (plan.refused()) {
        throw UpdateError(Code::Refused, plan.assessment.findings.front().text);
    }
    if (const auto *const step = plan.usersStep()) {
        throw UpdateError(Code::NeedsFirst, step->text);
    }
    if (firmware.size() != plan.items.size()) {
        throw std::invalid_argument("the firmware isn't that of the plan");
    }
    RunResult result;
    Link open = link;
    open.options.update_mode = true;
    if (plan.port.empty()) {
        prepare(plan, open, options, result);
    } else if (plan.port != link.endpoint || plan.items.at(0).board.empty()) {
        throw std::invalid_argument("a plan for a board runs at its port, and only once the board is known");
    }
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const auto &step = plan.steps[i];
        if (step.kind != StepKind::Install) {
            continue;
        }
        if (!step.item || !step.method) {
            throw std::invalid_argument("an installation needs its item and its method");
        }
        const size_t at = *step.item;
        const auto &item = plan.items.at(at);
        const auto *const method = methodOf(m_methods, *step.method);
        const bool cable = overCable(*step.method);
        bool changed = false; // by a cable method
        bool complete = false;
        try {
            if (options.cancelled && options.cancelled()) {
                throw UpdateError(Code::Cancelled, "cancelled");
            }
            const Job job{item, firmware.at(at), item.aux ? link : open,
                          [&](const MethodProgress &progress) {
                              if (options.progress) {
                                  options.progress(i, progress);
                              }
                          },
                          options.cancelled,
                          [&](const std::string &board) {
                              const auto &target = item.firmware.record;
                              m_kept.keep({board, target.target.image, target.version, item.firmware.local, item.erase_all});
                              changed = true;
                              complete = false;
                          },
                          [&](const std::string &board) {
                              m_kept.drop(board);
                              complete = true;
                          }};
            result.done.push_back({i, method->run(job)});
            if (!cable && !item.aux) {
                m_kept.drop(boardIdOf(plan.device)); // what was cut before is done another way
            }
        } catch (const UpdateError &error) {
            // Once it writes, what the board is left with matters more than the cause.
            auto next = nextStep(error.code);
            if (error.code == Code::HeldBack) {
                // It runs: a restart would undo the update.
            } else if (complete) {
                next = "Everything is on the board. Press RESET on it. If it still doesn't answer, install another version.";
            } else if (changed) {
                next.clear();
            }
            if (next.empty() && cable && !changed) {
                next = "Nothing was changed.";
            }
            result.failure = {i, std::current_exception(), next.empty() ? method->afterFailure(item) : next};
            break;
        } catch (const Error &) {
            result.failure = {i, std::current_exception(), cable && !changed ? "Nothing was changed. Check the device and its cable, then run it again." : method->afterFailure(item)};
            break;
        }
    }
    return result;
}

bool listIsOld(const UpdateError &error) { return error.code == Code::Server && error.http_status == 404; }
} // namespace drivelink::update
