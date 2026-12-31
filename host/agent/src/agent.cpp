#include "agent.hpp"
#include "mdns.hpp"
#include "groups.hpp"
#include "history.hpp"
#include "lease.hpp"
#include "lookup.hpp"
#include "pacer.hpp"
#include "version.hpp"
#include "drivelink/agent.hpp"
#include "drivelink/client.hpp"
#include "drivelink/link.hpp"
#include "drivelink/session.hpp"
#include "drivelink/time.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include "drivelink/protocol/scanner.hpp"
#include <asio.hpp>
#include <unistd.h>
#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace drivelink::agent
{
namespace
{
namespace p = protocol;
namespace defs = protocol::defs;
namespace msg = protocol::defs::msg;

constexpr size_t kMaxClients = 64;          // accepted (helloed) connections
constexpr size_t kMaxDeviceClients = 16;    // device connections per device (a ClientList fits one frame)
constexpr size_t kMaxConnections = 128;     // including those still before Hello
constexpr size_t kStreamQueueLimit = size_t{256} * 1024; // drop stream frames above this
constexpr size_t kQueueLimit = size_t{4} * 1024 * 1024;  // close a client that falls this far behind
constexpr unsigned kClientInflight = 32;         // forwarded requests per client (DISARM exempt)
constexpr auto kCloseDeadline = std::chrono::milliseconds(1000); // flush time for a Closing event
// Core requests at a device at a time (DISARM and the few that the Session's own services send come on top).
// The device's command queue holds 8 and refuses more, whoever sent them; half of it loses no throughput.
constexpr size_t kDeviceWindow = 4;
// The Session has room for so many requests of any kind, and for one DISARM more.
constexpr size_t kSessionRequests = 128;
// Diag queries at a device at a time. The rest of the Session's room is for the core requests above, the
// Session's own services and DISARMs, so diag queries never cost another client's request its place.
constexpr size_t kDeviceDiag = 96;
// Shutdown: how long the DISARMs, the closing clients and the devices still
// opening may take. Inside the service's TimeoutStopSec (deploy/), whatever the
// request timeout is.
constexpr auto kStopBudget = std::chrono::milliseconds(10000);
constexpr auto kStopPoll = std::chrono::milliseconds(10);
constexpr size_t kMaxListPages = 64;
constexpr auto kClockPeriod = std::chrono::milliseconds(500); // how often a changed clock model is sent
constexpr auto kDetectTimeout = std::chrono::milliseconds(2500); // > 1 full round of 8 baud rates, short enough for reconnect/shutdown
constexpr auto kRebootSilence = std::chrono::milliseconds(2000); // serial: reconnect if no Boot arrives after REBOOT
constexpr auto kLivenessSilence = std::chrono::milliseconds(3000); // probe if no frames/replies arrive for this long
constexpr size_t kMaxEventBody = p::kMaxPayload - 2;           // agent_event: version | event | body
constexpr uint8_t kCoreVersion = p::core_wire::kVersion;

uint8_t u8(defs::Result r) { return static_cast<uint8_t>(r); }
uint8_t u8(defs::Detail d) { return static_cast<uint8_t>(d); }
bool accepted(uint8_t result) { return result == u8(defs::Result::Ok) || result == u8(defs::Result::PendingReboot); }

void log(const std::string &line) { std::cerr << "drivelink-agent: " << line << std::endl; }

Bytes frame(uint8_t type, std::span<const uint8_t> payload)
{
    Bytes out(p::frameSize(payload.size()));
    if (!p::encodeFrame(out.data(), out.size(), type, payload.data(), payload.size()))
    {
        throw std::length_error("frame payload of " + std::to_string(payload.size()) + " bytes exceeds MAX_PAYLOAD");
    }
    return out;
}
Bytes coreReply(uint8_t seq, uint8_t family, uint8_t op, uint8_t result, uint8_t detail, std::span<const uint8_t> body = {})
{
    Bytes out{kCoreVersion, seq, family, op, result, detail};
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
// A device id of all zeros means no device has been seen on this endpoint yet.
bool knownDevice(const p::DeviceId &id)
{
    return std::any_of(id.begin(), id.end(), [](uint8_t b) { return b != 0; });
}

// Asks the device to confirm its link trial, once more when the reply was lost.
LinkConfirmation confirmLinkTrialTwice(drivelink::Client &client, const p::DeviceId &expected_id)
{
    const auto conf = confirmLinkTrial(client, expected_id);
    return conf == LinkConfirmation::Unconfirmed ? confirmLinkTrial(client, expected_id) : conf;
}

uint64_t unixMs()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}
std::string clipped(const std::string &s, size_t max) { return s.size() <= max ? s : s.substr(0, max); }
} // namespace

struct Device;
struct Connection;

struct Agent::Impl
{
    AgentConfig config;
    asio::io_context io;
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> work;
    asio::ip::tcp::acceptor acceptor{io};
    asio::signal_set signals{io};
    std::vector<std::unique_ptr<Device>> devices;
    std::map<uint64_t, std::shared_ptr<Connection>> clients;
    uint64_t next_client = 1;
    uint16_t next_wire = 0;
    bool stopping = false;
    std::unique_ptr<Advertiser> advertiser; // mDNS, LAN binds only (run() to shutdown())

    explicit Impl(AgentConfig c); // below Device, which the constructor needs complete
    ~Impl();
    void accept();
    size_t helloed() const;
    void shutdown();
    void awaitStops(std::chrono::steady_clock::time_point deadline);
    agent::DeviceRecord record(const Device &d) const;
    DeviceLookup findDevice(const std::string &name) const;
    uint16_t allocWireId(); // nonzero, not used by an open connection
    Connection *client(uint64_t id) const;
};

struct Connection : std::enable_shared_from_this<Connection>
{
    enum class State { AwaitHello, Lobby, Device, Closed };
    Agent::Impl &agent;
    asio::ip::tcp::socket socket;
    uint64_t id;
    uint16_t wire_id = 0; // client_id on the wire
    std::string name;
    uint8_t kind = 0; // AgentClientKind from the Hello
    State state = State::AwaitHello;
    struct Device *device = nullptr;
    p::Scanner scanner{p::kMaxPayload};
    std::array<uint8_t, 4096> input{};
    std::deque<std::shared_ptr<Bytes>> out;
    size_t out_bytes = 0;
    bool writing = false, close_after_write = false;
    asio::steady_timer hello_timer, close_timer;
    // Frames not passed on, by cause; one line in the log when it closes.
    struct Drops
    {
        uint64_t slow = 0;    // stream frames to a client that reads too slowly
        uint64_t refused = 0; // its frames without the lease or a group, invalid or not for the agent
        uint64_t full = 0;    // its command frames the device link had no room for
    } dropped;
    unsigned inflight = 0; // forwarded requests not yet answered

    Connection(Agent::Impl &a, asio::ip::tcp::socket s, uint64_t i)
        : agent(a), socket(std::move(s)), id(i), hello_timer(a.io), close_timer(a.io) {}
    void start();
    void read();
    void handle(const p::Scanner::Frame &f);
    void hello(const p::Scanner::Frame &f);
    void agentCommand(const p::Scanner::Frame &f);
    void deviceFrame(const p::Scanner::Frame &f);
    void send(uint8_t type, std::span<const uint8_t> payload, bool stream = false);
    void sendAgent(uint8_t seq, uint8_t op, uint8_t result, uint8_t detail, std::span<const uint8_t> body = {});
    void write();
    // reason: send a Closing event first (AgentCloseReason), 0 for none.
    void close(uint8_t reason = 0);
    bool closing() const { return state == State::Closed || close_after_write; }
    void finishClose();
};

// A core request to a device, of a client or of the agent itself.
struct DeviceRequest
{
    uint8_t family = 0, op = 0;
    Bytes body;
    // Runs on the agent thread: the device's answer, or an Error, also when the request never left the agent.
    // Not when the link changed meanwhile.
    Completion<Reply> done;
    // Asked again when its turn comes: the detail of the Busy that refuses it now, or nullopt to send it.
    std::function<std::optional<defs::Detail>()> refusal = {};
    std::chrono::steady_clock::time_point expires = {}; // refused if it still waits then
    bool own = false;                                   // the agent's: answered or given up by `expires`, wherever it is
    bool isArm() const
    {
        return family == static_cast<uint8_t>(defs::Family::System) && op == static_cast<uint8_t>(defs::SystemOp::Arm);
    }
    bool isCommandGroup() const
    {
        return family == static_cast<uint8_t>(defs::Family::Group) &&
               (op == static_cast<uint8_t>(defs::GroupOp::CmdConfig) || op == static_cast<uint8_t>(defs::GroupOp::CmdClear));
    }
};

struct Device
{
    Agent::Impl &agent;
    DeviceConfig config;
    std::shared_ptr<Session> session; // shared so in-flight work can't outlive it
    uint64_t observer = 0;
    bool online = false, connecting = false, losing = false;
    uint64_t link = 0;         // bumps on every online/offline transition
    uint64_t generation = 0;   // the Session's boot generation last seen
    uint64_t map_generation = 0; // bumps on every GroupMap reset
    p::DeviceId device_id{};
    std::string name;
    unsigned last_baud = 0; // last serial rate found, passed as SessionOptions::last_baud hint
    uint16_t max_payload = p::kMaxPayload;
    GroupMap groups;
    std::array<std::set<uint8_t>, 2> clearing; // per Kind: slots with an agent CLEAR in flight
    std::set<std::shared_ptr<Connection>> clients;
    using Requests = Pacer<std::shared_ptr<DeviceRequest>>;
    Requests requests{kDeviceWindow};
    bool expiry_set = false; // expiry_timer runs, for the request that has waited longest
    size_t diag_inflight = 0;
    asio::steady_timer expiry_timer, retry, maintenance, clock_timer, reboot_timer, liveness_timer;
    std::thread connector;
    // The Session the connector is setting up, so shutdown can cancel it.
    std::mutex opening_mutex;
    std::weak_ptr<Session> opening;
    bool open_cancelled = false;
    std::string last_failure;
    std::chrono::steady_clock::time_point last_activity;
    uint64_t dropped = 0; // stream frames with no current owner; logged when it goes offline
    // A DISARM goes out at once. Only when the Session cannot admit another
    // (its reserved DISARM slot is taken while ordinary requests fill the
    // queue) does it wait, at most one per connection, and those waiting are
    // sent together as one DISARM when one in flight completes. The agent's
    // own DISARMs (a lease ending) are waiters with `done` and no client.
    struct Waiter
    {
        std::weak_ptr<Connection> client;
        uint8_t seq = 0, family = 0, op = 0;
        std::function<void()> done; // the agent's own: runs once the DISARM completed, answered or not
    };
    unsigned disarm_inflight = 0;
    std::vector<Waiter> disarm_next;
    // The lease (docs/protocol/agent.md, "The lease").
    Lease lease;
    uint64_t lease_serial = 0; // bumps on every lease end and link change; stale completions compare it
    LeaseEnd end;              // what an ending lease still waits for
    bool backstop = false;     // a DISARM for "armed with nobody holding the lease" is in flight
    struct TakeWaiter { std::weak_ptr<Connection> client; uint8_t seq = 0; };
    std::optional<TakeWaiter> take_waiter;
    // Status-stream arm state, history and the clock model sent to clients.
    std::optional<StatusArm> arm;
    History history;
    ClockModel clock_sent;

    Device(Agent::Impl &a, DeviceConfig c)
        : agent(a), config(std::move(c)), expiry_timer(a.io), retry(a.io), maintenance(a.io), clock_timer(a.io), reboot_timer(a.io),
          liveness_timer(a.io), history(a.config.history_size) {}
    ~Device() { if (connector.joinable()) { connector.join(); } }
    void open();
    void connected(std::shared_ptr<Session> s, const DeviceInfo &info, const GroupList &list, uint64_t observer_id, const std::shared_ptr<bool> &lost);
    void failed(const std::string &why);
    void offline(const std::string &why);
    void resetGroupsAndLease(uint8_t subscriptions, uint8_t commands);
    void linkLost();
    void stop();          // shutdown: the timers, and a DISARM when online
    bool stopped() const; // nothing opening, and no DISARM or ARM in flight
    void reportDrops();   // logs the dropped frames, if any, and starts over
    void cancelOpen();    // fails an open still running; no later one starts
    void frame(const Frame &f);
    void boot();
    void refreshPools();
    void refreshIdentity(bool after_boot = false);
    void heard() { last_activity = std::chrono::steady_clock::now(); } // the device sent something
    void scheduleLiveness(); // one check, at last_activity + kLivenessSilence
    void probeLiveness();
    void watchReboot();
    void cleanDirty();
    // Sends a CLEAR for every Dirty slot of `kind` without one in flight and
    // returns how many went out. `done` runs as each completes, answered or
    // not and also after a Boot, while the link is the same.
    unsigned clearDirty(Kind kind, const std::function<void()> &done = {});
    void scheduleMaintenance();
    // Every core request but DISARM goes through here: at once while the device has room, else in its owner's turn.
    void submit(ClientId owner, DeviceRequest request);
    void sendWaiting();
    void expireWaiting(); // refuses what has waited for the request timeout, and comes back for the next
    // Takes out the waiting requests that match(owner, request) and fails them with `why`: the device never saw them.
    template <class Match> void withdraw(const Error &why, Match match);
    void failUnsent(std::shared_ptr<DeviceRequest> request, Error why);
    // Forwarding: completions run on the agent thread.
    // false: refused locally (answered Busy) without reaching the device.
    // `after` runs on completion (answered or not) while the link is the same; `refusal` as in DeviceRequest.
    bool forwardCore(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op, Bytes body,
                     std::function<std::optional<defs::Detail>()> refusal = {}, std::function<void()> after = {});
    void forwardArm(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op, Bytes body);
    void forwardDiag(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op, Bytes body);
    void groupOp(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op, Bytes body);
    void listGroups(const std::shared_ptr<Connection> &c, uint8_t seq, uint16_t start);
    void commandFrame(const std::shared_ptr<Connection> &c, uint8_t vid, std::span<const uint8_t> payload);
    void release(const std::shared_ptr<Connection> &c);
    void disarm(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op);
    void disarmInternal(std::function<void()> done);
    bool sendDisarm(const std::vector<Waiter> &waiters); // false: not admitted
    // Lease
    void leaseTake(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op);
    void leaseRelease(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op);
    void endLease(ClientId old);
    void advanceEnd(); // CLEARs, then the grant, as `end` allows
    void finishLease();
    void announceLease(uint16_t holder, const std::string &holder_name, uint8_t holder_kind, uint16_t previous,
                       defs::LeaseChange reason);
    bool commandSlotsLeft() const; // an earlier holder's command slot may still be on the device
    // Clients
    void greet(const std::shared_ptr<Connection> &c); // History, then ClockModel
    void clientList(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op);
    void record(defs::HistoryKind kind, Bytes body);
    void broadcastEvent(defs::AgentEvent event, std::span<const uint8_t> body);
    void scheduleClock();
};

namespace
{
// A request that failed before it could reach the device (withdrawn while it
// waited, IDs exhausted, link already gone) is answered Busy; a timeout stays unanswered,
// and so does a refusal of a device that now runs another core version.
bool localFailure(const Error &e) { return !e.outcome_unknown && !e.peer_version && e.kind != ErrorKind::Timeout; }

// The detail of that Busy. The agent and the Session cancel an unsent ARM when a DISARM passes it, and nothing
// else: DisarmRaced, as the device answers an ARM that a DISARM overtook. Rejected names the agent's own refusal.
defs::Detail localDetail(const Error &e)
{
    if (e.kind == ErrorKind::Cancelled) { return defs::Detail::DisarmRaced; }
    return e.kind == ErrorKind::Rejected ? static_cast<defs::Detail>(e.detail) : defs::Detail::None;
}
} // namespace

// ---------------------------------------------------------------- Connection ----

void Connection::start()
{
    hello_timer.expires_after(agent.config.hello_timeout);
    hello_timer.async_wait([weak = weak_from_this()](auto ec) {
        auto self = weak.lock();
        if (!ec && self && self->state == State::AwaitHello) { self->close(); }
    });
    read();
}

void Connection::read()
{
    socket.async_read_some(asio::buffer(input), [self = shared_from_this()](auto ec, size_t n) {
        if (self->state == State::Closed) { return; }
        if (ec) { self->finishClose(); return; }
        for (size_t offset = 0; offset < n;)
        {
            size_t space = 0;
            auto *dst = self->scanner.writable(space);
            const auto count = std::min(space, n - offset);
            if (!count) { self->finishClose(); return; }
            std::copy_n(self->input.data() + offset, count, dst);
            self->scanner.commit(count);
            offset += count;
            p::Scanner::Frame f;
            while (self->state != State::Closed && !self->close_after_write && self->scanner.next(f)) { self->handle(f); }
        }
        if (self->state != State::Closed && !self->close_after_write) { self->read(); }
    });
}

void Connection::handle(const p::Scanner::Frame &f)
{
    switch (state)
    {
    case State::AwaitHello: hello(f); return;
    case State::Lobby:
        if (f.msg_type == msg::kAgentCommand) { agentCommand(f); }
        else { close(); }
        return;
    case State::Device: deviceFrame(f); return;
    case State::Closed: return;
    }
}

void Connection::send(uint8_t type, std::span<const uint8_t> payload, bool stream)
{
    if (state == State::Closed || close_after_write) { return; }
    if (stream && out_bytes > kStreamQueueLimit) { ++dropped.slow; return; }
    if (out_bytes > kQueueLimit)
    {
        // Never close inline: callers may be iterating a device's clients.
        log("client " + std::to_string(id) + " fell behind; closing it");
        close_after_write = true;
        asio::post(agent.io, [self = shared_from_this()] { self->finishClose(); });
        return;
    }
    std::shared_ptr<Bytes> bytes;
    try { bytes = std::make_shared<Bytes>(frame(type, payload)); }
    catch (const std::length_error &e) { log(e.what()); return; }
    out_bytes += bytes->size();
    out.push_back(std::move(bytes));
    if (!writing) { write(); }
}

void Connection::sendAgent(uint8_t seq, uint8_t op, uint8_t result, uint8_t detail, std::span<const uint8_t> body)
{
    const auto payload = encodeResponse({seq, op, result, detail, Bytes(body.begin(), body.end())});
    send(msg::kAgentResponse, payload);
}

void Connection::write()
{
    if (out.empty())
    {
        writing = false;
        if (close_after_write) { finishClose(); }
        return;
    }
    writing = true;
    auto bytes = out.front();
    asio::async_write(socket, asio::buffer(*bytes), [self = shared_from_this(), bytes](auto ec, size_t) {
        if (self->state == State::Closed) { return; }
        if (ec) { self->finishClose(); return; }
        self->out_bytes -= bytes->size();
        self->out.pop_front();
        self->write();
    });
}

void Connection::close(uint8_t reason)
{
    if (state == State::Closed || close_after_write) { return; }
    if (reason)
    {
        const auto event = encodeEvent({static_cast<uint8_t>(defs::AgentEvent::Closing), encodeClosing(reason)});
        send(msg::kAgentEvent, event);
    }
    close_after_write = true;
    if (!writing) { finishClose(); return; }
    // A peer that stopped reading must not hold the connection open.
    close_timer.expires_after(kCloseDeadline);
    close_timer.async_wait([weak = weak_from_this()](auto ec) {
        if (auto self = weak.lock(); !ec && self) { self->finishClose(); }
    });
}

void Connection::finishClose()
{
    if (state == State::Closed) { return; }
    const bool had_device = state == State::Device;
    state = State::Closed;
    hello_timer.cancel();
    close_timer.cancel();
    asio::error_code ignored;
    (void)socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
    (void)socket.close(ignored);
    out.clear();
    out_bytes = 0;
    if (dropped.slow || dropped.refused || dropped.full)
    {
        log("client " + std::to_string(wire_id) + " (" + (name.empty() ? "unnamed" : name) + ") dropped frames: " +
            std::to_string(dropped.slow) + " stream frames it read too slowly for, " + std::to_string(dropped.refused) +
            " of its own refused or invalid, " + std::to_string(dropped.full) + " the device link had no room for");
    }
    auto self = shared_from_this();
    if (had_device && device) { device->release(self); }
    agent.clients.erase(id);
}

void Connection::hello(const p::Scanner::Frame &f)
{
    // Only an agent Hello may come first; anything else closes silently.
    if (f.msg_type != msg::kAgentCommand || f.len < 3) { close(); return; }
    const uint8_t seq = f.payload[1], op = f.payload[2];
    const auto hello_op = static_cast<uint8_t>(defs::AgentOp::Hello);
    auto refuse = [&](defs::Result r, defs::Detail d, Bytes body = {}) {
        sendAgent(seq, op, u8(r), u8(d), body);
        close();
    };
    const auto version_body = encodeVersionRefusal({kVersion, kCoreVersion});
    if (f.payload[0] != kVersion) { refuse(defs::Result::InvalidArgument, defs::Detail::AgentVersion, version_body); return; }
    if (op != hello_op) { close(); return; }
    const auto request = decodeHello({f.payload + 3, f.len - 3});
    if (!request) { refuse(defs::Result::InvalidArgument, defs::Detail::None); return; }
    if (request->core_version != kCoreVersion) { refuse(defs::Result::InvalidArgument, defs::Detail::AgentVersion, version_body); return; }
    if (!tokenEquals(request->token, agent.config.token)) { refuse(defs::Result::InvalidArgument, defs::Detail::BadToken); return; }
    if (agent.helloed() >= kMaxClients) { refuse(defs::Result::NoMemory, defs::Detail::Capacity); return; }
    HelloAccepted acceptedHello;
    acceptedHello.client_id = wire_id;
    if (request->device.empty())
    {
        acceptedHello.lobby = true;
        state = State::Lobby;
    }
    else
    {
        const auto found = agent.findDevice(request->device);
        if (found.result == DeviceLookup::Result::Unknown) { refuse(defs::Result::NotFound, defs::Detail::UnknownDevice); return; }
        if (found.result == DeviceLookup::Result::Ambiguous)
        {
            std::string aliases;
            for (const auto i : found.matches) { aliases += (aliases.empty() ? "" : ", ") + agent.devices[i]->config.alias; }
            log("device id " + request->device + " is online on several ports (" + aliases + "): refused, use an alias");
            refuse(defs::Result::InvalidArgument, defs::Detail::DuplicateRef);
            return;
        }
        auto *d = agent.devices[found.index].get();
        if (!d->online) { refuse(defs::Result::Busy, defs::Detail::DeviceOffline); return; }
        if (d->clients.size() >= kMaxDeviceClients) { refuse(defs::Result::NoMemory, defs::Detail::Capacity); return; }
        state = State::Device;
        device = d;
        d->clients.insert(shared_from_this());
        acceptedHello.lobby = false;
    }
    name = request->client_name;
    kind = request->client_kind;
    if (device) { acceptedHello.device = agent.record(*device); }
    hello_timer.cancel();
    sendAgent(seq, op, u8(defs::Result::Ok), u8(defs::Detail::None), encodeHelloAccepted(acceptedHello));
    if (device) { device->greet(shared_from_this()); }
    log("client " + std::to_string(wire_id) + " (" + (name.empty() ? "unnamed" : name) + ") " +
        (device ? "on " + device->config.alias : std::string("in the lobby")));
}

void Connection::agentCommand(const p::Scanner::Frame &f)
{
    if (f.len < 3) { close(); return; }
    const uint8_t seq = f.payload[1], op = f.payload[2];
    if (f.payload[0] != kVersion)
    {
        sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::AgentVersion),
                  encodeVersionRefusal({kVersion, kCoreVersion}));
        return;
    }
    const auto agent_op = static_cast<defs::AgentOp>(op);
    switch (agent_op)
    {
    case defs::AgentOp::Hello:
        sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::WrongState));
        return;
    case defs::AgentOp::ListDevices:
    case defs::AgentOp::LeaseTake:
    case defs::AgentOp::LeaseRelease:
    case defs::AgentOp::ClientList:
    case defs::AgentOp::TimePing: break;
    default: sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::Unsupported)); return;
    }
    if (f.len != 3) { sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::None)); return; }
    switch (agent_op)
    {
    case defs::AgentOp::ListDevices:
    {
        std::vector<DeviceRecord> records;
        for (const auto &d : agent.devices) { records.push_back(agent.record(*d)); }
        sendAgent(seq, op, u8(defs::Result::Ok), u8(defs::Detail::None), encodeDeviceList(records));
        return;
    }
    case defs::AgentOp::TimePing:
        // The frame was read just now on this thread: its arrival time.
        sendAgent(seq, op, u8(defs::Result::Ok), u8(defs::Detail::None), encodeTimePing(monotonicUs()));
        return;
    default: break;
    }
    // Device-connection ops.
    if (state != State::Device || !device || !device->online)
    {
        sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::WrongState));
        return;
    }
    auto self = shared_from_this();
    if (agent_op == defs::AgentOp::LeaseTake) { device->leaseTake(self, seq, op); }
    else if (agent_op == defs::AgentOp::LeaseRelease) { device->leaseRelease(self, seq, op); }
    else { device->clientList(self, seq, op); }
}

