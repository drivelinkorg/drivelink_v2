#include "drivelink/session.hpp"
#include "drivelink/buffers.hpp"
#include "drivelink/command.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/link.hpp"
#include "drivelink/protocol/scanner.hpp"
#include "drivelink/protocol/time_codec.hpp"
#include "core_version.hpp"
#include <bitset>
#include <atomic>
#include <array>
#include <asio.hpp>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <type_traits>

#include <future>
#include <map>
#include <optional>
#include <algorithm>
#ifndef _WIN32
#include <cerrno>
#include <sys/file.h>
#endif

namespace drivelink
{
namespace p = protocol;
namespace msg = protocol::defs::msg;
namespace {
// A transport that failed to open, with the OS error where there is one.
Error openError(const asio::error_code &ec) {
    Error failure(ErrorKind::Connection,"open: "+ec.message());
    if(ec.category()==asio::error::get_system_category()) {failure.os_error=ec.value();}
    return failure;
}
std::atomic<uint64_t> next_clock_generation{1};
constexpr unsigned kDefaultBaud=921600;
// How long an answer may take at one rate while the rate is searched.
constexpr std::chrono::milliseconds kDetectWait{200};
#ifdef _WIN32
constexpr std::chrono::milliseconds kHeldPortWait{1500}; // for a port that another process just closed
#endif
// The operation running on this service thread, owned by its job. It must be
// trivially destructible: MinGW frees a thread's emulated TLS before it runs
// the thread_local destructors, so an owning pointer here is read after free.
thread_local const std::shared_ptr<detail::Cancellation> *running_operation=nullptr;
static_assert(std::is_trivially_destructible_v<decltype(running_operation)>);
std::shared_ptr<detail::Cancellation> currentOperation() {
    return running_operation?*running_operation:nullptr;
}
struct OperationScope {
    explicit OperationScope(const std::shared_ptr<detail::Cancellation> &state) {running_operation=&state;}
    ~OperationScope() {running_operation=nullptr;}
    OperationScope(const OperationScope &)=delete;
    OperationScope &operator=(const OperationScope &)=delete;
};

// Asio 1.30.2 has no 1500000 baud on Linux. Everything else is its own option.
struct BaudRate {
    unsigned rate;
    template<class Storage> asio::error_code store(Storage &storage,asio::error_code &ec) const { // termios or DCB
#if !defined(_WIN32) && defined(B1500000)
        if(rate==1500000) {
            if(::cfsetspeed(&storage,B1500000)<0) {ec=asio::error_code(errno,asio::error::get_system_category());}
            else {ec=asio::error_code();}
            return ec;
        }
#endif
        return asio::serial_port::baud_rate(rate).store(storage,ec);
    }
};
// A shared state lets a default-dispatch callback destroy its Session without
// leaving the executor's run loop referring to the destroyed owner.
class Executor {
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<Task> queue;
        bool stopped = false;
    };
    std::shared_ptr<State> state = std::make_shared<State>();
    std::thread thread;
  public:
    Executor() : thread([s=state] {
        for (;;) {
            Task task;
            { std::unique_lock lock(s->mutex); s->cv.wait(lock,[&]{return s->stopped || !s->queue.empty();});
              if (s->queue.empty()) { return; } task=std::move(s->queue.front());s->queue.pop_front(); }
            // NOLINTNEXTLINE(bugprone-empty-catch): an application callback must not kill delivery
            try { task(); } catch (...) {}
        }
    }) {}
    void post(Task task) {
        { std::lock_guard lock(state->mutex);state->queue.push_back(std::move(task)); }
        state->cv.notify_one();
    }
    void stop() {
        { std::lock_guard lock(state->mutex);state->stopped=true; } state->cv.notify_all();
        if (thread.joinable()) {
            if(thread.get_id()==std::this_thread::get_id()) { thread.detach(); } else { thread.join(); }
        }
    }
    ~Executor() { stop(); }
};
// What the session has to know about a request, whichever path submits it.
struct RequestPolicy {
    bool mutation;   // a lost reply leaves the outcome unknown
    bool auto_retry; // an idempotent read, sent again after a timeout
};
RequestPolicy requestPolicy(uint8_t kind,uint8_t family,uint8_t op) {
    if(kind==msg::kDiagQuery) {const bool read=op==1 || op==2;return {!read,read};}
    using SystemOp=p::defs::SystemOp;
    const auto system=static_cast<SystemOp>(op);
    const bool retry=(family==1 && (system==SystemOp::GetInfo || system==SystemOp::GetTaskStats || system==SystemOp::GetCrashRecord)) ||
        family==3 || (family==2 && op==1) ||
        (family==4 && (op==1 || op==3)) || (family==5 && op==6) ||
        (family==6 && (op==4 || op==5)) || (family==9 && op==6) || (family==10 && op==5);
    // Test-generator STATUS changes nothing, but is never sent again by itself.
    const bool testgen_status=family==7 && op==3;
    return {!retry && !testgen_status,retry};
}
// OTA WRITE repeats only with identical bytes, which its caller decides.
bool batchable(uint8_t family,uint8_t op) {
    return requestPolicy(msg::kCoreCommand,family,op).auto_retry || (family==9 && op==2);
}
Error contextError(ErrorKind kind,const std::string &why,uint8_t family,uint8_t op,bool uncertain) {
    Error e(kind,why);e.family=family;e.op=op;e.has_request_context=true;e.outcome_unknown=uncertain;return e;
}
ClockModel aged(ClockModel model) {
    const auto now=monotonicUs();model.age_us=now>=model.updated_us?now-model.updated_us:0;
    if(model.age_us>5000000) {model.offset_valid=false;model.drift_valid=false;}return model;
}
// One agent command and its response on a connected socket, before the I/O
// thread starts (docs/protocol/agent.md). Bytes after the response stay in
// the scanner for the session's reader. Bounded by one deadline.
agent::DecodedResponse agentExchange(asio::io_context &io,asio::ip::tcp::socket &tcp,p::Scanner &scanner,
                                     const agent::Command &command,std::chrono::milliseconds timeout) {
    const auto payload=agent::encodeCommand(command);
    Bytes frame(p::frameSize(payload.size()));
    p::encodeFrame(frame.data(),frame.size(),msg::kAgentCommand,payload.data(),payload.size());
    bool expired=false;
    asio::steady_timer deadline(io,timeout);
    deadline.async_wait([&](auto ec) {if(!ec) {expired=true;asio::error_code ignored;(void)tcp.cancel(ignored);}});
    // Run handlers until `done`; the deadline keeps the context busy until then.
    auto runUntil=[&](const bool &done) {io.restart();while(!done && io.run_one()) {}};
    auto drain=[&] {deadline.cancel();io.restart();io.run();io.restart();};
    auto finish=[&](Error error)->Error {drain();return error;};
    asio::error_code ec;bool written=false;
    asio::async_write(tcp,asio::buffer(frame),[&](auto error,size_t) {ec=error;written=true;});
    runUntil(written);
    if(ec || !written) {throw finish(Error(expired?ErrorKind::Timeout:ErrorKind::Connection,expired?"agent did not answer":"agent: "+ec.message()));}
    std::array<uint8_t,2048> input{};
    for(;;) {
        p::Scanner::Frame f;
        while(scanner.next(f)) {
            if(f.msg_type==msg::kAgentResponse) {
                auto response=agent::decodeResponse({f.payload,f.len});
                if(!response) {throw finish(response.error());}
                if(response->version==agent::kVersion && (response->seq!=command.seq || response->op!=command.op)) {
                    throw finish(Error(ErrorKind::Protocol,"agent response does not match the command"));
                }
                drain();return *response;
            }
            if(f.msg_type==msg::kAgentEvent) {throw finish(Error(ErrorKind::Connection,"agent closed the connection"));}
            throw finish(Error(ErrorKind::Protocol,"unexpected frame before the agent's response"));
        }
        size_t n=0;ec={};bool got=false;
        tcp.async_read_some(asio::buffer(input),[&](auto error,size_t count) {ec=error;n=count;got=true;});
        runUntil(got);
        if(ec || !n) {
            if(expired) {throw finish(Error(ErrorKind::Timeout,"agent did not answer"));}
            throw finish(Error(ErrorKind::Connection,ec==asio::error::eof?"agent closed the connection":"agent: "+ec.message()));
        }
        for(size_t offset=0;offset<n;) {
            size_t space=0;auto *dst=scanner.writable(space);const auto count=std::min(space,n-offset);
            if(!count) {throw finish(Error(ErrorKind::Protocol,"scanner made no progress"));}
            std::copy_n(input.data()+offset,count,dst);scanner.commit(count);offset+=count;
        }
    }
}
// Hello on a connected socket; throws DeviceError on a refusal.
agent::HelloAccepted performHello(asio::io_context &io,asio::ip::tcp::socket &tcp,p::Scanner &scanner,
                                const AgentHello &hello,std::chrono::milliseconds timeout) {
    agent::Command command{1,static_cast<uint8_t>(p::defs::AgentOp::Hello),
                           agent::encodeHello({p::core_wire::kVersion,hello.token,hello.device,hello.client_name,hello.kind})};
    const auto response=agentExchange(io,tcp,scanner,command,timeout);
    const auto op=static_cast<uint8_t>(p::defs::AgentOp::Hello);
    if(response.version!=agent::kVersion) {
        Error e(ErrorKind::Protocol,"incompatible agent protocol version "+std::to_string(response.version));
        e.peer_version=e.agent_version=response.version;throw e;
    }
    if(response.result!=static_cast<uint8_t>(p::defs::Result::Ok)) {
        std::string why="agent refused the connection";
        agent::VersionRefusal versions;uint8_t peer=0;
        if(response.detail==static_cast<uint8_t>(p::defs::Detail::AgentVersion)) {
            if(auto v=agent::decodeVersionRefusal(response.body)) {
                versions=*v;
                peer=v->agent_version!=agent::kVersion?v->agent_version:v->core_version;
                why+=": it speaks agent v"+std::to_string(v->agent_version)+" and core v"+std::to_string(v->core_version);
            }
        }
        DeviceError e(why,response.result,response.detail,0,op);e.peer_version=peer;
        e.agent_version=versions.agent_version;e.agent_core=versions.core_version;throw e;
    }
    auto accepted=agent::decodeHelloAccepted(response.body);
    if(!accepted) {throw accepted.error();}
    if(accepted->lobby!=hello.device.empty()) {throw Error(ErrorKind::Protocol,"agent opened the wrong kind of connection");}
    return *accepted;
}
asio::ip::tcp::endpoint parseTcpEndpoint(const std::string &endpoint) {
    const auto colon=endpoint.rfind(':');
    if(!endpoint.starts_with("tcp://") || colon==std::string::npos || colon<=6) {throw Error(ErrorKind::Usage,"expected tcp://numeric-ip:port");}
    asio::error_code ec;
    auto address=asio::ip::make_address(endpoint.substr(6,colon-6),ec);
    if(ec) {throw Error(ErrorKind::Usage,"TCP address must be numeric");}
    const auto port=endpoint.substr(colon+1);size_t used=0;unsigned long number=0;
    try {number=std::stoul(port,&used);} catch(...) {throw Error(ErrorKind::Usage,"invalid TCP port");}
    if(used!=port.size() || !number || number>65535) {throw Error(ErrorKind::Usage,"invalid TCP port");}
    return {address,static_cast<uint16_t>(number)};
}
void connectTcp(asio::io_context &io,asio::ip::tcp::socket &tcp,const asio::ip::tcp::endpoint &target,
                std::chrono::milliseconds timeout,asio::error_code &ec) {
    // A timer bounds connect as well as subsequent requests.
    asio::steady_timer deadline(io,timeout);
    deadline.async_wait([&](auto error) {if(!error) {tcp.cancel();}});
    tcp.async_connect(target,[&](auto error) {ec=error;deadline.cancel();});
    io.run();io.restart();
}
}
void RequestHandle::cancel() const {
    if(!m_state) { return; }
    std::function<void()> interrupt;
    std::function<void(Error)> terminate;
    { std::lock_guard lock(m_state->mutex);
      if(m_state->done || m_state->cancelled.exchange(true)) { return; }
      interrupt=m_state->interrupt;terminate=m_state->terminate; }
    if(interrupt) { interrupt(); }
    if(terminate) {
        Error e(ErrorKind::Cancelled,"operation cancelled");
        {std::lock_guard lock(m_state->mutex);e.outcome_unknown=m_state->mutation;e.family=m_state->family;e.op=m_state->op;e.has_request_context=m_state->has_context;}
        terminate(e);
    }
}

