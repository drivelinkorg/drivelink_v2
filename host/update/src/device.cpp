#include "drivelink/update/device.hpp"

#include <algorithm>
#include <fstream>

#include "drivelink/agent.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "drivelink/protocol/gen/type_bus_spi.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/update/package.hpp"

namespace drivelink::update {
namespace {
namespace aux = protocol::defs::link_aux;
namespace bus_i2c = protocol::defs::bus_i2c;
namespace bus_sim = protocol::defs::bus_sim;

constexpr uint8_t kDisarmed = 0, kUnsaved = 8; // StatusFrame: arm_state, and the bit nvs_dirty of flags (core.md)
constexpr uint32_t kI2c = 2, kBootloader = 1;  // link.aux: transport, program

// Values of one instance. Nothing when the device refuses them, as for an instance that failed to start.
std::optional<std::vector<uint32_t>> values(Client &client, uint8_t type, uint8_t instance, std::initializer_list<uint16_t> items)
{
    std::vector<Ref> refs;
    for (const auto item : items) {
        refs.push_back({type, instance, item});
    }
    try {
        return client.get(refs).values;
    } catch (const Error &error) {
        if (error.kind != ErrorKind::Rejected) {
            throw;
        }
        return std::nullopt;
    }
}

// How the auxes of a bus are wired, from its wiring reference.
std::optional<AuxBus> busOf(Client &client, uint32_t ref)
{
    const auto type = static_cast<uint8_t>(ref >> 8U);
    const auto instance = static_cast<uint8_t>(ref);
    if (type == protocol::defs::bus_spi::kTypeId) {
        return AuxBus{};
    }
    if (type == bus_i2c::kTypeId) {
        const auto clock = values(client, type, instance, {bus_i2c::kClockHz});
        return clock ? std::optional(AuxBus{true, clock->at(0)}) : std::nullopt;
    }
    if (type == bus_sim::kTypeId) { // vdev's
        const auto transport = values(client, type, instance, {bus_sim::kTransport});
        return transport ? std::optional(transport->at(0) == kI2c ? AuxBus{true, 400'000} : AuxBus{}) : std::nullopt;
    }
    return std::nullopt;
}

AuxNode readAux(Client &client, const Instance &instance)
{
    AuxNode node;
    node.label = instance.label;
    node.installed.instance = instance.instance;
    if (const auto wiring = values(client, aux::kTypeId, instance.instance, {aux::kBus})) {
        node.bus = busOf(client, wiring->at(0));
    }
    const auto hello = values(client, aux::kTypeId, instance.instance,
                              {aux::kLinkVersion, aux::kFwVersion, aux::kMcu, aux::kProgram, aux::kBoardId});
    if (!hello || hello->at(0) == 0) {
        return node;
    }
    const auto version = hello->at(1);
    node.installed.version = std::to_string(version >> 16U) + "." + std::to_string((version >> 8U) & 0xFFU) + "." +
                             std::to_string(version & 0xFFU);
    node.installed.mcu = static_cast<uint16_t>(hello->at(2));
    node.installed.board = static_cast<uint16_t>(hello->at(4));
    node.bootloader = hello->at(3) == kBootloader;
    return node;
}

#ifndef _WIN32
// A value of /etc/os-release, without its quotes.
std::string osRelease(std::string_view key)
{
    std::ifstream file("/etc/os-release");
    for (std::string line; std::getline(file, line);) {
        if (line.starts_with(key) && line.size() > key.size() && line[key.size()] == '=') {
            auto value = line.substr(key.size() + 1);
            std::erase(value, '"');
            return value;
        }
    }
    return {};
}
#endif

System ownSystem()
{
#if defined(__aarch64__) || defined(_M_ARM64)
    const std::string arch = "arm64";
#else
    const std::string arch = "amd64";
#endif
#ifdef _WIN32
    return {"windows", "", arch};
#else
    return {osRelease("ID"), osRelease("VERSION_ID"), arch};
#endif
}
} // namespace

const AuxNode *Device::aux(std::string_view name) const
{
    const auto found = std::ranges::find_if(auxes, [name](const AuxNode &node) {
        return node.label == name ||
               std::to_string(aux::kTypeId) + ":" + std::to_string(node.installed.instance) == name;
    });
    return found == auxes.end() ? nullptr : &*found;
}

const AuxNode *Device::aux(uint8_t instance) const
{
    const auto found = std::ranges::find_if(auxes, [instance](const AuxNode &node) { return node.installed.instance == instance; });
    return found == auxes.end() ? nullptr : &*found;
}

Device readDevice(Client &client)
{
    Device device;
    device.info = client.info();
    if (client.session().agentHello()) {
        device.agent = InstalledAgent{agent::kVersion, protocol::core_wire::kVersion}; // it takes no other
    }
    if (device.info.update_only) {
        return device;
    }
    const auto status = client.waitForFreshStatusAtDeviceRate();
    device.armed = status.arm_state != kDisarmed;
    device.unsaved = (status.flags & kUnsaved) != 0;
    for (const auto &instance : client.instances()) {
        if (instance.type == aux::kTypeId) {
            device.auxes.push_back(readAux(client, instance));
        }
    }
    return device;
}

std::optional<InstalledAgent> refusingAgent(const Error &error)
{
    return error.agent_version == 0 ? std::nullopt : std::optional(InstalledAgent{error.agent_version, error.agent_core});
}

InstalledApp ownApp(std::string version) { return {std::move(version), ownSpeaks(), ownSystem()}; }

Installed installedOn(const InstalledApp &app, const Device &device)
{
    Installed installed{app, device.agent, installedMain(device.info), {}};
    for (const auto &node : device.auxes) {
        installed.auxes.push_back(node.installed);
    }
    return installed;
}
} // namespace drivelink::update