void Connection::deviceFrame(const p::Scanner::Frame &f)
{
    auto *d = device;
    if (!d || !d->online) { return; }
    auto self = shared_from_this();
    if (f.msg_type == msg::kCoreCommand || f.msg_type == msg::kDisarm)
    {
        // A malformed header is answered as the device would: family/op 0xFF.
        if (f.len < 4 || f.payload[0] != kCoreVersion)
        {
            const uint8_t seq = f.len >= 2 && f.payload[0] == kCoreVersion ? f.payload[1] : 0;
            send(msg::kCoreResponse, coreReply(seq, 0xFF, 0xFF, u8(defs::Result::InvalidArgument), u8(defs::Detail::None)));
            return;
        }
        const uint8_t seq = f.payload[1], family = f.payload[2], op = f.payload[3];
        Bytes body(f.payload + 4, f.payload + f.len);
        // Answers this command itself, without the device.
        const auto refuse = [&](defs::Result result, defs::Detail detail) {
            send(msg::kCoreResponse, coreReply(seq, family, op, u8(result), u8(detail)));
        };
        switch (classify(f.msg_type, family, op))
        {
        case Route::Disarm:
            if (!body.empty())
            {
                refuse(defs::Result::InvalidArgument, defs::Detail::None);
                return;
            }
            d->disarm(self, seq, family, op);
            return;
        case Route::Malformed:
            send(msg::kCoreResponse, coreReply(seq, 0xFF, 0xFF, u8(defs::Result::InvalidArgument), u8(defs::Detail::None)));
            return;
        case Route::Arm:
            if (!d->lease.mayCommand(id))
            {
                refuse(defs::Result::Busy, defs::Detail::LeaseRequired);
                return;
            }
            if (d->commandSlotsLeft())
            {
                // An earlier holder's command group would count towards ARM.
                refuse(defs::Result::Busy, defs::Detail::None);
                return;
            }
            d->forwardArm(self, seq, family, op, std::move(body));
            return;
        case Route::Exclusive:
            if (!d->lease.mayExclusive(id, d->arm && d->arm->armed()))
            {
                refuse(defs::Result::Busy, defs::Detail::LeaseRequired);
                return;
            }
            d->forwardCore(self, seq, family, op, std::move(body), [d, client_id = id]() -> std::optional<defs::Detail> {
                if (d->lease.mayExclusive(client_id, d->arm && d->arm->armed())) { return std::nullopt; }
                return defs::Detail::LeaseRequired;
            });
            return;
        case Route::CmdGroup:
            if (!d->lease.mayCommand(id))
            {
                refuse(defs::Result::Busy, defs::Detail::LeaseRequired);
                return;
            }
            d->groupOp(self, seq, op, std::move(body));
            return;
        case Route::Group: d->groupOp(self, seq, op, std::move(body)); return;
        case Route::Forward: d->forwardCore(self, seq, family, op, std::move(body)); return;
        default: ++dropped.refused; return;
        }
    }
    switch (classify(f.msg_type))
    {
    case Route::Diag:
        if (f.len < 3) { ++dropped.refused; return; }
        d->forwardDiag(self, f.payload[1], f.payload[2], Bytes(f.payload + 3, f.payload + f.len));
        return;
    case Route::Agent: agentCommand(f); return;
    case Route::CommandFrame:
        if (!d->lease.mayCommand(id)) { ++dropped.refused; return; }
        d->commandFrame(self, static_cast<uint8_t>(f.msg_type - defs::kCmdGroupChannelFirst), {f.payload, f.len});
        return;
    default: ++dropped.refused; return; // time pings, other types
    }
}