struct Session::Impl
{
    SessionOptions options;
    asio::io_context io;
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> work;
    asio::ip::tcp::socket tcp{io};
    asio::serial_port serial{io};
    bool use_tcp=false;
    bool failed=false; // I/O-owned; work stays alive until explicit close.
    p::Scanner scanner{p::kMaxPayload};
    asio::steady_timer stale{io}, periodic{io}, command_tick{io};
    std::array<uint8_t,2048> input{};
    std::thread thread;
    Executor callbacks, services;
    std::mutex close_mutex;
    std::recursive_mutex sync_mutex;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::atomic<bool> closed{false};
    uint16_t max_payload=p::kMaxPayload;
    std::string failure="session closed";
    size_t admitted=0, pending_streams=0;
    std::shared_ptr<std::atomic<size_t>> callback_count=std::make_shared<std::atomic<size_t>>(0);
    std::shared_ptr<std::atomic<size_t>> service_count=std::make_shared<std::atomic<size_t>>(0);
    std::mutex delivery_mutex;
    std::deque<std::shared_ptr<detail::DeliverySlot>> deliveries;
    std::vector<std::weak_ptr<detail::Cancellation>> service_states;
    std::deque<Frame> events;
    Frame status_frame{};
    uint64_t status_sequence=0;
    std::deque<Frame> agent_events;
    uint64_t agent_dropped=0;
    uint64_t dropped=0;
    struct Observer { std::recursive_mutex mutex;bool active=true;EventHandler handler; };
    struct Mailbox {
        std::mutex mutex;
        std::deque<Frame> queue;
        std::map<uint64_t,std::shared_ptr<Observer>> observers;
        uint64_t dropped=0,sequence=0;
        bool scheduled=false;
    };
    std::shared_ptr<Mailbox> mailbox=std::make_shared<Mailbox>();
    struct Pending {
        uint8_t kind=0,family=0,op=0,seq=0;
        RequestLimits limits{};
        RequestPolicy policy{};
        // sent: the current attempt's frame has started going out.
        bool sent=false,completed=false;
        bool ambiguous=false; // a DISARM on the ID of an unanswered DISARM
        unsigned attempts=0;
        Bytes body;
        std::shared_ptr<Bytes> bytes;
        asio::steady_timer timer;
        Completion<Bytes> finish;
        std::shared_ptr<detail::Cancellation> cancellation;
        std::shared_ptr<detail::Cancellation> owner;
        std::shared_ptr<size_t> batch_remaining;
        bool resent=false;  // after a refusal of its core version
        unsigned begun=0;   // tells the timeout of one attempt from the next one's
        explicit Pending(asio::io_context &io_) : timer(io_) {}
    };
    std::map<uint8_t,std::shared_ptr<Pending>> pending;
    std::map<uint8_t,std::shared_ptr<GroupBuffer>> buffers;
    std::map<uint8_t,std::weak_ptr<CommandGroup>> commands;
    std::array<bool,256> retired{};
    std::array<uint64_t,256> retired_at{};
    std::bitset<256> retired_disarm; // retired by a DISARM
    std::optional<agent::HelloAccepted> hello;
    unsigned sequence=0;
    unsigned baud=0; // of an open serial port
    bool disarm_probed=false; // detectBaud() has sent a DISARM
    // What the device speaks: the host's own version until a refusal says otherwise (update_mode).
    // Written on the I/O thread, or before it starts.
    std::atomic<const detail::CoreVersion *> core{&detail::currentCore()};
    struct AgentPending {
        uint8_t op=0;
        std::chrono::milliseconds timeout{0};
        bool sent=false,completed=false;
        std::promise<agent::Response> promise;
        asio::steady_timer timer;
        explicit AgentPending(asio::io_context &i) : timer(i) {}
    };
    struct Write { std::shared_ptr<Bytes> bytes;std::shared_ptr<Pending> request;bool stream=false;bool ping=false;std::weak_ptr<CommandGroup> command={};bool managed=false;uint64_t command_generation=0;std::shared_ptr<AgentPending> agent_request={}; };
    std::deque<Write> writes;
    struct Ping {
        asio::steady_timer timer;
        TimeSample sample;
        std::shared_ptr<Bytes> bytes;
        Completion<TimeSample> finish;
        bool sent=false;
        std::vector<Completion<TimeSample>> waiters;
        explicit Ping(asio::io_context &i) : timer(i) {}
    };
    std::shared_ptr<Ping> ping;
    std::bitset<65536> ping_retired;
    uint32_t ping_sequence=0;
    uint64_t boot_generation=next_clock_generation.fetch_add(1), started_us=monotonicUs();
    ClockEstimator estimator;
    ClockModel clock;
    // Agent device connection: pings go to the agent; `clock` is the agent's
    // device model (ClockModel event) composed with this fit of the agent.
    bool agent_link=false;
    ClockEstimator agent_estimator;
    ClockModel agent_clock, device_model;
    bool have_device_model=false;
    uint64_t device_model_rx=0;
    uint8_t agent_ping_seq=0, agent_request_seq=0;
    std::map<uint8_t,std::shared_ptr<AgentPending>> agent_pending;

