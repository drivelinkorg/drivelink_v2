#include "drivelink/update/device.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <thread>

#include "drivelink/agent.hpp"
#include "drivelink/buffers.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "drivelink/protocol/gen/type_bus_spi.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"

namespace drivelink::update {
namespace {
namespace aux = protocol::defs::link_aux;
namespace bus_i2c = protocol::defs::bus_i2c;
namespace bus_sim = protocol::defs::bus_sim;

constexpr uint8_t kArmed = 1, kFault = 2, kUnsaved = 8; // StatusFrame: arm_state, and the bit nvs_dirty of flags (core.md)
constexpr uint8_t kRunning = 0;                // Instance::state
constexpr uint32_t kI2c = 2, kBootloader = 1;  // link.aux: transport, program

// A parameter of a bus. Nothing when the device refuses it, as for a bus that isn't there.
std::optional<uint32_t> parameter(Client &client, const Ref &ref)
{
    try {
        return client.get(std::array{ref}).values.at(0);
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
        const auto clock = parameter(client, {type, instance, bus_i2c::kClockHz});
        return clock ? std::optional(AuxBus{true, *clock}) : std::nullopt;
    }
    if (type == bus_sim::kTypeId) { // vdev's
        const auto transport = parameter(client, {type, instance, bus_sim::kTransport});
        return transport ? std::optional(*transport == kI2c ? AuxBus{true, 400'000} : AuxBus{}) : std::nullopt;
    }
    return std::nullopt;
}

// What the aux said of itself in HELLO. These are signals, which the device only streams: this borrows a free
// subscription group for a moment.
class Hello
{
  public:
    enum : size_t { LinkVersion, Version, Mcu, Program, Board, ReplyAge, Count };

    Hello(Client &client, const Instance &aux_instance) : m_client(client), m_group(freeGroup(client))
    {
        std::array<Ref, Count> refs;
        for (size_t i = 0; i < Count; ++i) {
            constexpr std::array items{aux::kLinkVersion, aux::kFwVersion, aux::kMcu, aux::kProgram, aux::kBoardId,
                                            aux::kReplyAgeUs};
            refs[i] = {aux_instance.type, aux_instance.instance, items[i]};
        }
        try {
            // It sends from here on. Another mutation would change the epoch.
            const auto set = client.subConfigure(m_group, aux_instance.loop, 1, refs);
            const auto buffer = client.session().subscribeBuffer(m_group, set.epoch, Count, 8, set.generation);
            wait(*buffer);
        } catch (const Error &error) {
            if (error.kind != ErrorKind::Rejected) { // a lost reply too: the device may send
                giveBack();
            } else if (error.detail == static_cast<uint8_t>(protocol::defs::Detail::Capacity)) {
                noGroup(); // an agent shows only the groups of its own client as used
            }
            throw;
        } catch (...) {
            giveBack();
            throw;
        }
        giveBack();
    }
    uint32_t operator[](size_t i) const { return m_sample.values[i]; }
    // It answers now. The main keeps what HELLO said also when the aux is gone. A HELLO of another link version has no board.
    bool answers() const { return m_sample.values[LinkVersion] != 0 && m_sample.values[Board] != 0 && m_sample.values[ReplyAge] < kFreshUs; }

  private:
    static constexpr uint32_t kFreshUs = 500'000;

    [[noreturn]] static void noGroup()
    {
        throw UpdateError(Code::NoGroup, "the auxes can't be read: every subscription group of the device is in use");
    }
    static uint8_t freeGroup(Client &client)
    {
        for (const auto &group : client.groups().groups) {
            if (group.kind == GroupKind::Subscription && !group.configured) {
                return group.id;
            }
        }
        noGroup();
    }
    void wait(const GroupBuffer &buffer)
    {
        // An aux that restarts, or whose main has just started, needs a moment.
        const auto start = std::chrono::steady_clock::now();
        for (bool any = false;;) {
            any = buffer.latest(m_sample) || any;
            const auto waited = std::chrono::steady_clock::now() - start;
            if (any && (answers() || waited > std::chrono::seconds(1))) {
                return;
            }
            if (waited > std::chrono::seconds(3)) {
                throw Error(ErrorKind::Timeout, "the device sent no values of its auxes");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    void giveBack() noexcept
    {
        for (int attempt = 0; attempt < 2; ++attempt) {
            try {
                m_client.session().removeBuffer(m_group);
                (void)m_client.groupClear(m_group, false);
                return;
            } catch (const Error &error) {
                if (error.kind != ErrorKind::Timeout) {
                    return; // the link is gone, and the group with the device's next start
                }
            } catch (const std::exception &) {
                return;
            }
        }
    }

    Client &m_client;
    uint8_t m_group;
    GroupSample m_sample;
};

AuxNode readAux(Client &client, const Instance &instance)
{
    AuxNode node;
    node.label = instance.label;
    node.installed.instance = instance.instance;
    if (const auto wiring = parameter(client, {aux::kTypeId, instance.instance, aux::kBus})) {
        node.installed.bus = busOf(client, *wiring);
    }
    if (instance.state != kRunning) {
        return node;
    }
    const Hello hello(client, instance);
    if (!hello.answers()) {
        return node;
    }
    const auto version = hello[Hello::Version];
    node.installed.version = std::to_string(version >> 16U) + "." + std::to_string((version >> 8U) & 0xFFU) + "." +
                             std::to_string(version & 0xFFU);
    node.installed.mcu = static_cast<uint16_t>(hello[Hello::Mcu]);
    node.installed.board = static_cast<uint16_t>(hello[Hello::Board]);
    node.bootloader = hello[Hello::Program] == kBootloader;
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
    device.armed = status.arm_state == kArmed;
    device.fault = status.arm_state == kFault;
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