// ---------------------------------------------------------------- Device ----

void Device::open()
{
    if (agent.stopping || online || connecting) { return; }
    connecting = true;
    if (connector.joinable()) { connector.join(); }
    SessionOptions options;
    options.baud = config.baud;
    options.last_baud = last_baud;
    options.detect_timeout = kDetectTimeout;
    options.timeout = agent.config.request_timeout;
    options.request_capacity = kSessionRequests;
    options.event_capacity = 4096;
    options.observe_streams = true;
    options.retire_quarantine = std::max(std::chrono::milliseconds(30000), 10 * agent.config.request_timeout);
    options.dispatcher = [io = &agent.io](Task task) { asio::post(*io, std::move(task)); };
    const auto expected_id = device_id;
    const bool had_device = knownDevice(expected_id);
    const std::string alias = config.alias;
    // Opening and setup use the synchronous API, off the agent thread.
    connector = std::thread([this, options, endpoint = config.endpoint, expected_id, had_device, alias, io = &agent.io]() mutable {
        try
        {
            auto opened = std::make_shared<Session>(endpoint, options);
            {
                std::lock_guard lock(opening_mutex);
                if (open_cancelled) { throw Error(ErrorKind::Cancelled, "the agent is stopping"); }
                opening = opened;
            }
            // Observe before setup, so a link lost before connected() runs is seen.
            auto lost = std::make_shared<bool>(false);
            const auto observer_id = opened->observe([this, raw = opened.get(), lost](const Frame &f) {
                if (f.type == 0) { *lost = true; }
                if (session.get() == raw && online) { frame(f); }
            });
            drivelink::Client client(*opened);
            auto info = client.info(); // checks the core version
            client.disarm();
            if (had_device && info.device_id == expected_id && info.link_trial_ms != 0)
            {
                const auto conf = confirmLinkTrialTwice(client, expected_id);
                if (conf == LinkConfirmation::Confirmed)
                {
                    const auto rate = opened->baud();
                    log("device " + alias + ": confirmed link trial" +
                        (rate ? " at " + std::to_string(rate) + " baud" : std::string{}));
                    info = client.info();
                }
                else if (conf == LinkConfirmation::Reverted)
                {
                    log("device " + alias + ": link trial reverted");
                    info = client.info();
                }
                else if (conf == LinkConfirmation::NoTrial)
                {
                    info = client.info();
                    if (info.link_trial_ms != 0)
                    {
                        // Expired trial still waiting ~0.5 s to reboot and revert.
                        throw Error(ErrorKind::Timeout, "link trial expired; waiting for revert");
                    }
                }
                else if (conf == LinkConfirmation::Unconfirmed)
                {
                    throw Error(ErrorKind::Timeout, "link confirmation was not received; retrying");
                }
            }
            auto list = client.groups();
            for (const auto &g : list.groups)
            {
                if (g.configured) { client.groupClear(g.id, g.kind == GroupKind::Command); }
            }
            list = client.groups();
            asio::post(*io, [this, opened, info = std::move(info), list = std::move(list), observer_id, lost]() mutable {
                connected(std::move(opened), info, list, observer_id, lost);
            });
        }
        catch (const std::exception &e)
        {
            asio::post(*io, [this, why = std::string(e.what())] { failed(why); });
        }
    });
}