    Impl(const std::string &endpoint,SessionOptions opts) : options(std::move(opts)) {
        if(options.timeout.count()<=0 || options.timeout>std::chrono::seconds(60) ||
           options.read_retries>5 || !options.event_capacity || options.event_capacity>65536 ||
           !options.request_capacity || options.request_capacity>128 ||
           (options.baud==kBaudAuto && (options.detect_timeout.count()<=0 || options.detect_timeout>std::chrono::seconds(60)))) {
            throw Error(ErrorKind::Usage,"invalid session limits");
        }
        asio::error_code ec;
        if (options.agent && !endpoint.starts_with("tcp://"))
        {
            throw Error(ErrorKind::Usage, "an agent connection needs a tcp:// endpoint");
        }
        if (endpoint.starts_with("tcp://"))
        {
            use_tcp = true;
            connectTcp(io, tcp, parseTcpEndpoint(endpoint), options.timeout, ec);
            if (!ec && options.agent)
            {
                hello = performHello(io, tcp, scanner, *options.agent, options.timeout);
                // A lobby has no device clock; a device connection pings the agent.
                agent_link = !hello->lobby;
                if (!agent_link) { options.periodic_time = false; }
            }
        }
        else if (endpoint.starts_with("serial://") && endpoint.size() > 9)
        {
            (void)serial.open(endpoint.substr(9), ec);
#ifdef _WIN32
            // Some USB-UART drivers briefly retain exclusive ownership after
            // the preceding CLI exits. Retrying open is safe: no request has
            // been sent. A missing port is waited for as long as the session
            // timeout; a held one longer if that is short.
            const auto open_start = std::chrono::steady_clock::now();
            auto transient_open_error = [&]
            {
                // Serial CreateFile errors are Win32 codes, not Asio's
                // WSAEACCES socket error (asio::error::access_denied).
                return ec.category() == asio::error::get_system_category() &&
                       (ec.value() == ERROR_ACCESS_DENIED || ec.value() == ERROR_FILE_NOT_FOUND);
            };
            while (transient_open_error() &&
                   std::chrono::steady_clock::now() - open_start <
                       (ec.value() == ERROR_ACCESS_DENIED ? std::max(options.timeout, kHeldPortWait) : options.timeout))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                (void)serial.open(endpoint.substr(9), ec);
            }
#else
            // Linux lets any program open a port that another one has. This lock is shared, so that sessions don't exclude each
            // other, and a program that flashes the board over its port asks for the whole one. DISARM never waits for it.
            // It comes before every setting: those belong to the port, so they would change the rate of a program that flashes.
            if (!ec && ::flock(serial.native_handle(), LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK && !options.detect_with_disarm)
            {
                ec = asio::error_code(EBUSY, asio::error::get_system_category());
            }
#endif
            if (!ec)
            {
                baud = options.baud == kBaudAuto ? kDefaultBaud : options.baud;
                (void)serial.set_option(BaudRate{baud}, ec);
            }
            if (!ec)
            {
                (void)serial.set_option(asio::serial_port::character_size(8), ec);
            }
            if (!ec)
            {
                (void)serial.set_option(asio::serial_port::parity(asio::serial_port::parity::none), ec);
            }
            if (!ec)
            {
                (void)serial.set_option(asio::serial_port::stop_bits(asio::serial_port::stop_bits::one), ec);
            }
#ifndef _WIN32
            if (!ec)
            {
                (void)serial.set_option(asio::serial_port::flow_control(asio::serial_port::flow_control::none), ec);
            }
#else
            // Asio's Windows open() already disables flow control, DTR and
            // RTS. Its flow_control(none) option re-enables both lines, which
            // toggles ESP32 auto-reset circuitry on every CLI invocation.
            if (!ec)
            {
                // Asio 1.30.2 waits for a 1 ms inter-byte gap or a full read
                // buffer. Continuous streams can therefore hide a ping reply
                // in a 2048-byte read for tens of ms. Return on the first byte
                // instead (Win32 COMMTIMEOUTS documented special mode).
                // The constant only bounds idle reads; bytes return at once.
                COMMTIMEOUTS timeouts{};
                if (!::GetCommTimeouts(serial.native_handle(), &timeouts))
                {
                    ec = asio::error_code(static_cast<int>(::GetLastError()), asio::error::get_system_category());
                }
                else
                {
                    timeouts.ReadIntervalTimeout = MAXDWORD;
                    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
                    timeouts.ReadTotalTimeoutConstant = 1000;
                    if (!::SetCommTimeouts(serial.native_handle(), &timeouts))
                    {
                        ec = asio::error_code(static_cast<int>(::GetLastError()), asio::error::get_system_category());
                    }
                }
            }
#endif
        }
        else
        {
            throw Error(ErrorKind::Usage, "expected tcp://numeric-ip:port or serial://device");
        }
        if (ec)
        {
            throw openError(ec);
        }

        const bool detected=!use_tcp && options.baud==kBaudAuto;
        if(detected) {detectBaud();}
        work.emplace(asio::make_work_guard(io));
        read();
        // Frames that arrived with the agent's Hello response, or with the
        // answer that gave the rate away, are already buffered.
        if(hello || detected) { asio::post(io,[this]{ p::Scanner::Frame f;while(scanner.next(f)) {receive(f);} }); }
        if(options.periodic_time) { schedulePing(std::chrono::milliseconds(100)); }
        thread=std::thread([this]{io.run();});
    }
    // Before the I/O thread starts: find the rate the device answers GET_INFO
    // (or DISARM, detect_with_disarm) at. The port stays open and only its rate changes, because opening a port
    // can reset the board.
    void detectBaud() {
        std::vector<unsigned> rates;
        auto add=[&](unsigned rate) {if(rate && std::find(rates.begin(),rates.end(),rate)==rates.end()) {rates.push_back(rate);}};
        add(options.last_baud);add(kDefaultBaud);
        for(const auto rate:p::kLinkBaudRates) {add(rate);}
        // Every attempt has a sequence ID of its own, so an answer to an earlier
        // one proves nothing. Start anywhere: an earlier session's answers may
        // still be on their way.
        sequence=static_cast<unsigned>(monotonicUs()%256);
        const auto deadline=std::chrono::steady_clock::now()+options.detect_timeout;
        // The first rate is almost always right, so no answer there more likely
        // means a lost frame than a wrong rate. The first round asks it twice: the
        // other rates take longer than the 1 s command watchdog (hw_tests/D-58).
        rates.insert(rates.begin(),rates.front());
        for(bool first=true;;first=false) {
            bool any=false;
            for(size_t i=first ? 0 : 1;i<rates.size();++i) {
                const auto rate=rates[i];
                const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now());
                if(left.count()<=0) {throw detectError(ErrorKind::Timeout,"no device answered at any baud rate");}
                asio::error_code ec;
                (void)serial.set_option(BaudRate{rate},ec);
                if(ec) {continue;} // the adapter does not have this rate
                any=true;
                if(answersAt(static_cast<uint8_t>(sequence++%256),std::min(left,kDetectWait))) {baud=rate;return;}
            }
            if(!any) {throw detectError(ErrorKind::Connection,"the serial port refused every baud rate");}
        }
    }
    // A failed search. With DISARM probes the device may have received one.
    Error detectError(ErrorKind kind,const std::string &why) {
        if(!options.detect_with_disarm) {return Error(kind,why);}
        return contextError(kind,why,static_cast<uint8_t>(p::defs::Family::System),
                            static_cast<uint8_t>(p::defs::SystemOp::Disarm),disarm_probed);
    }
    // One GET_INFO (or DISARM, detect_with_disarm) at the port's rate; true when
    // its answer came. The refusal of a device with another core version throws:
    // it carries no ID, so it may answer an earlier probe and doesn't prove the
    // rate, but its version is right.
    bool answersAt(uint8_t seq,std::chrono::milliseconds wait,bool again_in_its_version=true) {
        // The adapter may still hold bytes of the rate before.
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
#ifdef _WIN32
        ::PurgeComm(serial.native_handle(),PURGE_RXCLEAR|PURGE_TXCLEAR);
#else
        ::tcflush(serial.native_handle(),TCIOFLUSH);
#endif
        scanner=p::Scanner(p::kMaxPayload);
        const bool disarm=options.detect_with_disarm;
        const auto version=core.load()->core;
        const std::array<uint8_t,4> request{version,seq,static_cast<uint8_t>(p::defs::Family::System),
                                            static_cast<uint8_t>(disarm ? p::defs::SystemOp::Disarm : p::defs::SystemOp::GetInfo)};
        Bytes frame(p::frameSize(request.size()));
        p::encodeFrame(frame.data(),frame.size(),disarm ? msg::kDisarm : msg::kCoreCommand,request.data(),request.size());
        std::optional<uint8_t> refused_by; // the core version that refused the request
        bool found=false,expired=false;asio::error_code io_error;
        auto cancel=[&] {asio::error_code ignored;(void)serial.cancel(ignored);};
        asio::steady_timer timer(io,wait);
        timer.async_wait([&](auto ec) {if(!ec) {expired=true;cancel();}});
        disarm_probed=disarm;
        asio::async_write(serial,asio::buffer(frame),[&](auto ec,size_t) {if(ec && !expired && !found) {io_error=ec;}});
        std::function<void()> next=[&] {
            serial.async_read_some(asio::buffer(input),[&](auto ec,size_t n) {
                if(ec) {if(!expired && !found) {io_error=ec;}return;}
                for(size_t offset=0;offset<n;) {
                    size_t space=0;auto *dst=scanner.writable(space);const auto count=std::min(space,n-offset);
                    if(!count) {io_error=asio::error::no_buffer_space;return;}
                    std::copy_n(input.data()+offset,count,dst);scanner.commit(count);offset+=count;
                    p::Scanner::Frame f;
                    while(!found && scanner.next(f)) {
                        if(f.msg_type!=msg::kCoreResponse || f.len<6) {continue;}
                        if(f.payload[1]!=seq && !detail::refusesCoreVersion(f.payload,f.len,version)) {continue;}
                        if(f.payload[0]!=version) {refused_by=f.payload[0];found=true;continue;}
                        found=f.payload[2]==request[2] && f.payload[3]==request[3];
                    }
                }
                if(!found && !expired && !io_error) {next();}
            });
        };
        next();
        io.restart();
        while(!found && !expired && !io_error && io.run_one()) {}
        timer.cancel();cancel();
        io.run();io.restart();
        if(io_error) {throw detectError(ErrorKind::Connection,"serial port: "+io_error.message());}
        // In update mode, ask again in the device's own version. That answer carries the ID.
        if(refused_by && again_in_its_version && adopt(*refused_by)) {return answersAt(static_cast<uint8_t>(sequence++%256),wait,false);}
        if(refused_by) {
            auto e=detectError(ErrorKind::Protocol,detail::incompatibleCore(*refused_by));
            e.outcome_unknown=false; // refused, so nothing was applied
            e.peer_version=*refused_by;throw e;
        }
        return found;
    }
    void dispatch(Task task) {
        auto dispatcher=options.dispatcher;
        callbacks.post([dispatcher=std::move(dispatcher),task=std::move(task)]() mutable {
            if(dispatcher) { dispatcher(std::move(task)); } else { task(); }
        });
    }
    void drainDeliveries() {
        // delivery_mutex is held while posting, preserving order even when a
        // service parser and I/O finish on different threads.
        while(!deliveries.empty() && deliveries.front()->ready) {
            auto slot=std::move(deliveries.front());deliveries.pop_front();
            if(slot->task) {dispatch(std::move(slot->task));}
        }
    }
    void reserveReply(const std::shared_ptr<detail::Cancellation> &owner) {
        if(!owner) {return;}std::lock_guard lock(owner->mutex);if(owner->done) {return;}
        auto slot=std::make_shared<detail::DeliverySlot>();
        std::lock_guard delivery(delivery_mutex);deliveries.push_back(slot);owner->reply_slot=std::move(slot);
    }
    void releaseReply(const std::shared_ptr<detail::Cancellation> &owner) {
        if(!owner) {return;}std::lock_guard lock(owner->mutex);
        if(auto slot=std::move(owner->reply_slot)) {std::lock_guard delivery(delivery_mutex);slot->ready=true;drainDeliveries();}
    }
    void deliver(Task task,const std::shared_ptr<detail::Cancellation> &owner={}) {
        std::shared_ptr<detail::DeliverySlot> slot;
        if(owner) {std::lock_guard lock(owner->mutex);slot=std::move(owner->reply_slot);}
        std::lock_guard delivery(delivery_mutex);
        if(!slot) {slot=std::make_shared<detail::DeliverySlot>();deliveries.push_back(slot);}
        slot->task=std::move(task);slot->ready=true;drainDeliveries();
    }
    void complete(const std::shared_ptr<Pending> &r,std::expected<Bytes,Error> result,bool retire=false) {
        if(r->completed) { return; }
        r->completed=true;r->timer.cancel();
        {std::lock_guard lock(r->cancellation->mutex);r->cancellation->done=true;r->cancellation->interrupt={};}
        if(retire) { retireSeq(*r); }
        if(auto it=pending.find(r->seq);it!=pending.end() && it->second==r) { pending.erase(it); }
        if(writes.size()>1) {
            auto first=std::next(writes.begin());
            writes.erase(std::remove_if(first,writes.end(),[&](const Write &w){return w.request==r;}),writes.end());
        }
        { std::lock_guard lock(mutex);--admitted; }
        if(!r->batch_remaining || --*r->batch_remaining==0) {reserveReply(r->owner);}
        r->finish(std::move(result));
    }
    Error error(const std::shared_ptr<Pending> &r,ErrorKind kind,const std::string &why) {
        return contextError(kind,why,r->family,r->op,r->policy.mutation && r->sent);
    }
    void fail(const std::string &why) {
        if(failed) {return;}failed=true;
        { std::lock_guard lock(mutex);closed=true;failure=why; }
        cv.notify_all();
        for(auto &[id,buffer]:buffers) {(void)id;buffer->invalidate();}buffers.clear();
        for(auto &[id,weak]:commands) {(void)id;if(auto command=weak.lock()) {command->stop();}}commands.clear();
        Frame lost{0,{}};{std::lock_guard lock(mutex);lost.generation=boot_generation;}notify(std::move(lost));
        // Completing removes entries, so retain ownership of the first one.
        while(!pending.empty()) { auto r=pending.begin()->second;complete(r,std::unexpected(error(r,ErrorKind::Connection,why)),true); }
        if(ping) { finishPing(std::unexpected(Error(ErrorKind::Connection,why)),true); }
        for(auto &[seq,request]:agent_pending) {(void)seq;failAgent(*request,ErrorKind::Connection,why);}
        agent_pending.clear();
        asio::error_code ec;(void)tcp.close(ec);(void)serial.close(ec);stale.cancel();periodic.cancel();command_tick.cancel();writes.clear();
    }
    void failAgent(AgentPending &request,ErrorKind kind,const std::string &why) {
        request.completed=true;request.timer.cancel();
        const auto op=static_cast<p::defs::AgentOp>(request.op);
        const bool read=op==p::defs::AgentOp::ListDevices || op==p::defs::AgentOp::ClientList;
        Error e(kind,why);e.outcome_unknown=request.sent && !read;
        request.promise.set_exception(std::make_exception_ptr(e));
    }
    // A queued frame whose owner no longer wants it sent.
    bool abandoned(const Write &w) const {
        if(w.request && (w.request->completed || w.request->bytes!=w.bytes)) {return true;}
        if(w.agent_request && w.agent_request->completed) {return true;}
        if(w.ping && (!ping || ping->bytes!=w.bytes)) {return true;}
        if(w.managed) {auto c=w.command.lock();return !c || !c->active() || c->queueGeneration()!=w.command_generation;}
        return false;
    }
    void pruneQueued() {
        if(writes.size()<2) {return;}
        auto first=std::next(writes.begin()); // the first one is going out
        writes.erase(std::remove_if(first,writes.end(),[this](const Write &w) {return abandoned(w);}),writes.end());
    }
    // DISARM goes out even when no ID is free. A late reply to a retired
    // request fails its family/op correlation unless that request was a DISARM
    // too, so those IDs come last. The ID stays retired for everything else.
    std::optional<uint8_t> retiredIdForDisarm() {
        std::optional<uint8_t> ambiguous;
        for(unsigned i=0;i<256;++i) {
            const auto seq=static_cast<uint8_t>((sequence+i)%256);
            if(pending.contains(seq)) {continue;}
            if(!retired_disarm[seq]) {return seq;}
            if(!ambiguous) {ambiguous=seq;}
        }
        return ambiguous;
    }
    // After a refusal. False when the session can't speak this version, or already does.
    bool adopt(uint8_t version) {
        const auto &current=detail::currentCore();
        const auto *known=version==current.core?&current:detail::findOlderCore(version);
        if(!options.update_mode || !known || known==core) {return false;}
        core=known;return true;
    }
    bool updateOnly() const {return core!=&detail::currentCore();}
    void requireCurrent() const {
        if(updateOnly()) {throw Error(ErrorKind::Usage,detail::notInUpdateMode(*core.load()));}
    }
    void begin(const std::shared_ptr<Pending> &r) {
        if(closed) { complete(r,std::unexpected(error(r,ErrorKind::Connection,failure)));return; }
        if(r->cancellation->cancelled) { complete(r,std::unexpected(error(r,ErrorKind::Cancelled,"request cancelled")));return; }
        if(r->limits.generation && r->limits.generation!=boot_generation) {
            auto rebooted=error(r,ErrorKind::Protocol,"device rebooted before the request could be submitted");
            rebooted.boot_changed=true;
            complete(r,std::unexpected(std::move(rebooted)));
            return;
        }
        const auto &version=*core.load();
        if(updateOnly() && (r->kind==msg::kDiagQuery || !detail::updateModeAllows(version,r->family,r->op))) {
            complete(r,std::unexpected(contextError(ErrorKind::Usage,detail::notInUpdateMode(version),r->family,r->op,false)));return;
        }
        unsigned tried=0;
        while(tried<256 && (retiredSeq(static_cast<uint8_t>(sequence%256)) || pending.contains(static_cast<uint8_t>(sequence%256)))) { ++sequence;++tried; }
        std::optional<uint8_t> id;
        if(tried<256) {id=static_cast<uint8_t>(sequence%256);}
        else if(r->kind==msg::kDisarm) {id=retiredIdForDisarm();r->ambiguous=id && retired_disarm[*id];}
        if(!id) { complete(r,std::unexpected(error(r,ErrorKind::Connection,"sequence IDs exhausted; reconnect")));return; }
        r->seq=*id;sequence=*id+1U;r->sent=false;
        const bool is_core=r->kind!=msg::kDiagQuery;
        // Sized once: GCC 13 at -O2 reports a false -Wstringop-overflow for the
        // grow-then-insert path of a two-byte vector (seen in ros-jazzy, H4a).
        Bytes payload;payload.reserve(4+r->body.size());
        payload.push_back(is_core ? version.core : version.diag);payload.push_back(r->seq);
        if(is_core) { payload.push_back(r->family); }payload.push_back(r->op);
        payload.insert(payload.end(),r->body.begin(),r->body.end());
        if(payload.size()>maxPayload()) { complete(r,std::unexpected(error(r,ErrorKind::Usage,"request exceeds device payload cap")));return; }
        r->bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));
        p::encodeFrame(r->bytes->data(),r->bytes->size(),r->kind,payload.data(),payload.size());
        pending.emplace(r->seq,r);
        pruneQueued();
        if (r->kind==msg::kDisarm && r->body.empty()) {
            // Priority DISARM can pass a queued write. Withdraw any older ARM
            // it would pass, since the device would see it as a new request.
            for (auto it=pending.begin(); it!=pending.end();) {
                auto older=(it++)->second;
                if (!older->sent && older->kind==msg::kCoreCommand &&
                    older->family==static_cast<uint8_t>(p::defs::Family::System) &&
                    older->op==static_cast<uint8_t>(p::defs::SystemOp::Arm)) {
                    complete(older,std::unexpected(error(older,ErrorKind::Cancelled,"ARM cancelled by DISARM before sending")));
                }
            }
        }
        const auto tx_limit=options.request_capacity+8+(r->kind==msg::kDisarm?1U:0U);
        if(writes.size()>=tx_limit) { complete(r,std::unexpected(error(r,ErrorKind::Connection,"TX queue full")));return; }
        Write queued{r->bytes,r,false,false};
        if(r->kind==msg::kDisarm && !writes.empty()) {writes.insert(std::next(writes.begin()),std::move(queued));}
        else {writes.push_back(std::move(queued));}
        if(writes.size()==1) { write(); }
        r->timer.expires_after(r->limits.timeout.count()>0?r->limits.timeout:options.timeout);
        r->timer.async_wait([this,r,attempt=++r->begun](auto ec) {
            if(ec || r->completed || r->begun!=attempt) { return; }
            retireSeq(*r);pending.erase(r->seq);
            // A timed-out frame still queued for TX must never be sent later.
            if(r->policy.auto_retry && r->limits.retry && r->attempts++<options.read_retries && !r->cancellation->cancelled) {
                r->bytes.reset();begin(r);
            } else { complete(r,std::unexpected(error(r,ErrorKind::Timeout,"request timed out; query device after an uncertain mutation")),true); }
        });
    }
    void retireSeq(const Pending &r) {
        retired[r.seq]=true;retired_at[r.seq]=monotonicUs();
        if(r.kind==msg::kDisarm && r.sent) {retired_disarm[r.seq]=true;} // unsent: no reply can come
    }
    // I/O thread only. With a quarantine, a timed-out ID is reusable after it;
    // a late reply to the old request then fails the family/op correlation.
    bool retiredSeq(uint8_t seq) {
        if(retired[seq] && options.retire_quarantine.count()>0 &&
           monotonicUs()-retired_at[seq]>=static_cast<uint64_t>(options.retire_quarantine.count())*1000U) {retired[seq]=false;retired_disarm[seq]=false;}
        return retired[seq];
    }
    uint16_t maxPayload() const { std::lock_guard lock(mutex);return max_payload; }
    // Submits a request whose raw reply `convert` turns into the completion's
    // result; the completion then runs through deliver, in reply order.
    template <typename T,typename Convert>
    RequestHandle submitConverted(uint8_t kind,uint8_t family,uint8_t op,Bytes body,std::shared_ptr<void> reservation,
                                  Completion<T> completion,Convert convert,RequestLimits limits={}) {
        return submit(kind,family,op,std::move(body),
            [this,reservation=std::move(reservation),completion=std::move(completion),convert=std::move(convert)](std::expected<Bytes,Error> data) mutable {
                std::expected<T,Error> result=convert(std::move(data));
                deliver([reservation=std::move(reservation),completion=std::move(completion),result=std::move(result)]() mutable {completion(std::move(result));});
            },{},limits);
    }
    RequestHandle submit(uint8_t kind,uint8_t family,uint8_t op,Bytes body,Completion<Bytes> finish,
                         std::shared_ptr<detail::Cancellation> owner={},RequestLimits limits={}) {
        auto r=std::make_shared<Pending>(io);r->kind=kind;r->family=family;r->op=op;r->body=std::move(body);
        r->limits=limits;
        r->policy=requestPolicy(kind,family,op);r->finish=std::move(finish);
        r->owner=std::move(owner);
        r->cancellation=std::make_shared<detail::Cancellation>();
        { std::lock_guard lock(mutex);
          if(admitted>=options.request_capacity+(kind==msg::kDisarm?1U:0U)) { throw Error(ErrorKind::Usage,"request capacity exhausted"); }
          ++admitted; }
        if(closed) {
            { std::lock_guard lock(mutex);--admitted; }
            r->finish(std::unexpected(contextError(ErrorKind::Connection,"session closed",family,op,false)));
        } else {
            // Serialize cancellation submission with close, so no handler is
            // posted to an io_context which has already finished.
            std::lock_guard closing(close_mutex);
            if(closed) {
                { std::lock_guard lock(mutex);--admitted; }
                r->finish(std::unexpected(contextError(ErrorKind::Connection,"session closed",family,op,false)));
            } else {
                r->cancellation->interrupt=[this,weak=std::weak_ptr<Pending>(r)] {
                    std::lock_guard guard(close_mutex);if(closed) { return; }
                    asio::post(io,[this,weak] { if(auto r_=weak.lock();r_ && !r_->completed) {
                        complete(r_,std::unexpected(error(r_,ErrorKind::Cancelled,"request cancelled")),true);
                    }});
                };
                asio::post(io,[this,r]{begin(r);});
            }
        }
        return RequestHandle(r->cancellation);
    }
    // The std::thread object belongs to close(), which joins it; asking the
    // executor needs no lock.
    bool onIoThread() {return io.get_executor().running_in_this_thread();}
    Bytes exchange(uint8_t kind,uint8_t family,uint8_t op,std::span<const uint8_t> body,
                   ClockModel *reply_clock=nullptr,uint64_t *reply_generation=nullptr,uint64_t generation=0) {
        std::unique_lock calls(sync_mutex,std::defer_lock);if(kind!=msg::kDisarm) {calls.lock();}
        if(onIoThread()) { throw Error(ErrorKind::Usage,"sync request on I/O thread"); }
        const auto service_context=currentOperation();
        if(service_context && service_context->cancelled) { throw Error(ErrorKind::Cancelled,"operation cancelled"); }
        releaseReply(service_context);
        if(service_context) {
            std::lock_guard lock(service_context->mutex);
            service_context->family=family;service_context->op=op;service_context->has_context=true;
            // Queued mutations can still reach the device; conservatively
            // retain uncertainty across the entire composite operation.
            if(requestPolicy(kind,family,op).mutation) {service_context->mutation=true;}
        }
        auto promise=std::make_shared<std::promise<std::expected<Bytes,Error>>>();auto future=promise->get_future();
        auto handle=submit(kind,family,op,Bytes(body.begin(),body.end()),[this,promise,reply_clock,reply_generation](auto result) {
            if(result) {
                std::lock_guard lock(mutex);
                if(reply_clock) {*reply_clock=aged(clock);}
                if(reply_generation) {*reply_generation=boot_generation;}
            }
            promise->set_value(std::move(result));
        },service_context,{.generation=generation});
        bool cancel_after_binding=false;
        if(service_context) {
            std::lock_guard lock(service_context->mutex);
            service_context->interrupt=[handle]{handle.cancel();};
            cancel_after_binding=service_context->cancelled;
        }
        // cancel() may acquire close_mutex. Never call it with the owner lock:
        // close holds close_mutex while joining I/O, whose completion needs the
        // owner lock to reserve reply order.
        if(cancel_after_binding) {handle.cancel();}
        auto result=future.get();
        if(service_context) { std::lock_guard lock(service_context->mutex);service_context->interrupt={}; }
        if(!result) { throw result.error(); }return std::move(*result);
    }
    void finishPing(std::expected<TimeSample,Error> result,bool retire=false) {
        auto current=std::move(ping);if(!current) { return; }current->timer.cancel();
        if(retire) { ping_retired[current->sample.id]=true; }
        current->finish(result);
        for(auto &waiter:current->waiters) {waiter(result);}
    }
    void startPing(Completion<TimeSample> finish) {
        if(closed) { finish(std::unexpected(Error(ErrorKind::Connection,"session closed")));return; }
        if(ping) {ping->waiters.push_back(std::move(finish));return;}
        unsigned tried=0;while(tried<65536 && ping_retired[ping_sequence%65536]) {++ping_sequence;++tried;}
        if(tried==65536) { finish(std::unexpected(Error(ErrorKind::Connection,"time ping IDs exhausted; reconnect")));return; }
        auto current=std::make_shared<Ping>(io);current->sample.id=static_cast<uint16_t>(ping_sequence++%65536);current->finish=std::move(finish);
        if(agent_link) {
            // The agent answers with its own clock (agent.md, TimePing).
            current->sample.id=++agent_ping_seq;
            const auto payload=agent::encodeCommand({agent_ping_seq,static_cast<uint8_t>(p::defs::AgentOp::TimePing),{}});
            current->bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));
            p::encodeFrame(current->bytes->data(),current->bytes->size(),msg::kAgentCommand,payload.data(),payload.size());
        } else {
        std::array<uint8_t,p::time_wire::kRequestBytes> payload{};p::time_wire::request(payload.data(),payload.size(),current->sample.id);
        current->bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));
        p::encodeFrame(current->bytes->data(),current->bytes->size(),msg::kTimeRequest,payload.data(),payload.size());
        }
        ping=current;
        if(writes.size()>=options.request_capacity+8) { finishPing(std::unexpected(Error(ErrorKind::Connection,"TX queue full")));return; }
        writes.push_back({current->bytes,{},false,true});if(writes.size()==1) {write();}
        current->timer.expires_after(options.timeout);current->timer.async_wait([this,current](auto ec) {
            if(!ec && ping==current) { finishPing(std::unexpected(Error(ErrorKind::Timeout,"time ping timed out")),true); }
        });
    }
    void schedulePing(std::chrono::milliseconds delay) {
        periodic.expires_after(delay);periodic.async_wait([this](auto ec) {
            if(ec || closed) {return;}
            if(!ping) {startPing([](auto){});}
            schedulePing(monotonicUs()-started_us<3000000?std::chrono::milliseconds(200):std::chrono::milliseconds(1000));
        });
    }
    void notify(Frame frame) {
        bool schedule=false;
        if(frame.type) {std::lock_guard lock(mutex);
          if(frame.type==msg::kStatusStream) {status_frame=frame;++status_sequence;}
          if(events.size()==options.event_capacity) {events.pop_front();++dropped;}events.push_back(frame);
          if(frame.type==msg::kAgentEvent) {
              if(agent_events.size()==Session::kAgentEventCapacity) {agent_events.pop_front();++agent_dropped;}
              agent_events.push_back(frame);
          }}
        if(!options.observe_streams && frame.type>=p::defs::kSubGroupChannelFirst && frame.type<p::defs::kSubGroupChannelFirst+p::defs::kSubGroupChannelCount) {cv.notify_all();return;}
        {std::lock_guard lock(mailbox->mutex);
          if(!mailbox->observers.empty()) {
              if(mailbox->queue.size()==options.event_capacity) {mailbox->queue.pop_front();++mailbox->dropped;}
              mailbox->queue.push_back(std::move(frame));
              if(!mailbox->scheduled) {mailbox->scheduled=true;schedule=true;}
          } }
        cv.notify_all();
        if(schedule) { dispatch([box=mailbox]{drainNotifications(box);}); }
    }
    static void drainNotifications(const std::shared_ptr<Mailbox> &box) {
        std::deque<Frame> batch;std::vector<std::shared_ptr<Observer>> targets;
        {std::lock_guard lock(box->mutex);batch.swap(box->queue);box->scheduled=false;
         for(auto &[id,observer]:box->observers) {(void)id;targets.push_back(observer);} }
        for(const auto &frame:batch) {
            // NOLINTNEXTLINE(bugprone-empty-catch): an application callback must not kill delivery
            for(auto &observer:targets) {std::lock_guard lock(observer->mutex);if(observer->active) {try {observer->handler(frame);}catch(...) {}}}
        }
    }
    void commandTick() {
        if(closed || commands.empty()) {return;}
        command_tick.expires_after(std::chrono::milliseconds(1));command_tick.async_wait([this](auto ec) {
            if(ec || closed) {return;}
            for(auto it=commands.begin();it!=commands.end();) {
                auto command=it->second.lock();
                if(!command || !command->active()) {it=commands.erase(it);continue;}
                Bytes payload;uint64_t generation=0;
                if(writes.size()<options.request_capacity+8 && command->poll(monotonicUs(),payload,generation)) {
                    auto bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));
                    p::encodeFrame(bytes->data(),bytes->size(),static_cast<uint8_t>(p::defs::kCmdGroupChannelFirst+it->first),payload.data(),payload.size());
                    Write queued{bytes,{},false,false,command,true,generation};
                    if(writes.empty()) {writes.push_back(std::move(queued));write();}
                    else {
                        auto position=std::next(writes.begin());
                        while(position!=writes.end() && (position->managed || (position->request && position->request->kind==msg::kDisarm))) {++position;}
                        writes.insert(position,std::move(queued));
                    }
                }++it;
            }commandTick();
        });
    }
    // I/O thread: device time to this host's clock through the agent.
    void recompose() {
        ClockModel composed;
        if(have_device_model) {
            const auto now=monotonicUs();
            auto d2a=device_model;d2a.age_us+=now>=device_model_rx?now-device_model_rx:0;
            auto a2c=agent_clock;a2c.age_us=now>=a2c.updated_us?now-a2c.updated_us:0;
            composed=agent::composeClock(d2a,a2c);
        }
        std::lock_guard lock(mutex);clock=composed;
    }
    void agentResponse(const p::Scanner::Frame &f) {
        auto response=agent::decodeResponse({f.payload,f.len});
        if(!response || response->version!=agent::kVersion) {return;}
        if(response->op==static_cast<uint8_t>(p::defs::AgentOp::TimePing)) {
            if(!agent_link || !ping || !ping->sent || ping->sample.id!=response->seq) {return;}
            auto agent_us=agent::decodeTimePing(response->body);
            if(response->result!=static_cast<uint8_t>(p::defs::Result::Ok) || !agent_us) {
                finishPing(std::unexpected(Error(ErrorKind::Protocol,"invalid agent time ping answer")),true);return;
            }
            auto sample=ping->sample;sample.esp_rx_us=*agent_us;sample.esp_tx_us=*agent_us;sample.host_rx_us=monotonicUs();
            // The agent's clock does not restart with the device: fit it in one
            // generation, and report the device's generation as a direct ping does.
            auto fit=sample;fit.boot_generation=0;
            agent_estimator.add(fit);agent_clock=agent_estimator.model(sample.host_rx_us);recompose();
            {std::lock_guard lock(mutex);sample.boot_generation=boot_generation;}
            finishPing(sample);return;
        }
        auto it=agent_pending.find(response->seq);
        if(it==agent_pending.end() || it->second->op!=response->op || !it->second->sent) {return;}
        auto request=it->second;agent_pending.erase(it);request->completed=true;request->timer.cancel();
        // NOLINTNEXTLINE(cppcoreguidelines-slicing): the version left out was checked above
        request->promise.set_value(static_cast<agent::Response>(*response));
    }
    void startAgentRequest(const std::shared_ptr<AgentPending> &request,Bytes body) {
        if(closed) {request->promise.set_exception(std::make_exception_ptr(Error(ErrorKind::Connection,failure)));return;}
        pruneQueued();
        unsigned tried=0;
        while(tried<256 && agent_pending.contains(++agent_request_seq)) {++tried;}
        if(tried==256 || writes.size()>=options.request_capacity+8) {
            request->promise.set_exception(std::make_exception_ptr(Error(ErrorKind::Connection,"agent request queue full")));return;
        }
        const auto seq=agent_request_seq;
        const auto payload=agent::encodeCommand({seq,request->op,std::move(body)});
        auto bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));
        if(!p::encodeFrame(bytes->data(),bytes->size(),msg::kAgentCommand,payload.data(),payload.size())) {
            request->promise.set_exception(std::make_exception_ptr(Error(ErrorKind::Usage,"agent command too large")));return;
        }
        agent_pending[seq]=request;
        request->timer.expires_after(request->timeout.count()>0?request->timeout:options.timeout);
        request->timer.async_wait([this,seq,request](auto ec) {
            if(ec) {return;}
            auto it=agent_pending.find(seq);if(it==agent_pending.end() || it->second!=request) {return;}
            // A timed-out command still queued for TX must never be sent later.
            agent_pending.erase(it);failAgent(*request,ErrorKind::Timeout,"agent did not answer");
        });
        Write queued{bytes,{},false,false};queued.agent_request=request;
        writes.push_back(std::move(queued));if(writes.size()==1) {write();}
    }
    // The device has another core version. Its refusal names no request, but it
    // refuses every core request alike, so all that were sent fail. In update mode
    // GET_INFO and DISARM go out again, once, in the device's version: it applied nothing,
    // and neither does harm twice. What still waits to be sent changes its version too.
    void refusedVersion(uint8_t version) {
        const bool adopted=adopt(version);
        std::vector<std::shared_ptr<Pending>> refused,waiting;
        if(adopted) {for(const auto &w:writes) {if(w.request && !w.request->sent && !abandoned(w)) {waiting.push_back(w.request);}}}
        for(auto &[seq,r]:pending) {(void)seq;if(r->sent && r->kind!=msg::kDiagQuery) {refused.push_back(r);}}
        for(auto &r:refused) {
            const bool info=r->family==static_cast<uint8_t>(p::defs::Family::System) && r->op==static_cast<uint8_t>(p::defs::SystemOp::GetInfo);
            if(adopted && !r->resent && (info || r->kind==msg::kDisarm)) {r->resent=true;again(r);continue;}
            auto refusal=error(r,ErrorKind::Protocol,detail::incompatibleCore(version));
            refusal.peer_version=version;
            // The device applied nothing of the refused request. With several
            // out, one may have reached the version that ran before a reboot.
            if(refused.size()==1) {refusal.outcome_unknown=false;}
            complete(r,std::unexpected(std::move(refusal)),true);
        }
        for(auto &r:waiting) {if(!r->completed) {again(r);}}
    }
    // Encode a request anew: with the version that the session speaks now, and another ID.
    void again(const std::shared_ptr<Pending> &r) {pending.erase(r->seq);r->bytes.reset();begin(r);}
    // Everything known from before the boot is void: clocks, buffers, commands and requests.
    void rebooted() {
        {std::lock_guard lock(mutex);boot_generation=next_clock_generation.fetch_add(1);clock={};}
        estimator.reset();started_us=monotonicUs();have_device_model=false;
        for(auto &[id,buffer]:buffers) {(void)id;buffer->invalidate();}buffers.clear();
        for(auto &[id,weak]:commands) {(void)id;if(auto command=weak.lock()) {command->stop();}}commands.clear();
        if(ping) {Error e(ErrorKind::Protocol,"device reboot during ping");e.boot_changed=true;finishPing(std::unexpected(e),true);}
        while(!pending.empty()) {
            auto r=pending.begin()->second;auto e=error(r,ErrorKind::Protocol,"device reboot during request");e.boot_changed=true;
            complete(r,std::unexpected(e),true);
        }
    }
    // The ClockModel event updates the composed clock, then goes to
    // consumers like every other agent event.
    void agentClockModel(const p::Scanner::Frame &f) {
        if(auto event=agent::decodeEvent({f.payload,f.len});
           event && event->event==static_cast<uint8_t>(p::defs::AgentEvent::ClockModel)) {
            if(auto model=agent::decodeClockModel(event->body)) {
                device_model=*model;device_model_rx=monotonicUs();have_device_model=true;recompose();
            }
        }
    }
    void timeResponse(const p::Scanner::Frame &f) {
        if(!ping || !ping->sent || f.len<3) {return;}
        p::wire::Reader reader(f.payload+1,2);if(reader.readU16Le()!=ping->sample.id) {return;}
        p::time_wire::Response reply;
        if(!p::time_wire::decodeResponse(f.payload,f.len,reply)) {finishPing(std::unexpected(Error(ErrorKind::Protocol,"invalid time response")),true);return;}
        auto sample=ping->sample;sample.esp_rx_us=reply.rx_us;sample.esp_tx_us=reply.tx_us;sample.host_rx_us=monotonicUs();
        estimator.add(sample);{std::lock_guard lock(mutex);clock=estimator.model(sample.host_rx_us);}
        finishPing(sample);
    }
    void response(const p::Scanner::Frame &f) {
        auto it=pending.find(f.payload[1]);if(it==pending.end()) {return;}auto r=it->second;
        if(!r->sent) {return;} // a late reply to the ID's previous request
        const bool is_core=r->kind!=msg::kDiagQuery;
        if(f.msg_type!=(is_core?msg::kCoreResponse:msg::kDiagQueryResponse)) {return;}
        const uint8_t expected=is_core ? core.load()->core : core.load()->diag;
        const bool truncated=f.len<(is_core?6U:4U);
        const bool wrong_version=f.payload[0]!=expected;
        if(truncated || wrong_version) {
            auto bad_header=error(r,ErrorKind::Protocol,is_core && !truncated
                ? detail::incompatibleCore(f.payload[0])
                : "incompatible protocol version or truncated response header");
            if(wrong_version) {bad_header.peer_version=f.payload[0];}
            // A device applies nothing of a core version it doesn't read.
            if(is_core && !truncated) {bad_header.outcome_unknown=false;}
            complete(r,std::unexpected(bad_header),true);return;
        }
        if(is_core?(f.payload[2]!=r->family || f.payload[3]!=r->op):f.payload[2]!=r->op) {return;}
        if(r->ambiguous) {
            complete(r,std::unexpected(error(r,ErrorKind::Protocol,
                "DISARM was sent, but its reply cannot be told from an earlier DISARM's; check the arm state and reconnect")),true);
            return;
        }
        complete(r,Bytes(f.payload,f.payload+f.len));
    }
    void publish(const p::Scanner::Frame &f) {
        Frame frame{f.msg_type,Bytes(f.payload,f.payload+f.len)};
        {std::lock_guard lock(mutex);frame.clock=clock;frame.generation=boot_generation;}
        const auto now=monotonicUs();frame.clock.age_us=now>=frame.clock.updated_us?now-frame.clock.updated_us:0;
        if(frame.clock.age_us>5000000) {frame.clock.offset_valid=false;frame.clock.drift_valid=false;}
        if(frame.type>=p::defs::kSubGroupChannelFirst && frame.type<p::defs::kSubGroupChannelFirst+p::defs::kSubGroupChannelCount) {
            const auto id=static_cast<uint8_t>(frame.type-p::defs::kSubGroupChannelFirst);
            if(auto it=buffers.find(id);it!=buffers.end()) {it->second->receive(frame);}
        }
        notify(std::move(frame));
    }
    void receive(const p::Scanner::Frame &f) {
        // Boot looks the same in every diag version, and an update changes the version.
        const bool readable=f.len && (options.update_mode?detail::knownDiag(f.payload[0]):f.payload[0]==p::diag_wire::kVersion);
        if(f.msg_type==msg::kDiagEvent && f.len==17 && readable && f.payload[3]==4) {rebooted();}
        if(f.msg_type==msg::kAgentResponse) {agentResponse(f);return;}
        if(f.msg_type==msg::kAgentEvent && agent_link) {agentClockModel(f);}
        if(f.msg_type==msg::kTimeResponse) {timeResponse(f);return;}
        if(f.msg_type==msg::kCoreResponse && detail::refusesCoreVersion(f.payload,f.len,core.load()->core)) {refusedVersion(f.payload[0]);return;}
        if((f.msg_type==msg::kCoreResponse || f.msg_type==msg::kDiagQueryResponse) && f.len>=2) {response(f);return;}
        if(p::isStream(f.msg_type) || p::isEvent(f.msg_type)) {publish(f);}
    }
    void read() {
        auto handler=[this](auto ec,size_t n) {
            if(ec) {if(!closed) {fail(ec.message());}return;}
            size_t offset=0;
            while(offset<n) {
                size_t space=0;auto *dst=scanner.writable(space);const auto count=std::min(space,n-offset);
                std::copy_n(input.data()+offset,count,dst);scanner.commit(count);offset+=count;
                p::Scanner::Frame f;while(scanner.next(f)) {receive(f);}
                if(!count) {fail("scanner made no progress");return;}
            }
            stale.expires_after(std::chrono::milliseconds(250));stale.async_wait([this](auto error_) {
                if(!error_) {scanner.dropStale();p::Scanner::Frame f;while(scanner.next(f)) {receive(f);}}
            });
            if(!closed) {read();}
        };
        if(use_tcp) {tcp.async_read_some(asio::buffer(input),handler);}else {serial.async_read_some(asio::buffer(input),handler);}
    }
    void write() {
        while(!writes.empty()) {
            auto &w=writes.front();
            if(abandoned(w)) {writes.pop_front();continue;}
            if(w.request) {w.request->sent=true;}
            if(w.agent_request) {w.agent_request->sent=true;}
            if(w.ping) {ping->sent=true;ping->sample.host_tx_us=monotonicUs();ping->sample.boot_generation=boot_generation;}
            auto bytes=w.bytes;
            auto handler=[this,bytes](auto ec,size_t) {
                if(closed) {return;}if(ec) {fail(ec.message());return;}
                if(writes.front().stream) {std::lock_guard lock(mutex);--pending_streams;}
                writes.pop_front();if(!writes.empty()) {write();}
            };
            if(use_tcp) {asio::async_write(tcp,asio::buffer(*bytes),handler);}else {asio::async_write(serial,asio::buffer(*bytes),handler);}return;
        }
    }
};

