#pragma once
#include "drivelink/protocol/system_diagnostics.hpp"
#include "drivelink/session.hpp"
#include "drivelink/types.hpp"
#include <functional>

namespace drivelink {
namespace detail { struct ConfigClientAccess; }
// GET_TASK_STATS: fixed and loop tasks' free stack, then the task heap
// (multi_controller/D-123; all zero where the device does not report it).
struct TaskStatsReport {
    std::vector<protocol::TaskStats> tasks;
    protocol::HeapStats heap;
};
// Synchronous typed services, without a cached device model. Descriptors come
// from the connected device. The caller owns the Session and serializes Client.
class Client
{
  public:
    explicit Client(Session &session) : m_session(session) {}
    // Own all arguments in operation. A fresh Client on the session's serial
    // service executor shares the same typed services and parsers as sync calls.
    template<class F>
    RequestHandle async(F operation, Completion<std::invoke_result_t<F, Client &>> completion)
    {
        using T=std::invoke_result_t<F,Client &>;
        return m_session.async<T>([session=&m_session, operation=std::move(operation)]() mutable -> T {
            Client client(*session);return operation(client);
        }, std::move(completion));
    }
    Session &session() const { return m_session; }
    SystemResult setName(std::string_view name);
    DeviceInfo info(); // validates the core protocol version, learns payload cap
    TaskStatsReport taskStats();
    protocol::CrashRecord crashRecord();
    // Wait for a status frame received after this call starts, on the current
    // boot. Independent of the event queue and application dispatcher.
    StatusFrame waitForFreshStatus(std::chrono::milliseconds timeout);
    // Read the live status rate and allow time for frame scheduling delays.
    StatusFrame waitForFreshStatusAtDeviceRate();
    std::vector<TypeDescriptor> types();
    std::vector<ItemDescriptor> items(uint8_t type);
    std::vector<EnumEntry> enums(uint8_t type, uint16_t item);
    std::vector<CodeDescriptor> codes();
    std::vector<Instance> instances(bool pending = false);
    AddedInstance add(uint8_t type, const std::string &label, uint8_t loop = 255);
    LayoutResult remove(uint8_t type, uint8_t instance);
    LayoutResult label(uint8_t type, uint8_t instance, const std::string &label);
    OperationResult discard();
    SystemResult system(uint8_t op);
    SystemResult arm() { return system(2); }
    // ARM, sent once more when the device refuses it with Busy/DisarmRaced: it
    // had no effect, and the monitor's 10 ms sweep of a disarmed device causes it
    // too. A real DISARM gives the same answer, so `still_wanted` is asked right
    // before the repeat; false (the caller disarmed or closed) keeps the refusal.
    SystemResult armRepeatingRace(const std::function<bool()> &still_wanted = {});
    SystemResult disarm() { return system(3); }
    // Bypasses the serial service executor and reserves emergency admission.
    RequestHandle disarmAsync(Completion<SystemResult> completion);
    SystemResult acknowledgeFault() { return system(4); }
    OperationResult benchStall(uint8_t loop, uint16_t duration_ms);
    ParamResult get(std::span<const Ref> refs, bool pending = false);
    ParamResult set(std::span<const Ref> refs, std::span<const uint32_t> values);
    ActionResult action(Ref ref, std::array<uint32_t, 4> args = {}, std::span<const uint8_t> blob = {});
    DiagInfo diagInfo();
    std::vector<DiagEntry> diagEntries();
    OperationResult diagClear(uint8_t what = 3);
    Event event(const Frame &frame) const;
    static Event decodeEvent(const Frame &frame);
    ItemDescriptor item(Ref ref);
    GroupList groups();
    GroupMutation subConfigure(uint8_t group, uint8_t loop, uint16_t divider, std::span<const Ref> refs);
    GroupMutation cmdConfigure(uint8_t group, uint8_t loop, std::span<const Ref> refs);
    GroupMutation subEnable(uint8_t group, bool enabled);
    GroupMutation groupClear(uint8_t group, bool command);
    bool command(uint8_t group, uint8_t epoch, uint16_t counter, std::span<const uint32_t> values = {});
    // keepalive=false: no prefix-only keepalives, so only write()/writeBits()
    // feed the device watchdog (for a consumer whose own loop must be alive).
    std::shared_ptr<CommandGroup> managedCommand(uint8_t group,uint8_t loop,std::span<const Ref> refs,
                                                std::span<const uint32_t> hold,bool keepalive=true);
    OperationResult captureConfig(uint8_t loop, uint16_t divider, uint32_t samples, uint32_t pre_trigger,
                       const CaptureTrigger &trigger, std::span<const Ref> refs);
    OperationResult captureArm();
    OperationResult captureTrigger();
    OperationResult captureAbort();
    CaptureStatus captureStatus();
    // One READ page: `width` is the configured ref count.
    CapturePage captureRead(uint32_t first, uint16_t count, size_t width);
    // STATUS of a Done capture plus every sample (rows of slot bits),
    // paged within the device payload (call info() first to learn it).
    CaptureData captureData();
    // Read the optional descriptor-discovered test generator readiness action.
    bool testgenParamsReady(Ref action_ref);
    TestgenStarted testgenStart(const TestgenConfig &config);
    OperationResult testgenStop(uint8_t loop);
    TestgenStatus testgenStatus(uint8_t loop);
    OtaStatus otaStatus();
    uint32_t otaBegin(uint32_t size,const protocol::Sha256Digest &digest);
    uint32_t otaWrite(uint32_t offset,std::span<const uint8_t> bytes);
    OperationResult otaFinish();
    OperationResult otaAbort();
    OperationResult otaConfirm();
    // Upload/FINISH only. The reboot, reconnect and confirmation follow in
    // drivelink/ota.hpp. Progress returns false to cancel; cancellation or an
    // error sends ABORT only when STATUS shows this upload; another client's
    // is left alone, and an unreadable STATUS leaves the staging as it is.
    OtaStatus otaUpload(std::span<const uint8_t> image,uint8_t window=4,
                   const std::function<bool(const OtaProgress &)> &progress={});
    // An aux controller's firmware; auxUpdate() in drivelink/aux_update.hpp
    // runs the whole update. WRITE returns where the device is, also when it
    // took nothing (another offset, or no room).
    AuxUpdateStatus auxUpdateStatus();
    // BEGIN, or RECOVER for the aux's bootloader.
    OperationResult auxUpdateBegin(const protocol::aux_update::Begin &begin,
                                   protocol::defs::AuxUpdateKind kind = protocol::defs::AuxUpdateKind::Update);
    protocol::aux_update::WriteAck auxUpdateWrite(uint32_t offset, std::span<const uint8_t> bytes);
    OperationResult auxUpdateFinish();
    OperationResult auxUpdateAbort();