void Device::connected(std::shared_ptr<Session> s, const DeviceInfo &info, const GroupList &list, uint64_t observer_id, const std::shared_ptr<bool> &lost)
{
    connecting = false;
    observer = observer_id;
    losing = false;
    disarm_inflight = 0;
    disarm_next.clear();
    if (agent.stopping) { s->close(); return; }
    session = std::move(s);
    if (const auto rate = session->baud()) { last_baud = rate; }
    online = true;
    ++link;
    last_failure.clear();
    device_id = info.device_id;
    name = info.name;
    max_payload = info.max_payload ? info.max_payload : p::kMaxPayload;
    generation = session->generation();
    resetGroupsAndLease(static_cast<uint8_t>(list.subscription_capacity), static_cast<uint8_t>(list.command_capacity));
    clock_sent = {};
    log("device " + config.alias + " online: " + formatDeviceId(device_id) + (name.empty() ? "" : " \"" + name + "\"") +
        (session->baud() ? ", " + std::to_string(session->baud()) + " baud" : std::string{}) +
        ", " + std::to_string(groups.subs()) + " subscription and " + std::to_string(groups.cmds()) + " command groups");
    std::array<uint8_t, 1 + p::kMaxDeviceIdBytes> identity_bytes{};
    p::wire::Writer identity(identity_bytes.data(), identity_bytes.size());
    if (p::writeDeviceId(identity, device_id))
        record(defs::HistoryKind::Online, Bytes(identity_bytes.begin(), identity_bytes.begin() + identity.size()));
    scheduleMaintenance();
    scheduleClock();
    heard();
    scheduleLiveness();
    if (*lost) { linkLost(); }
}

// A new group map (and its generation) and no lease, ARM or waiting Take:
// on every open and close of the link.
void Device::resetGroupsAndLease(uint8_t subscriptions, uint8_t commands)
{
    requests.reset();
    expiry_timer.cancel();
    expiry_set = false;
    diag_inflight = 0;
    groups.reset(subscriptions, commands);
    ++map_generation;
    for (auto &set : clearing) { set.clear(); }
    lease.reset();
    ++lease_serial;
    end.reset();
    backstop = false;
    take_waiter.reset();
    arm.reset();
}

void Device::failed(const std::string &why)
{
    connecting = false;
    if (why != last_failure) { log("device " + config.alias + " unavailable: " + why); last_failure = why; }
    if (agent.stopping) { return; }
    retry.expires_after(agent.config.retry);
    retry.async_wait([this](auto ec) { if (!ec) { open(); } });
}

void Device::offline(const std::string &why)
{
    if (!online) { return; }
    online = false;
    ++link;
    log("device " + config.alias + " offline: " + why);
    reportDrops();
    maintenance.cancel();
    clock_timer.cancel();
    reboot_timer.cancel();
    liveness_timer.cancel();
    record(defs::HistoryKind::Offline, {});
    auto members = std::move(clients);
    clients.clear();
    for (const auto &c : members) { c->device = nullptr; c->close(static_cast<uint8_t>(defs::AgentCloseReason::DeviceOffline)); }
    if (session)
    {
        session->unobserve(observer);
        session->close();
    }
    session.reset();
    // Every connection is closed: the lease ends with them.
    resetGroupsAndLease(0, 0);
    disarm_inflight = 0;
    disarm_next.clear(); // the agent's own waiters belong to this link's lease serial
    last_failure = why;
    failed(why);
}

void Device::frame(const Frame &f)
{
    if (f.type == 0) { linkLost(); return; }
    heard();
    const bool booted = f.generation != generation;
    if (booted) { generation = f.generation; boot(); }
    if (f.type == msg::kStatusStream)
    {
        if (auto now = parseStatusArm(f.payload))
        {
            if (arm && arm->state != now->state)
            {
                record(defs::HistoryKind::Arm, Bytes{now->state, now->last_disarm_reason});
            }
            arm = now;
            if (now->armed() && lease.phase() != Lease::Phase::Held && !backstop)
            {
                // Armed with nobody holding the lease (an old holder's ARM
                // that landed late): disarm, one at a time. An ending lease
                // waits for it like for any extra DISARM.
                log("device " + config.alias + " is armed with no lease holder; disarming");
                backstop = true;
                end.redisarmSent();
                // Per link, not per lease end: the counter spans lease ends.
                disarmInternal([this, link_id = link] {
                    if (link != link_id) { return; }
                    backstop = false;
                    end.redisarmDone();
                    advanceEnd();
                });
            }
        }
    }
    else if (f.type == msg::kDiagEvent)
    {
        record(defs::HistoryKind::DiagEvent, Bytes(f.payload.begin(), f.payload.end()));
    }
    if (f.type == msg::kStatusStream || f.type == msg::kDiagEvent || f.type == msg::kCoreEvent)
    {
        const bool stream = f.type == msg::kStatusStream;
        const auto members = clients; // send() never closes inline, but stay safe
        for (const auto &c : members) { c->send(f.type, f.payload, stream); }
        if (booted && session)
        {
            // After the Boot event, so a client's own Boot reset does not
            // discard it: the Session's clock was reset with the Boot.
            const auto model = session->clockModel();
            broadcastEvent(defs::AgentEvent::ClockModel, encodeClockModel(model));
            clock_sent = model;
        }
        return;
    }
    if (f.type >= defs::kSubGroupChannelFirst && f.type < defs::kSubGroupChannelFirst + defs::kSubGroupChannelCount)
    {
        if (f.payload.size() < 2) { ++dropped; return; }
        const auto slot = static_cast<uint8_t>(f.type - defs::kSubGroupChannelFirst);
        auto owner = groups.route(slot, f.payload[1]);
        if (!owner) { ++dropped; return; }
        auto it = agent.clients.find(owner->first);
        if (it == agent.clients.end()) { ++dropped; return; }
        it->second->send(static_cast<uint8_t>(defs::kSubGroupChannelFirst + owner->second), f.payload, true);
    }
}

void Device::linkLost()
{
    // The lost notice skips the Session's ordered completion delivery, so a
    // reply already received (a REBOOT reply just before the link closes) may
    // still be queued behind it. Go offline through that same order: a
    // service call on the closed Session completes after every earlier one.
    if (!online || losing) { return; }
    losing = true;
    try
    {
        session->async<int>([] { return 0; }, [this, link_id = link](std::expected<int, Error>) {
            if (link == link_id) { offline("link lost"); }
        });
    }
    catch (const Error &)
    {
        offline("link lost");
    }
}

void Device::stop()
{
    retry.cancel();
    maintenance.cancel();
    clock_timer.cancel();
    reboot_timer.cancel();
    liveness_timer.cancel();
    // Nothing should stay armed once its clients are gone. Its outcome is
    // logged by sendDisarm; stopped() sees it complete.
    if (online && session) { disarmInternal([] {}); }
}

bool Device::stopped() const
{
    return !connecting && (!online || (!disarm_inflight && disarm_next.empty() && end.stopped()));
}

void Device::reportDrops()
{
    if (dropped) { log("device " + config.alias + " dropped " + std::to_string(dropped) + " stream frames with no current owner"); }
    dropped = 0;
}

void Device::cancelOpen()
{
    // An online device keeps its Session: `opening` still names it, and the
    // last CLEARs need the link.
    if (!connecting) { return; }
    std::shared_ptr<Session> session_opening;
    {
        std::lock_guard lock(opening_mutex);
        open_cancelled = true;
        session_opening = opening.lock();
    }
    if (session_opening) { session_opening->close(); }
}

void Device::boot()
{
    // The device lost every group: all slots are free again.
    log("device " + config.alias + " rebooted");
    reboot_timer.cancel();
    // What waited was meant for the device as it was, an ARM above all.
    withdraw(Error(ErrorKind::Connection, "the device rebooted before the request was sent"),
             [](ClientId, const DeviceRequest &) { return true; });
    groups.reset(groups.subs(), groups.cmds());
    ++map_generation;
    for (auto &set : clearing) { set.clear(); }
    arm.reset();
    refreshPools();
    refreshIdentity(true);
    clock_sent = {}; // frame() sends the new model after the Boot event
}