Session::Session(const std::string &endpoint,SessionOptions options) : m_impl(std::make_unique<Impl>(endpoint,std::move(options))) {}
Session::~Session() {
    close();m_impl->services.stop();
    auto box=m_impl->mailbox;std::vector<uint64_t> ids;
    {std::lock_guard lock(box->mutex);for(auto &[id,observer]:box->observers) {(void)observer;ids.push_back(id);}}
    for(auto id:ids) {unobserve(id);}m_impl->callbacks.stop();
}
void Session::close() {
    auto &d=*m_impl;
    std::vector<std::shared_ptr<detail::Cancellation>> jobs;
    {std::lock_guard closing(d.close_mutex);
     if(!d.thread.joinable()) {return;}
     d.closed=true;
     asio::post(d.io,[&d]{d.fail("session closed");if(d.work) {d.work->reset();}});
     {std::lock_guard lock(d.mutex);for(auto &weak:d.service_states) {if(auto s=weak.lock()) {jobs.push_back(s);}}} }
    for(auto &state:jobs) {
        std::function<void(Error)> terminate;
        {std::lock_guard lock(state->mutex);if(state->done) {continue;}state->cancelled=true;terminate=state->terminate;}
        Error e(ErrorKind::Connection,"session closed");
        {std::lock_guard lock(state->mutex);e.outcome_unknown=state->mutation;e.family=state->family;e.op=state->op;e.has_request_context=state->has_context;}
        if(terminate) {terminate(e);}
    }
    // Only one closer joins; the I/O thread never takes close_mutex.
    std::lock_guard closing(d.close_mutex);if(d.thread.joinable()) {d.thread.join();}
    d.cv.notify_all();
}
unsigned Session::baud() const {return m_impl->baud;}
const detail::CoreVersion &Session::coreVersion() const {return *m_impl->core;}
Reply Session::request(uint8_t family,uint8_t op,std::span<const uint8_t> body) {
    return requestInGeneration(family,op,body,0);
}
Reply Session::requestInGeneration(uint8_t family,uint8_t op,std::span<const uint8_t> body,uint64_t generation) {
    ClockModel clock;uint64_t reply_generation=0;
    auto data=m_impl->exchange(family==1 && op==3?msg::kDisarm:msg::kCoreCommand,family,op,body,&clock,&reply_generation,generation);
    return {data[4],data[5],Bytes(data.begin()+6,data.end()),clock,reply_generation};
}
RequestHandle Session::asyncRequest(uint8_t family,uint8_t op,Bytes body,Completion<Reply> completion,RequestLimits limits) {
    auto reservation=callbackSlot(family==1 && op==3);
    return m_impl->submitConverted(family==1 && op==3?msg::kDisarm:msg::kCoreCommand,family,op,std::move(body),std::move(reservation),
        std::move(completion),[this](std::expected<Bytes,Error> data) {
            std::expected<Reply,Error> result=data?std::expected<Reply,Error>(Reply{(*data)[4],(*data)[5],Bytes(data->begin()+6,data->end())}):std::unexpected(data.error());
            if(result) {std::lock_guard lock(m_impl->mutex);result->clock=aged(m_impl->clock);result->generation=m_impl->boot_generation;}
            return result;
        },limits);
}
Bytes Session::diagRequest(uint8_t op,std::span<const uint8_t> body) {
    auto data=m_impl->exchange(msg::kDiagQuery,0,op,body);
    if(data[3]) {throw DeviceError("diagnostic query rejected",data[3],0,0,op);}return Bytes(data.begin()+4,data.end());
}
RequestHandle Session::asyncDiagRequest(uint8_t op,Bytes body,Completion<Bytes> completion) {
    return m_impl->submitConverted(msg::kDiagQuery,0,op,std::move(body),callbackSlot(),std::move(completion),
        [op](std::expected<Bytes,Error> data) {
            if(data) {
                if((*data)[3]) {data=std::unexpected(DeviceError("diagnostic query rejected",(*data)[3],0,0,op));}
                else {data=Bytes(data->begin()+4,data->end());}
            }
            return data;
        });
}
TimeSample Session::timePing() {
    std::lock_guard calls(m_impl->sync_mutex);
    if(m_impl->onIoThread()) {throw Error(ErrorKind::Usage,"sync ping on I/O thread");}
    auto promise=std::make_shared<std::promise<std::expected<TimeSample,Error>>>();auto future=promise->get_future();
    const auto service_context=currentOperation();
    m_impl->releaseReply(service_context);
    {std::lock_guard closing(m_impl->close_mutex);
     if(m_impl->closed) {throw Error(ErrorKind::Connection,"session closed");}
     asio::post(m_impl->io,[d=m_impl.get(),promise,owner=service_context]{d->startPing([d,promise,owner](auto result){d->reserveReply(owner);promise->set_value(std::move(result));});});}
    auto result=future.get();if(!result) {throw result.error();}return *result;
}
RequestHandle Session::asyncTimePing(Completion<TimeSample> completion) {
    return async<TimeSample>([this]{return timePing();},std::move(completion));
}
std::vector<Reply> Session::otaWriteBatch(std::span<const Bytes> bodies) {
    auto &d=*m_impl;
    std::lock_guard calls(d.sync_mutex);
    if(bodies.empty() || bodies.size()>4) {throw Error(ErrorKind::Usage,"OTA window must be 1..4");}
    for(const auto &body:bodies) {
        p::wire::Reader r(body.data(),body.size());(void)r.readU32Le();const auto n=r.readU16Le();
        if(!r.ok() || !n || n>512 || n!=r.remaining() || body.size()+4>maxPayload()) {
            throw contextError(ErrorKind::Usage,"invalid OTA WRITE body",9,2,false);
        }
    }

    return requestBatch(9,2,bodies);
}
std::vector<Reply> Session::requestBatch(uint8_t family,uint8_t op,std::span<const Bytes> bodies) {
    auto &d=*m_impl;std::lock_guard calls(d.sync_mutex);
    if(bodies.empty() || bodies.size()>4 || !batchable(family,op)) {
        throw contextError(ErrorKind::Usage,"batch requires 1..4 read pages or OTA WRITE chunks",family,op,false);
    }
    for(const auto &body:bodies) {if(body.size()+4>maxPayload()) {throw contextError(ErrorKind::Usage,"batch page exceeds payload",family,op,false);}}
    const auto service_context=currentOperation();
    if(service_context && service_context->cancelled) {throw Error(ErrorKind::Cancelled,"operation cancelled");}
    d.releaseReply(service_context);
    std::vector<std::future<std::expected<Bytes,Error>>> futures;
    std::vector<std::shared_ptr<Impl::Pending>> requests;
    std::vector<RequestHandle> handles;
    auto remaining=std::make_shared<size_t>(bodies.size());
    const auto policy=requestPolicy(msg::kCoreCommand,family,op);
    for(const auto &body:bodies) {
        auto r=std::make_shared<Impl::Pending>(d.io);r->kind=msg::kCoreCommand;r->family=family;r->op=op;r->body=body;
        r->policy=policy;r->cancellation=std::make_shared<detail::Cancellation>();
        r->owner=service_context;r->batch_remaining=remaining;
        auto promise=std::make_shared<std::promise<std::expected<Bytes,Error>>>();futures.push_back(promise->get_future());
        r->finish=[promise](auto result){promise->set_value(std::move(result));};
        r->cancellation->interrupt=[&d,weak=std::weak_ptr<Impl::Pending>(r)] {
            std::lock_guard closing(d.close_mutex);if(d.closed) {return;}
            asio::post(d.io,[&d,weak] {if(auto request=weak.lock();request && !request->completed) {
                d.complete(request,std::unexpected(d.error(request,ErrorKind::Cancelled,"batch cancelled")),true);
            }});
        };
        handles.emplace_back(r->cancellation);requests.push_back(std::move(r));
    }
    {std::lock_guard closing(d.close_mutex);
     if(d.closed) {throw contextError(ErrorKind::Connection,"session closed",family,op,false);}
     {std::lock_guard lock(d.mutex);if(d.admitted+bodies.size()>d.options.request_capacity) {throw Error(ErrorKind::Usage,"batch request capacity exhausted");}d.admitted+=bodies.size();}
     asio::post(d.io,[&d,requests] {
        size_t available=0;for(size_t i=0;i<256;++i) {available+=!d.retiredSeq(static_cast<uint8_t>(i)) && !d.pending.contains(static_cast<uint8_t>(i));}
        if(available<requests.size() || d.writes.size()+requests.size()>d.options.request_capacity+8) {
            for(const auto &r:requests) {d.complete(r,std::unexpected(d.error(r,ErrorKind::Connection,"batch resources exhausted; reconnect")));}return;
        }
        for(const auto &r:requests) {d.begin(r);}
     });}
    bool cancel_after_binding=false;
    if(service_context) {
        std::lock_guard lock(service_context->mutex);service_context->interrupt=[handles]{for(const auto &h:handles) {h.cancel();}};
        service_context->family=family;service_context->op=op;service_context->has_context=true;
        if(policy.mutation) {service_context->mutation=true;}
        cancel_after_binding=service_context->cancelled;
    }
    if(cancel_after_binding) {for(const auto &h:handles) {h.cancel();}}
    std::vector<Reply> replies;std::optional<Error> first;
    for(auto &future:futures) {
        auto data=future.get();if(!data) {if(!first) {first=data.error();}continue;}
        replies.push_back({(*data)[4],(*data)[5],Bytes(data->begin()+6,data->end())});
    }
    if(service_context) {std::lock_guard lock(service_context->mutex);service_context->interrupt={};}
    if(first) {throw *first;}return replies;
}