  private:
    class OtaUpload; // the steps of otaUpload()
    friend struct detail::ConfigClientAccess;
    /// An aux update request that changes something; a WRITE's ack.
    std::optional<protocol::aux_update::WriteAck> auxUpdateMutate(uint8_t op, std::span<const uint8_t> body = {});
    static void contextualize(Error &error, uint8_t family, uint8_t op, bool mutation);
    Reply accepted(uint8_t family, uint8_t op, std::span<const uint8_t> body = {});
    template<class T> std::vector<T> pages(uint8_t family, uint8_t op, const Bytes &prefix = {});
    GroupMutation groupMutation(uint8_t op, const Bytes &body);
    OperationResult captureOp(uint8_t op);
    Session &m_session;
    uint64_t m_generation = 0; // Optional I/O-side boot fence for config apply.
};
// Descriptor types use the existing ValueType wire encoding. These functions
// reject truncation, trailing junk, overflow, invalid bool/enum, NaN and Inf.
Bytes parseHex(const std::string &text);
// Filesystem path encoded as UTF-8 (including on Windows).
Bytes readOtaImage(const std::string &path);
std::string hex(std::span<const uint8_t> bytes);
Ref parseRef(const std::string &text);
uint8_t parseCaptureTrigger(const std::string &text); // manual, value_change, threshold, ...
uint8_t parseTestgenWaveform(const std::string &text);
bool isTestgenReadinessAction(const ItemDescriptor &item);
inline constexpr auto kTestgenParamsWait = std::chrono::milliseconds(5000);
inline constexpr auto kTestgenParamsPoll = std::chrono::milliseconds(20);
uint32_t parseUnsigned(const std::string &text, uint32_t max = UINT32_MAX);
Bytes commandPayload(uint8_t epoch, uint16_t counter, std::span<const uint32_t> values);
// Returns nullopt for a stale epoch/channel. Descriptor order matches group refs.
std::optional<SubscriptionSample> decodeSubscription(const Frame &frame, const Group &group, std::span<const ItemDescriptor> descriptors);
} // namespace drivelink