void Device::refreshPools()
{
    // The group pools are settings a boot applies. Sent before any client sees
    // the Boot, so the answer comes before the one to its first request.
    if (!session) { return; }
    namespace sys = defs::system;
    const std::array<uint16_t, 2> ids{sys::kLimitsSubGroups, sys::kLimitsCmdGroups};
    Bytes body{static_cast<uint8_t>(ids.size())};
    for (const auto item : ids)
    {
        body.insert(body.end(), {defs::kSystemTypeId, 0, static_cast<uint8_t>(item), static_cast<uint8_t>(item >> 8)});
    }
    submit(Requests::kAgent, {static_cast<uint8_t>(defs::Family::Param), static_cast<uint8_t>(defs::ParamOp::Get), std::move(body),
        [this, link_id = link, gen = map_generation](std::expected<Reply, Error> r) {
            // A later Boot or reconnect reads its own.
            if (link != link_id || gen != map_generation) { return; }
            p::wire::Reader reader(r ? r->body.data() : nullptr, r ? r->body.size() : 0);
            const auto count = reader.readU8();
            const auto subs = reader.readU32Le(), cmds = reader.readU32Le();
            if (!r || !accepted(r->result) || count != 2 || !reader.done() || subs > defs::kSubGroupChannelCount ||
                cmds > defs::kCmdGroupChannelCount)
            {
                log("device " + config.alias + ": the group limits could not be read after the reboot; keeping the old ones");
                return;
            }
            groups.resize(static_cast<uint8_t>(subs), static_cast<uint8_t>(cmds));
        }});
}

void Device::refreshIdentity(bool after_boot)
{
    if (!session) { return; }
    auto *raw = session.get();
    const auto expected_id = device_id;
    const bool had_device = knownDevice(expected_id);
    const std::string alias = config.alias;
    try
    {
        session->async<DeviceInfo>([raw, after_boot, had_device, expected_id, alias] {
            drivelink::Client client(*raw);
            auto info = client.info();
            if (after_boot && had_device && info.device_id == expected_id && info.link_trial_ms != 0)
            {
                const auto conf = confirmLinkTrialTwice(client, expected_id);
                if (conf == LinkConfirmation::Confirmed)
                {
                    log("device " + alias + ": confirmed link trial after reboot");
                    info = client.info();
                }
            }
            return info;
        },
            [this, link_id = link](std::expected<DeviceInfo, Error> info) {
                if (link != link_id || !online) { return; }
                if (!info)
                {
                    // It booted into another core version on a link that stayed open.
                    if (info.error().peer_version) { offline(info.error().what()); }
                    return;
                }
                device_id = info->device_id;
                name = info->name;
            });
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): busy: the next Boot or rename refreshes it
    catch (const Error &) {}
}

void Device::scheduleLiveness()
{
    liveness_timer.expires_at(last_activity + kLivenessSilence);
    liveness_timer.async_wait([this, link_id = link](auto ec) {
        if (ec || link != link_id || !online || !session) { return; }
        // Something arrived since this check was set: check again when due.
        if (std::chrono::steady_clock::now() < last_activity + kLivenessSilence) { scheduleLiveness(); return; }
        probeLiveness();
    });
}

void Device::probeLiveness()
{
    const auto silent_since = last_activity;
    try
    {
        session->asyncTimePing([this, silent_since, link_id = link](std::expected<TimeSample, Error> r) {
            if (link != link_id || !online) { return; }
            // A reboot ends the ping, but the device spoke.
            if (r || r.error().boot_changed) { heard(); }
            // A lost reply is no failure when the device sent something meanwhile.
            else if (last_activity == silent_since) { offline("device stopped answering"); return; }
            scheduleLiveness();
        });
    }
    catch (const Error &)
    {
        offline("device stopped answering");
    }
}

void Device::watchReboot()
{
    if (!online || !config.endpoint.starts_with("serial://")) { return; }
    reboot_timer.expires_after(kRebootSilence);
    reboot_timer.async_wait([this, link_id = link](auto ec) {
        if (ec || link != link_id || !online) { return; }
        offline("device did not answer after reboot");
    });
}

void Device::scheduleMaintenance()
{
    maintenance.expires_after(agent.config.retry);
    maintenance.async_wait([this, link_id = link](auto ec) {
        if (ec || link != link_id || !online) { return; }
        cleanDirty();
        scheduleMaintenance();
    });
}

void Device::cleanDirty()
{
    if (!session) { return; }
    for (const auto kind : {Kind::Sub, Kind::Cmd})
    {
        // An ending lease clears command slots itself, after its DISARM.
        if (kind == Kind::Cmd && end.ending()) { continue; }
        clearDirty(kind);
    }
}

unsigned Device::clearDirty(Kind kind, const std::function<void()> &done)
{
    const auto op = kind == Kind::Sub ? defs::GroupOp::SubClear : defs::GroupOp::CmdClear;
    auto &in_flight = clearing[static_cast<size_t>(kind)];
    unsigned sent = 0;
    for (auto slot : groups.dirty(kind))
    {
        if (in_flight.contains(slot)) { continue; }
        in_flight.insert(slot);
        submit(Requests::kAgent, {static_cast<uint8_t>(defs::Family::Group), static_cast<uint8_t>(op), Bytes{slot},
            [this, slot, kind, done, gen = map_generation, link_id = link](std::expected<Reply, Error> reply) {
                if (link != link_id) { return; }
                if (gen == map_generation)
                {
                    clearing[static_cast<size_t>(kind)].erase(slot);
                    // A failed CLEAR leaves the slot Dirty: maintenance retries it.
                    if (reply && accepted(reply->result)) { groups.cleaned(slot, kind); }
                }
                if (done) { done(); }
            }});
        ++sent;
    }
    return sent;
}

void Device::submit(ClientId owner, DeviceRequest request)
{
    request.expires = std::chrono::steady_clock::now() + agent.config.request_timeout;
    request.own = owner == Requests::kAgent;
    requests.push(owner, std::make_shared<DeviceRequest>(std::move(request)));
    sendWaiting();
    // Every request waits equally long, so a timer that runs already is due first.
    if (!expiry_set) { expireWaiting(); }
}

void Device::expireWaiting()
{
    using Time = std::chrono::steady_clock::time_point;
    const auto now = std::chrono::steady_clock::now();
    auto next = Time::max();
    withdraw(Error(ErrorKind::Connection, "the request waited too long"), [now, &next](ClientId, const DeviceRequest &r) {
        if (r.expires <= now) { return true; }
        next = std::min(next, r.expires);
        return false;
    });
    expiry_set = next != Time::max();
    if (!expiry_set) { return; }
    expiry_timer.expires_at(next);
    expiry_timer.async_wait([this, link_id = link](auto ec) {
        if (!ec && link == link_id) { expireWaiting(); }
    });
}

void Device::sendWaiting()
{
    while (session)
    {
        auto next = requests.next();
        if (!next) { return; }
        auto request = std::move(*next);
        if (const auto refusal = request->refusal ? request->refusal() : std::nullopt)
        {
            requests.done();
            failUnsent(std::move(request), Error(ErrorKind::Rejected, "refused by the agent", u8(defs::Result::Busy), u8(*refusal)));
            continue;
        }
        // Not to a device that rebooted since the last Boot event: what waited was not meant for it.
        RequestLimits limits{.generation = generation};
        if (request->own)
        {
            // Its wait counts too, so a lease handoff takes no longer than docs/protocol/agent.md says.
            using namespace std::chrono;
            limits.timeout = std::max(milliseconds(1), ceil<milliseconds>(request->expires - steady_clock::now()));
        }
        // A client repeats its reads itself. Repeated here, a lost reply would keep its place at the device for longer.
        else { limits.retry = false; }
        try
        {
            session->asyncRequest(request->family, request->op, std::move(request->body),
                [this, request, link_id = link](std::expected<Reply, Error> reply) {
                    if (link != link_id) { return; }
                    requests.done();
                    request->done(std::move(reply));
                    sendWaiting();
                }, limits);
        }
        catch (const Error &e)
        {
            requests.done();
            failUnsent(std::move(request), Error(ErrorKind::Connection, e.what()));
        }
    }
}

template <class Match> void Device::withdraw(const Error &why, Match match)
{
    auto taken = requests.withdraw([&match](ClientId owner, const std::shared_ptr<DeviceRequest> &r) { return match(owner, *r); });
    for (auto &request : taken) { failUnsent(std::move(request), why); }
}

// Later, as every other completion: the caller may be in the middle of a lease end or a close.
void Device::failUnsent(std::shared_ptr<DeviceRequest> request, Error why)
{
    asio::post(agent.io, [request = std::move(request), why = std::move(why)] { request->done(std::unexpected(why)); });
}

bool Device::commandSlotsLeft() const
{
    return !groups.dirty(Kind::Cmd).empty();
}

void Device::release(const std::shared_ptr<Connection> &c)
{
    clients.erase(c);
    // As on the device, which executes no command of a closed connection. It also keeps the CLEARs of the
    // client's slots behind everything the client sent.
    withdraw(Error(ErrorKind::Connection, "the client left"),
             [id = c->id](ClientId owner, const DeviceRequest &) { return owner == id; });
    groups.release(c->id);
    switch (lease.leave(c->id))
    {
    case Lease::Left::Holder:
        announceLease(0, {}, 0, c->wire_id, defs::LeaseChange::Disconnected);
        endLease(c->id);
        break;
    case Lease::Left::Pending: take_waiter.reset(); break;
    case Lease::Left::None: break;
    }
    if (online) { cleanDirty(); }
}