bool Session::sendCommandGroup(uint8_t group,std::span<const uint8_t> payload) {
    auto &d=*m_impl;
    if(group>=p::defs::kCmdGroupChannelCount || payload.size()<4 || payload.size()>maxPayload() || payload.size()>260 || (payload.size()-4)%4) {
        throw Error(ErrorKind::Usage,"invalid command group payload");
    }
    d.requireCurrent();
    std::lock_guard closing(d.close_mutex);
    {std::lock_guard lock(d.mutex);if(d.closed) {throw Error(ErrorKind::Connection,d.failure);}if(d.pending_streams>=8) {return false;}++d.pending_streams;}
    auto bytes=std::make_shared<Bytes>(p::frameSize(payload.size()));p::encodeFrame(bytes->data(),bytes->size(),static_cast<uint8_t>(p::defs::kCmdGroupChannelFirst+group),payload.data(),payload.size());
    asio::post(d.io,[&d,bytes] {
        if(d.closed || d.writes.size()>=d.options.request_capacity+8) {std::lock_guard lock(d.mutex);--d.pending_streams;return;}
        d.writes.push_back({bytes,{},true,false});if(d.writes.size()==1) {d.write();}
    });return true;
}
bool Session::nextEvent(Frame &frame,std::chrono::milliseconds timeout) {
    auto &d=*m_impl;std::unique_lock lock(d.mutex);d.cv.wait_for(lock,timeout,[&]{return d.closed || !d.events.empty();});
    if(d.events.empty()) {return false;}frame=std::move(d.events.front());d.events.pop_front();return true;
}
Frame Session::waitForStatusFrame(std::chrono::milliseconds timeout) {
    auto &d=*m_impl;
    if(d.onIoThread()) {
        throw Error(ErrorKind::Usage,"cannot wait for status on the I/O thread");
    }
    std::unique_lock lock(d.mutex);
    const auto sequence=d.status_sequence;
    const auto generation=d.boot_generation;
    const bool received=d.cv.wait_for(lock,timeout,[&] {
        return d.closed || d.boot_generation!=generation || d.status_sequence!=sequence;
    });
    if(d.boot_generation!=generation) {
        Error error(ErrorKind::Protocol,"device rebooted while waiting for status");
        error.boot_changed=true;
        throw error;
    }
    if(d.closed) {throw Error(ErrorKind::Connection,d.failure);}
    if(!received) {throw Error(ErrorKind::Timeout,"no fresh status frame received");}
    return d.status_frame;
}
uint64_t Session::droppedEvents() const {std::lock_guard lock(m_impl->mutex);return m_impl->dropped;}
bool Session::nextAgentEvent(Frame &frame) {
    std::lock_guard lock(m_impl->mutex);
    if(m_impl->agent_events.empty()) {return false;}
    frame=std::move(m_impl->agent_events.front());m_impl->agent_events.pop_front();return true;
}
uint64_t Session::droppedAgentEvents() const {std::lock_guard lock(m_impl->mutex);return m_impl->agent_dropped;}
uint64_t Session::droppedNotifications() const {auto box=m_impl->mailbox;std::lock_guard lock(box->mutex);return box->dropped;}
std::shared_ptr<GroupBuffer> Session::subscribeBuffer(uint8_t group,uint8_t epoch,size_t width,size_t capacity,uint64_t configured_generation) {
    auto buffer=std::make_shared<GroupBuffer>(group,epoch,width,capacity);auto &d=*m_impl;
    const auto expected=configured_generation?configured_generation:generation();
    std::lock_guard closing(d.close_mutex);if(d.closed) {throw Error(ErrorKind::Connection,"session closed");}
    asio::post(d.io,[&d,group,buffer,expected] {
        if(d.closed || d.boot_generation!=expected) {buffer->invalidate();return;}
        if(auto it=d.buffers.find(group);it!=d.buffers.end()) {it->second->invalidate();}
        d.buffers[group]=buffer;
    });return buffer;
}
void Session::removeBuffer(uint8_t group) {
    auto &d=*m_impl;std::lock_guard closing(d.close_mutex);if(d.closed) {return;}
    asio::post(d.io,[&d,group] {if(auto it=d.buffers.find(group);it!=d.buffers.end()) {it->second->invalidate();d.buffers.erase(it);}});
}
std::shared_ptr<CommandGroup> Session::manageCommand(uint8_t group,uint8_t epoch,std::vector<ItemDescriptor> descriptors,
                                                   std::span<const uint32_t> hold,uint16_t watchdog_ms,uint64_t configured_generation,
                                                   bool keepalive) {
    m_impl->requireCurrent();
    auto command=std::shared_ptr<CommandGroup>(new CommandGroup(group,epoch,std::move(descriptors),hold,watchdog_ms,keepalive));
    const auto expected=configured_generation?configured_generation:generation();
    auto &d=*m_impl;std::lock_guard closing(d.close_mutex);if(d.closed) {throw Error(ErrorKind::Connection,"session closed");}
    asio::post(d.io,[&d,command,expected] {
        if(d.closed || d.boot_generation!=expected) {command->stop();return;}
        const bool start=d.commands.empty();
        if(auto it=d.commands.find(command->id());it!=d.commands.end()) {if(auto old=it->second.lock()) {old->stop();}}
        d.commands[command->id()]=command;if(start) {d.commandTick();}
    });return command;
}
void Session::stopCommand(uint8_t group) {
    auto &d=*m_impl;std::lock_guard closing(d.close_mutex);if(d.closed) {return;}
    asio::post(d.io,[&d,group] {if(auto it=d.commands.find(group);it!=d.commands.end()) {if(auto command=it->second.lock()) {command->stop();}d.commands.erase(it);}});
}
void Session::setMaxPayload(uint16_t cap) {
    if(cap<6 || cap>p::kMaxPayload) {throw Error(ErrorKind::Protocol,"invalid device payload cap");}
    std::lock_guard lock(m_impl->mutex);m_impl->max_payload=cap;
}
uint16_t Session::maxPayload() const {return m_impl->maxPayload();}
std::optional<agent::HelloAccepted> Session::agentHello() const {return m_impl->hello;}
agent::Response Session::agentRequest(uint8_t op,std::span<const uint8_t> body,std::chrono::milliseconds timeout) {
    auto &d=*m_impl;
    if(!d.hello) {throw Error(ErrorKind::Usage,"not an agent connection");}
    if(op==static_cast<uint8_t>(p::defs::AgentOp::Hello) || op==static_cast<uint8_t>(p::defs::AgentOp::TimePing)) {
        throw Error(ErrorKind::Usage,"the Session sends Hello and TimePing itself");
    }
    if(d.onIoThread()) {throw Error(ErrorKind::Usage,"sync agent request on I/O thread");}
    if(timeout.count()<0 || timeout>std::chrono::seconds(60)) {throw Error(ErrorKind::Usage,"invalid agent request timeout");}
    if(body.size()+3>p::kMaxPayload) {throw Error(ErrorKind::Usage,"agent command too large");}
    auto request=std::make_shared<Impl::AgentPending>(d.io);request->op=op;request->timeout=timeout;
    auto future=request->promise.get_future();
    {
        std::lock_guard closing(d.close_mutex);
        {std::lock_guard lock(d.mutex);if(d.closed) {throw Error(ErrorKind::Connection,d.failure);}}
        asio::post(d.io,[&d,request,body=Bytes(body.begin(),body.end())]() mutable {d.startAgentRequest(request,std::move(body));});
    }
    return future.get();
}
std::string resolveTcpEndpoint(const std::string &endpoint) {
    const auto colon=endpoint.rfind(':');
    if(!endpoint.starts_with("tcp://") || colon==std::string::npos || colon<=6) {throw Error(ErrorKind::Usage,"expected tcp://host:port");}
    std::string host=endpoint.substr(6,colon-6);const auto port=endpoint.substr(colon+1);
    if(host.size()>=2 && host.front()=='[' && host.back()==']') {host=host.substr(1,host.size()-2);}
    size_t used=0;unsigned long number=0;
    try {number=std::stoul(port,&used);} catch(...) {throw Error(ErrorKind::Usage,"invalid TCP port");}
    if(host.empty() || used!=port.size() || !number || number>65535) {throw Error(ErrorKind::Usage,"invalid TCP endpoint");}
    asio::error_code ec;
    if(const auto numeric=asio::ip::make_address(host,ec);!ec) {
        return "tcp://"+numeric.to_string()+":"+port;
    }
    asio::io_context io;asio::ip::tcp::resolver resolver(io);
    const auto results=resolver.resolve(host,port,ec);
    if(ec || results.empty()) {
        Error e(ErrorKind::Connection,"cannot resolve "+host+(ec?": "+ec.message():std::string()));
        throw e;
    }
    std::optional<asio::ip::address> chosen;
    for(const auto &r:results) {
        const auto address=r.endpoint().address();
        if(address.is_v4()) {chosen=address;break;}
        if(!chosen) {chosen=address;}
    }
    // The Session's parser takes an IPv6 address without brackets (it splits at the last ':').
    return "tcp://"+chosen->to_string()+":"+port;
}
std::vector<agent::DeviceRecord> listAgentDevices(const std::string &endpoint,const std::string &token,
                                                  std::chrono::milliseconds timeout,const std::string &client_name,uint8_t kind) {
    if(timeout.count()<=0 || timeout>std::chrono::seconds(60)) {throw Error(ErrorKind::Usage,"invalid timeout");}
    asio::io_context io;asio::ip::tcp::socket tcp(io);p::Scanner scanner{p::kMaxPayload};asio::error_code ec;
    connectTcp(io,tcp,parseTcpEndpoint(endpoint),timeout,ec);
    if(ec) {throw openError(ec);}
    performHello(io,tcp,scanner,AgentHello{token,{},client_name,kind},timeout);
    const auto op=static_cast<uint8_t>(p::defs::AgentOp::ListDevices);
    const auto response=agentExchange(io,tcp,scanner,agent::Command{2,op,{}},timeout);
    if(response.version!=agent::kVersion) {Error e(ErrorKind::Protocol,"incompatible agent protocol version");e.peer_version=response.version;throw e;}
    if(response.result!=static_cast<uint8_t>(p::defs::Result::Ok)) {throw DeviceError("agent refused the device list",response.result,response.detail,0,op);}
    auto devices=agent::decodeDeviceList(response.body);
    if(!devices) {throw devices.error();}
    asio::error_code ignored;(void)tcp.shutdown(asio::ip::tcp::socket::shutdown_both,ignored);(void)tcp.close(ignored);
    return std::move(*devices);
}
namespace {
agent::Response agentOk(Session &session,p::defs::AgentOp op,const char *what,
                        std::chrono::milliseconds timeout=std::chrono::milliseconds(0)) {
    auto response=session.agentRequest(static_cast<uint8_t>(op),{},timeout);
    if(response.result!=static_cast<uint8_t>(p::defs::Result::Ok)) {
        throw DeviceError(std::string("agent refused ")+what,response.result,response.detail,0,static_cast<uint8_t>(op));
    }
    return response;
}
} // namespace
void agentLeaseTake(Session &session) {(void)agentOk(session,p::defs::AgentOp::LeaseTake,"the lease",kAgentLeaseTakeTimeout);}
void agentLeaseRelease(Session &session) {(void)agentOk(session,p::defs::AgentOp::LeaseRelease,"the lease release");}
std::vector<agent::ClientRecord> agentClients(Session &session) {
    auto response=agentOk(session,p::defs::AgentOp::ClientList,"the client list");
    auto clients=agent::decodeClientList(response.body);
    if(!clients) {throw clients.error();}
    return std::move(*clients);
}
uint64_t Session::generation() const {std::lock_guard lock(m_impl->mutex);return m_impl->boot_generation;}
ClockModel Session::clockModel() const {
    std::lock_guard lock(m_impl->mutex);return aged(m_impl->clock);
}
uint64_t Session::observe(EventHandler handler) {
    auto observer=std::make_shared<Impl::Observer>();observer->handler=std::move(handler);
    auto box=m_impl->mailbox;std::lock_guard lock(box->mutex);const auto id=++box->sequence;box->observers.emplace(id,std::move(observer));return id;
}
void Session::unobserve(uint64_t id) {
    std::shared_ptr<Impl::Observer> observer;
    auto box=m_impl->mailbox;
    {std::lock_guard lock(box->mutex);auto it=box->observers.find(id);if(it==box->observers.end()) {return;}observer=it->second;box->observers.erase(it);}
    std::lock_guard lock(observer->mutex);observer->active=false;
}
void Session::dispatchCompletion(const std::shared_ptr<detail::Cancellation> &state,Task task) {m_impl->deliver(std::move(task),state);}
void Session::enqueueService(const std::shared_ptr<detail::Cancellation> &state,Task task) {
    auto &d=*m_impl;
    state->reservation=callbackSlot();
    {std::lock_guard lock(d.mutex);
     if(*d.service_count>=d.options.request_capacity) {throw Error(ErrorKind::Usage,"service capacity exhausted");}
     ++*d.service_count;
     std::erase_if(d.service_states,[](const auto &weak){auto s=weak.lock();if(!s) {return true;}std::lock_guard guard(s->mutex);return s->done;});d.service_states.push_back(state);}
    if(d.closed) {
        std::function<void(Error)> terminate;
        {std::lock_guard lock(state->mutex);state->cancelled=true;terminate=state->terminate;}
        if(terminate) {terminate(Error(ErrorKind::Connection,"session closed"));}
    }
    // A task can hold the last reference to the Session. The tasks queued behind
    // it, cancelled by close(), then run after the Session is gone.
    d.services.post([count=d.service_count,state,task=std::move(task)]() mutable {
        {const OperationScope scope(state);task();}
        --*count;
    });
}
std::shared_ptr<void> Session::callbackSlot(bool disarm) {
    auto count=m_impl->callback_count;const auto previous=count->fetch_add(1);
    if(previous>=m_impl->options.request_capacity+(disarm?1U:0U)) {--*count;throw Error(ErrorKind::Usage,"completion capacity exhausted; run the dispatcher");}
    return std::shared_ptr<void>(count.get(),[count](void *){--*count;});
}
} // namespace drivelink