void Device::forwardArm(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op, Bytes body)
{
    const auto client_id = c->id;
    end.armSent();
    const auto refusal = [this, client_id]() -> std::optional<defs::Detail> {
        if (!lease.mayCommand(client_id)) { return defs::Detail::LeaseRequired; }
        if (commandSlotsLeft()) { return defs::Detail::None; }
        return std::nullopt;
    };
    const bool sent = forwardCore(c, seq, family, op, std::move(body), refusal, [this, client_id] {
        if (!lease.mayCommand(client_id))
        {
            // The lease ended while this ARM was in flight: it may have landed
            // after the lease's DISARM. Disarm again; an ending lease waits
            // for that DISARM too.
            end.redisarmSent();
            disarmInternal([this, link_id = link] {
                if (link != link_id) { return; }
                end.redisarmDone();
                advanceEnd();
            });
        }
        end.armDone();
        advanceEnd();
    });
    if (!sent) { end.armDone(); }
}

bool Device::forwardCore(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op, Bytes body,
                         std::function<std::optional<defs::Detail>()> refusal, std::function<void()> after)
{
    if (c->inflight >= kClientInflight)
    {
        c->send(msg::kCoreResponse, coreReply(seq, family, op, u8(defs::Result::Busy), u8(defs::Detail::None)));
        return false;
    }
    ++c->inflight;
    submit(c->id, {family, op, std::move(body),
            [this, weak = std::weak_ptr<Connection>(c), seq, family, op, after = std::move(after), link_id = link](std::expected<Reply, Error> reply) {
                if (link != link_id) { return; }
                if (after) { after(); }
                if (reply) { heard(); }
                if (reply && accepted(reply->result) && family == static_cast<uint8_t>(defs::Family::System))
                {
                    if (op == static_cast<uint8_t>(defs::SystemOp::SetName) || op == static_cast<uint8_t>(defs::SystemOp::Revert) ||
                        op == static_cast<uint8_t>(defs::SystemOp::FactoryReset))
                    {
                        refreshIdentity();
                    }
                    else if (op == static_cast<uint8_t>(defs::SystemOp::Reboot) ||
                             op == static_cast<uint8_t>(defs::SystemOp::RebootToLoader))
                    {
                        watchReboot();
                    }
                }
                auto client = weak.lock();
                if (!client) { return; }
                --client->inflight;
                if (reply)
                {
                    client->send(msg::kCoreResponse, coreReply(seq, family, op, reply->result, reply->detail, reply->body));
                }
                else if (localFailure(reply.error()))
                {
                    client->send(msg::kCoreResponse, coreReply(seq, family, op, u8(defs::Result::Busy), u8(localDetail(reply.error()))));
                }
                // A timeout stays unanswered: the client's own timeout applies.
            },
            std::move(refusal)});
    return true;
}

void Device::disarm(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t family, uint8_t op)
{
    if (sendDisarm({Waiter{c, seq, family, op, {}}})) { return; }
    // Not admitted: wait for the DISARM in flight. One waiter per connection;
    // an earlier one from the same connection is answered Busy.
    for (auto &w : disarm_next)
    {
        if (w.client.lock() == c)
        {
            c->send(msg::kCoreResponse, coreReply(w.seq, w.family, w.op, u8(defs::Result::Busy), u8(defs::Detail::None)));
            w = Waiter{c, seq, family, op, {}};
            return;
        }
    }
    if (disarm_inflight == 0)
    {
        // Nothing in flight to wait for: the queue is full of other work.
        c->send(msg::kCoreResponse, coreReply(seq, family, op, u8(defs::Result::Busy), u8(defs::Detail::None)));
        return;
    }
    disarm_next.push_back(Waiter{c, seq, family, op, {}});
}

void Device::disarmInternal(std::function<void()> done)
{
    Waiter own;
    own.done = std::move(done);
    if (sendDisarm({own})) { return; }
    if (disarm_inflight)
    {
        // The DISARM in flight may predate what this one must cover: send
        // another when it completes.
        disarm_next.push_back(std::move(own));
        return;
    }
    // The Session admits a DISARM whenever none is in flight; only a closed
    // link refuses one, and the device goes offline with it.
    log("device " + config.alias + ": the agent's DISARM was not admitted");
    asio::post(agent.io, [this, link_id = link, done = std::move(own.done)] {
        if (link == link_id) { done(); }
    });
}

bool Device::sendDisarm(const std::vector<Waiter> &waiters)
{
    auto answer = [](const std::vector<Waiter> &to, uint8_t result, uint8_t detail) {
        for (const auto &w : to)
        {
            if (w.done) { continue; }
            if (auto client = w.client.lock()) { client->send(msg::kCoreResponse, coreReply(w.seq, w.family, w.op, result, detail)); }
        }
    };
    auto finished = [](const std::vector<Waiter> &to) {
        for (const auto &w : to)
        {
            if (w.done) { w.done(); }
        }
    };
    // Before anything else, admitted or not: no ARM from before a DISARM may follow it.
    withdraw(Error(ErrorKind::Cancelled, "ARM withdrawn by a DISARM"), [](ClientId, const DeviceRequest &r) { return r.isArm(); });
    try
    {
        // The Session's DISARM path: fast-path MSG_TYPE, its own admission
        // slot, ahead of queued requests.
        session->asyncRequest(static_cast<uint8_t>(defs::Family::System), static_cast<uint8_t>(defs::SystemOp::Disarm), {},
            [this, waiters, answer, finished, link_id = link](std::expected<Reply, Error> reply) {
                if (link != link_id) { return; }
                if (disarm_inflight) { --disarm_inflight; }
                if (reply) { heard(); }
                if (std::ranges::any_of(waiters, [](const Waiter &w) { return static_cast<bool>(w.done); }))
                {
                    if (!reply) { log("device " + config.alias + ": the agent's DISARM failed: " + reply.error().what()); }
                    else if (!accepted(reply->result))
                    {
                        log("device " + config.alias + ": the agent's DISARM was refused (result " + std::to_string(reply->result) +
                            ", detail " + std::to_string(reply->detail) + ")");
                    }
                }
                if (reply) { answer(waiters, reply->result, reply->detail); }
                else if (localFailure(reply.error())) { answer(waiters, u8(defs::Result::Busy), u8(defs::Detail::None)); }
                if (!disarm_next.empty())
                {
                    auto next = std::exchange(disarm_next, {});
                    if (!sendDisarm(next))
                    {
                        answer(next, u8(defs::Result::Busy), u8(defs::Detail::None));
                        finished(next);
                    }
                }
                finished(waiters);
            });
        ++disarm_inflight;
        return true;
    }
    catch (const Error &)
    {
        return false;
    }
}

// ---------------------------------------------------------------- Lease ----

void Device::announceLease(uint16_t holder, const std::string &holder_name, uint8_t holder_kind, uint16_t previous,
                           defs::LeaseChange reason)
{
    const auto body =
        encodeLease({holder, clipped(holder_name, kMaxString), holder_kind, previous, static_cast<uint8_t>(reason)});
    record(defs::HistoryKind::Lease, body);
    broadcastEvent(defs::AgentEvent::Lease, body);
    log("device " + config.alias + ": lease " + (holder ? "held by client " + std::to_string(holder) : std::string("free")));
}

void Device::leaseTake(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op)
{
    auto answer = [&](defs::Result r) { c->sendAgent(seq, op, u8(r), u8(defs::Detail::None)); };
    const auto previous = lease.holder();
    switch (lease.take(c->id))
    {
    case Lease::Take::AlreadyHolder: answer(defs::Result::Ok); return;
    case Lease::Take::Busy: answer(defs::Result::Busy); return;
    case Lease::Take::Granted:
        answer(defs::Result::Ok);
        announceLease(c->wire_id, c->name, c->kind, 0, defs::LeaseChange::Taken);
        return;
    case Lease::Take::Revoked:
    {
        take_waiter = TakeWaiter{c, seq};
        const auto *old = agent.client(previous);
        announceLease(0, {}, 0, old ? old->wire_id : 0, defs::LeaseChange::Taken);
        endLease(previous);
        return;
    }
    case Lease::Take::Waiting: take_waiter = TakeWaiter{c, seq}; return;
    }
}

void Device::leaseRelease(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op)
{
    if (!lease.release(c->id))
    {
        c->sendAgent(seq, op, u8(defs::Result::InvalidArgument), u8(defs::Detail::WrongState));
        return;
    }
    c->sendAgent(seq, op, u8(defs::Result::Ok), u8(defs::Detail::None));
    announceLease(0, {}, 0, c->wire_id, defs::LeaseChange::Released);
    endLease(c->id);
}

void Device::endLease(ClientId old)
{
    // The old holder's holder-only frames stopped at lease.take/release/leave.
    // Its command slots become Dirty: nobody else may bind them until cleared.
    // Those still waiting go too, or one could configure its slot after the CLEAR.
    withdraw(Error(ErrorKind::Rejected, "the lease ended", u8(defs::Result::Busy), u8(defs::Detail::LeaseRequired)),
             [old](ClientId owner, const DeviceRequest &r) { return owner == old && r.isCommandGroup(); });
    groups.release(old, Kind::Cmd);
    const auto serial = ++lease_serial;
    end.start();
    disarmInternal([this, serial] {
        if (serial != lease_serial) { return; }
        end.disarmDone();
        advanceEnd();
    });
}

void Device::advanceEnd()
{
    if (lease.phase() != Lease::Phase::Ending || !end.ending()) { return; }
    if (end.readyToClear())
    {
        // CLEAR every Dirty command slot; one already being cleared (a CLEAR
        // from before this end) is waited for by ARM, not by the grant.
        // A failed CLEAR does not stop the handoff: ARM waits for its slot too.
        end.clearsStarted(clearDirty(Kind::Cmd, [this, serial = lease_serial] {
            if (serial != lease_serial) { return; }
            end.clearDone();
            advanceEnd();
        }));
    }
    if (end.readyToFinish())
    {
        end.finished();
        finishLease();
        cleanDirty(); // command slots left Dirty go to maintenance now
    }
}

void Device::finishLease()
{
    const auto granted = lease.finish();
    auto waiter = std::exchange(take_waiter, std::nullopt);
    if (!granted) { return; }
    auto c = waiter ? waiter->client.lock() : nullptr;
    if (!waiter || !c || c->id != *granted)
    {
        // Cannot happen: leave() drops a waiting Take. Stay safe: nobody holds it.
        log("device " + config.alias + ": a granted lease has no client");
        lease.reset();
        return;
    }
    c->sendAgent(waiter->seq, static_cast<uint8_t>(defs::AgentOp::LeaseTake), u8(defs::Result::Ok), u8(defs::Detail::None));
    announceLease(c->wire_id, c->name, c->kind, 0, defs::LeaseChange::Taken);
}

// ------------------------------------------------- Clients, history, clock ----

void Device::record(defs::HistoryKind kind, Bytes body)
{
    history.push({static_cast<uint8_t>(kind), unixMs(), std::move(body)});
}

void Device::broadcastEvent(defs::AgentEvent event, std::span<const uint8_t> body)
{
    const auto payload = encodeEvent({static_cast<uint8_t>(event), Bytes(body.begin(), body.end())});
    const auto members = clients;
    for (const auto &c : members) { c->send(msg::kAgentEvent, payload); }
}

void Device::greet(const std::shared_ptr<Connection> &c)
{
    const auto entries = history.entries();
    for (const auto &chunk : encodeHistory(entries, kMaxEventBody))
    {
        c->send(msg::kAgentEvent, encodeEvent({static_cast<uint8_t>(defs::AgentEvent::History), chunk}));
    }
    const auto model = session ? session->clockModel() : ClockModel{};
    c->send(msg::kAgentEvent, encodeEvent({static_cast<uint8_t>(defs::AgentEvent::ClockModel), encodeClockModel(model)}));
}

void Device::clientList(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op)
{
    std::vector<ClientRecord> records;
    for (const auto &member : clients)
    {
        records.push_back({member->wire_id, clipped(member->name, kMaxString), member->kind, lease.holder() == member->id});
    }
    std::ranges::sort(records, {}, &ClientRecord::client_id);
    // 16 clients of at most 2 + 33 + 1 + 1 bytes fit one frame.
    c->sendAgent(seq, op, u8(defs::Result::Ok), u8(defs::Detail::None), encodeClientList(records));
}

void Device::scheduleClock()
{
    clock_timer.expires_after(kClockPeriod);
    clock_timer.async_wait([this, link_id = link](auto ec) {
        if (ec || link != link_id || !online || !session) { return; }
        const auto model = session->clockModel();
        if (model.offset_valid != clock_sent.offset_valid || model.drift_valid != clock_sent.drift_valid ||
            model.updated_us != clock_sent.updated_us)
        {
            broadcastEvent(defs::AgentEvent::ClockModel, encodeClockModel(model));
            clock_sent = model;
        }
        scheduleClock();
    });
}

void Device::forwardDiag(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op, Bytes body)
{
    constexpr uint8_t kDiagVersion = p::diag_wire::kVersion;
    if (c->inflight >= kClientInflight || diag_inflight >= kDeviceDiag)
    {
        c->send(msg::kDiagQueryResponse, Bytes{kDiagVersion, seq, op, u8(defs::Result::Busy)});
        return;
    }
    try
    {
        session->asyncDiagRequest(op, std::move(body),
            [weak = std::weak_ptr<Connection>(c), seq, op, this, link_id = link](std::expected<Bytes, Error> reply) {
                if (link != link_id) { return; }
                --diag_inflight;
                if (reply) { heard(); }
                auto client = weak.lock();
                if (!client) { return; }
                --client->inflight;
                Bytes out{kDiagVersion, seq, op};
                if (reply) { out.push_back(0); out.insert(out.end(), reply->begin(), reply->end()); }
                else if (reply.error().kind == ErrorKind::Rejected) { out.push_back(reply.error().result); }
                else if (localFailure(reply.error())) { out.push_back(u8(defs::Result::Busy)); }
                else { return; }
                client->send(msg::kDiagQueryResponse, out);
            });
        ++c->inflight;
        ++diag_inflight;
    }
    catch (const Error &)
    {
        c->send(msg::kDiagQueryResponse, Bytes{kDiagVersion, seq, op, u8(defs::Result::Busy)});
    }
}

void Device::groupOp(const std::shared_ptr<Connection> &c, uint8_t seq, uint8_t op, Bytes body)
{
    const auto family = static_cast<uint8_t>(defs::Family::Group);
    auto reply = [&](defs::Result r, defs::Detail d, Bytes b = {}) {
        c->send(msg::kCoreResponse, coreReply(seq, family, op, u8(r), u8(d), b));
    };
    const auto gop = static_cast<defs::GroupOp>(op);
    if (gop == defs::GroupOp::List)
    {
        if (body.size() != 2) { reply(defs::Result::InvalidArgument, defs::Detail::None); return; }
        listGroups(c, seq, static_cast<uint16_t>(body[0] | body[1] << 8));
        return;
    }
    if (body.empty()) { reply(defs::Result::InvalidArgument, defs::Detail::None); return; }
    if (c->inflight >= kClientInflight) { reply(defs::Result::Busy, defs::Detail::None); return; }
    const bool command = gop == defs::GroupOp::CmdConfig || gop == defs::GroupOp::CmdClear;
    const auto kind = command ? Kind::Cmd : Kind::Sub;
    const uint8_t channel_first = command ? defs::kCmdGroupChannelFirst : defs::kSubGroupChannelFirst;
    const uint8_t vid = body[0];
    if (vid >= groups.count(kind)) { reply(defs::Result::InvalidArgument, defs::Detail::Capacity); return; }
    std::optional<uint8_t> slot;
    if (gop == defs::GroupOp::SubConfig || gop == defs::GroupOp::CmdConfig)
    {
        slot = groups.acquire(c->id, vid, kind);
        if (!slot) { reply(defs::Result::InvalidArgument, defs::Detail::Capacity); return; }
    }
    else
    {
        slot = groups.find(c->id, vid, kind);
        if (!slot)
        {
            if (gop == defs::GroupOp::SubEnable) { reply(defs::Result::InvalidArgument, defs::Detail::UnknownRef); return; }
            // Clearing an id with no slot: Ok, as clearing an empty device slot is.
            reply(defs::Result::Ok, defs::Detail::None,
                  Bytes{groups.lastEpoch(c->id, vid, kind), static_cast<uint8_t>(channel_first + vid)});
            return;
        }
        groups.begin(*slot, kind);
    }
    body[0] = *slot;
    const bool clearing_op = gop == defs::GroupOp::SubClear || gop == defs::GroupOp::CmdClear;
    const auto serial = groups.slot(*slot, kind).serial;
    std::function<std::optional<defs::Detail>()> refusal;
    if (command)
    {
        refusal = [this, client_id = c->id]() -> std::optional<defs::Detail> {
            if (lease.mayCommand(client_id)) { return std::nullopt; }
            return defs::Detail::LeaseRequired;
        };
    }
    ++c->inflight;
    submit(c->id, {family, op, std::move(body),
            [this, weak = std::weak_ptr<Connection>(c), seq, op, vid, s = *slot, serial, clearing_op, kind, channel_first,
             gen = map_generation, link_id = link](std::expected<Reply, Error> r) {
                if (link != link_id) { return; }
                if (r) { heard(); }
                const bool acc = r && accepted(r->result);
                const bool ok = acc && r->body.size() == 2;
                if (gen == map_generation)
                {
                    // A malformed accepted reply is uncertain, as an unanswered one is. A request that never
                    // reached the device is not.
                    const bool uncertain = r ? acc && !ok : !localFailure(r.error());
                    groups.finish(s, serial, ok, ok ? r->body[0] : 0, clearing_op && ok, uncertain, kind);
                }
                else if (acc && !clearing_op && session && r->generation == session->generation())
                {
                    // Accepted after a Boot reset the map: configured on the
                    // device but nobody's now. Clear it.
                    groups.markDirty(s, kind);
                    cleanDirty();
                }
                auto client = weak.lock();
                if (!client) { return; }
                --client->inflight;
                if (!r)
                {
                    if (localFailure(r.error())) { client->send(msg::kCoreResponse, coreReply(seq, static_cast<uint8_t>(defs::Family::Group), op, u8(defs::Result::Busy), u8(localDetail(r.error())))); }
                    return;
                }
                Bytes b = r->body;
                if (ok) { b[1] = static_cast<uint8_t>(channel_first + vid); }
                client->send(msg::kCoreResponse, coreReply(seq, static_cast<uint8_t>(defs::Family::Group), op, r->result, r->detail, b));
            },
            std::move(refusal)});
}

void Device::commandFrame(const std::shared_ptr<Connection> &c, uint8_t vid, std::span<const uint8_t> payload)
{
    // Only the holder's own, mapped command groups; the payload (and so the
    // epoch the client got from CMD_CONFIG) goes through unchanged.
    const auto slot = vid < groups.cmds() ? groups.find(c->id, vid, Kind::Cmd) : std::nullopt;
    if (!slot || !session) { ++c->dropped.refused; return; }
    try
    {
        if (!session->sendCommandGroup(*slot, payload)) { ++c->dropped.full; }
    }
    catch (const Error &) { ++c->dropped.refused; } // a malformed payload, or the link just closed
}

namespace
{
// Reads every device LIST page, then answers from the client's view.
struct ListJob : std::enable_shared_from_this<ListJob>
{
    Device &device;
    std::weak_ptr<Connection> client;
    uint8_t seq;
    uint16_t start;
    uint64_t link;
    std::vector<GroupEntry> entries;
    size_t pages = 0;
    uint16_t cursor = 0;
    ListJob(Device &d, std::weak_ptr<Connection> c, uint8_t s, uint16_t st, uint64_t l)
        : device(d), client(std::move(c)), seq(s), start(st), link(l)
    {
        if (auto conn = client.lock()) { ++conn->inflight; }
    }
    ~ListJob()
    {
        if (auto conn = client.lock()) { --conn->inflight; }
    }
    static constexpr uint8_t family = static_cast<uint8_t>(defs::Family::Group);
    static constexpr uint8_t op = static_cast<uint8_t>(defs::GroupOp::List);
    void answer(uint8_t result, uint8_t detail, std::span<const uint8_t> body = {})
    {
        if (auto c = client.lock()) { c->send(msg::kCoreResponse, coreReply(seq, family, op, result, detail, body)); }
    }
    void next(uint16_t at)
    {
        if (device.link != link || !device.session) { return; }
        // Nobody left to answer: spare the device link the remaining pages.
        const auto c = client.lock();
        if (!c || c->closing() || c->device != &device) { return; }
        cursor = at;
        device.submit(c->id, {family, op, Bytes{static_cast<uint8_t>(cursor), static_cast<uint8_t>(cursor >> 8)},
            [self = shared_from_this()](std::expected<Reply, Error> r) { self->page(std::move(r)); }});
    }
    void page(std::expected<Reply, Error> r)
    {
        if (device.link != link) { return; }
        if (!r)
        {
            // A timeout stays unanswered; a local failure is answered Busy.
            if (localFailure(r.error())) { answer(u8(defs::Result::Busy), u8(defs::Detail::None)); }
            return;
        }
        if (!accepted(r->result)) { answer(r->result, r->detail); return; }
        auto parsed = parseListPage(r->body);
        // A malformed or non-advancing device listing is left unanswered.
        if (!parsed || ++pages > kMaxListPages || (parsed->next != kListEnd && parsed->next <= cursor) ||
            (parsed->entries.empty() && parsed->next != kListEnd))
        {
            log("device " + device.config.alias + ": malformed group LIST");
            return;
        }
        for (auto &e : parsed->entries) { entries.push_back(std::move(e)); }
        if (parsed->next != kListEnd) { next(parsed->next); return; }
        auto c = client.lock();
        if (!c) { return; }
        auto result = synthesizeList(device.groups, c->id, entries, start, std::min<size_t>(device.max_payload, p::kMaxPayload) - 6);
        if (!result) { answer(u8(defs::Result::InvalidArgument), u8(defs::Detail::None)); return; }
        if (result->too_small) { answer(u8(defs::Result::InvalidArgument), u8(defs::Detail::BufferTooSmall)); return; }
        answer(u8(defs::Result::Ok), u8(defs::Detail::None), result->body);
    }
};
} // namespace

void Device::listGroups(const std::shared_ptr<Connection> &c, uint8_t seq, uint16_t start)
{
    if (c->inflight >= kClientInflight)
    {
        c->send(msg::kCoreResponse, coreReply(seq, static_cast<uint8_t>(defs::Family::Group),
                                              static_cast<uint8_t>(defs::GroupOp::List), u8(defs::Result::Busy), u8(defs::Detail::None)));
        return;
    }
    std::make_shared<ListJob>(*this, c, seq, start, link)->next(0);
}

// ------------------------------------------------------------------ Agent ----

Agent::Impl::Impl(AgentConfig c) : config(std::move(c)) {}

Agent::Impl::~Impl()
{
    for (auto &d : devices)
    {
        if (d->connector.joinable()) { d->connector.join(); }
        if (d->session) { d->session->close(); }
    }
}

size_t Agent::Impl::helloed() const
{
    size_t n = 0;
    for (const auto &[id, c] : clients) { n += c->state == Connection::State::Lobby || c->state == Connection::State::Device; }
    return n;
}

DeviceLookup Agent::Impl::findDevice(const std::string &name) const
{
    std::vector<DeviceEntry> entries;
    for (const auto &d : devices) { entries.push_back({d->config.alias, d->device_id, d->online}); }
    return lookupDevice(entries, name);
}

DeviceRecord Agent::Impl::record(const Device &d) const
{
    DeviceRecord r;
    r.alias = d.config.alias;
    r.online = d.online;
    r.device_id = d.device_id;
    r.name = d.name.size() <= kMaxString ? d.name : d.name.substr(0, kMaxString);
    r.endpoint = d.config.endpoint.size() <= kMaxString ? d.config.endpoint : d.config.endpoint.substr(0, kMaxString);
    r.clients = static_cast<uint8_t>(std::min<size_t>(d.clients.size(), 255));
    if (const auto *holder = client(d.lease.holder()))
    {
        r.holder_id = holder->wire_id;
        r.holder_name = clipped(holder->name, kMaxString);
        r.holder_kind = holder->kind;
    }
    return r;
}

Connection *Agent::Impl::client(uint64_t id) const
{
    if (!id) { return nullptr; }
    auto it = clients.find(id);
    return it == clients.end() ? nullptr : it->second.get();
}

uint16_t Agent::Impl::allocWireId()
{
    // At most kMaxConnections are open, so a free id is always found.
    for (;;)
    {
        if (++next_wire == 0) { next_wire = 1; }
        const bool used = std::ranges::any_of(clients, [this](const auto &entry) { return entry.second->wire_id == next_wire; });
        if (!used) { return next_wire; }
    }
}

void Agent::Impl::accept()
{
    acceptor.async_accept([this](auto ec, asio::ip::tcp::socket socket) {
        if (stopping) { return; }
        if (!ec)
        {
            if (clients.size() >= kMaxConnections)
            {
                asio::error_code ignored;
                (void)socket.close(ignored);
            }
            else
            {
                asio::error_code ignored;
                (void)socket.set_option(asio::ip::tcp::no_delay(true), ignored);
                const auto id = next_client++;
                auto client = std::make_shared<Connection>(*this, std::move(socket), id);
                client->wire_id = allocWireId();
                clients.emplace(id, client);
                client->start();
            }
        }
        else if (ec != asio::error::operation_aborted)
        {
            // A persistent error (no file descriptors left) must not spin.
            log("accept: " + ec.message());
            auto timer = std::make_shared<asio::steady_timer>(io, std::chrono::milliseconds(200));
            timer->async_wait([this, timer](auto) { if (!stopping) { accept(); } });
            return;
        }
        else { return; }
        accept();
    });
}

void Agent::Impl::shutdown()
{
    if (stopping) { return; }
    stopping = true;
    log("shutting down");
    if (advertiser) { advertiser->stop(); } // goodbyes first: clients find out at once
    asio::error_code ignored;
    (void)acceptor.close(ignored);
    (void)signals.cancel(ignored);
    auto all = clients;
    for (auto &[id, c] : all) { c->close(static_cast<uint8_t>(defs::AgentCloseReason::Shutdown)); }
    // Every device at once: one that does not answer delays no other, and the
    // loop keeps running to flush the Closing events.
    for (auto &d : devices) { d->stop(); }
    awaitStops(std::chrono::steady_clock::now() + kStopBudget);
}

// Polls: what it waits for ends in many places (a DISARM that follows a late
// ARM or a closing holder, a link lost meanwhile, an open that fails).
void Agent::Impl::awaitStops(std::chrono::steady_clock::time_point deadline)
{
    const bool settled = clients.empty() && std::ranges::all_of(devices, [](const auto &d) { return d->stopped(); });
    if (!settled && std::chrono::steady_clock::now() < deadline)
    {
        auto poll = std::make_shared<asio::steady_timer>(io, kStopPoll);
        poll->async_wait([this, poll, deadline](auto) { awaitStops(deadline); });
        return;
    }
    for (auto &d : devices)
    {
        if (!d->stopped() && !d->connecting) { log("device " + d->config.alias + ": gave up waiting for its DISARM; stopping anyway"); }
        d->reportDrops();
        d->cancelOpen();
    }
    // Let the CLEARs of the closed clients' groups land, then stop.
    auto timer = std::make_shared<asio::steady_timer>(io, std::chrono::milliseconds(200));
    timer->async_wait([this, timer](auto) {
        for (auto &[id, c] : std::map(clients)) { c->finishClose(); }
        work.reset();
        io.stop();
    });
}

Agent::Agent(AgentConfig config) : m(std::make_unique<Impl>(std::move(config))) {}
Agent::~Agent() = default;

uint16_t Agent::start()
{
    auto &d = *m;
    asio::error_code ec;
    const auto address = asio::ip::make_address(d.config.bind, ec);
    if (ec) { throw std::runtime_error("bind address: " + ec.message()); }
    const asio::ip::tcp::endpoint endpoint(address, d.config.port);
    (void)d.acceptor.open(endpoint.protocol(), ec);
    if (!ec) { (void)d.acceptor.set_option(asio::ip::tcp::acceptor::reuse_address(true), ec); }
    if (!ec) { (void)d.acceptor.bind(endpoint, ec); }
    if (!ec) { (void)d.acceptor.listen(asio::socket_base::max_listen_connections, ec); }
    if (ec) { throw std::runtime_error("listen on " + d.config.bind + ":" + std::to_string(d.config.port) + ": " + ec.message()); }
    if (!d.config.loopback()) { log("listening on " + d.config.bind + ", not only loopback: every client needs the token"); }
    for (const auto &config : d.config.devices) { d.devices.push_back(std::make_unique<Device>(d, config)); }
    // The packaged config starts empty: the agent then answers device lists only.
    if (d.devices.empty()) { log("no devices configured: list them in the config's \"devices\" and restart"); }
    return d.acceptor.local_endpoint().port();
}

void Agent::run()
{
    auto &d = *m;
    d.work.emplace(asio::make_work_guard(d.io));
    d.signals.add(SIGINT);
    d.signals.add(SIGTERM);
    d.signals.async_wait([&d](auto ec, int) { if (!ec) { d.shutdown(); } });
    d.accept();
    for (auto &device : d.devices) { device->open(); }
    if (d.config.advertise && !d.config.loopback())
    {
        char hostname[256] = {};
        ::gethostname(hostname, sizeof(hostname) - 1);
        AdvertiseSettings settings{d.config.name.empty() ? defaultInstance(hostname) : d.config.name,
                                   discovery::hostLabel(hostname), d.config.bind, d.acceptor.local_endpoint().port(),
                                   agent::kVersion, buildVersion()};
        d.advertiser = std::make_unique<Advertiser>(std::move(settings), [](const std::string &line) { log(line); });
        // Advertising is best effort: the agent serves TCP without it.
        try { d.advertiser->start(); }
        catch (const std::exception &e) { log(std::string("mDNS: not advertising: ") + e.what()); d.advertiser.reset(); }
    }
    d.io.run();
}

void Agent::stop()
{
    asio::post(m->io, [impl = m.get()] { impl->shutdown(); });
}
} // namespace drivelink::agent
