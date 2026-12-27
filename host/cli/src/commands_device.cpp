// The device itself: its identity, system operations, diagnostics, time and events.
#include "commands.hpp"
#include "interrupt.hpp"
#include "drivelink/hwcaps/gen/registry.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/defs.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <algorithm>
#include <iostream>
#include <thread>
namespace cli
{
namespace
{
using protocol::defs::SystemOp;

Json info(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.info());
}
Json name(const Invocation &in)
{
    if (in.args.size() > 2) { usage("name takes zero or one argument"); }
    if (in.args.size() == 2) { (void)in.client.setName(in.args[1]); }
    return Json{{"name", in.client.info().name}};
}
Json taskStats(const Invocation &in)
{
    in.count(0);
    Json rows = Json::array();
    for (const auto &row : in.client.taskStats().tasks) {
        const auto name = row.kind==protocol::TaskKind::Loop ? "core_loop_"+std::to_string(row.loop)
            : std::string(protocol::taskKindName(row.kind));
        const auto &p=row.placement;
        rows.push_back({{"name",name},{"free_bytes",row.free_stack},{"requested",p.requested},
                        {"initial",p.initial},{"initial_cpu",p.initial_cpu},{"effective",p.effective},{"cpu",p.cpu}});
    }
    return rows;
}
Json heapStats(const Invocation &in)
{
    in.count(0);
    const auto heap=in.client.taskStats().heap;
    return Json{{"free_bytes",heap.free},{"min_free_bytes",heap.min_free},{"largest_free_bytes",heap.largest_free}};
}
Json crashRecord(const Invocation &in)
{
    in.count(0);
    const auto record=in.client.crashRecord();
    Json out={{"reset_reason",record.reset_reason},{"kind",static_cast<uint8_t>(record.kind)}};
    if (record.kind!=protocol::CrashKind::Reset) {
        out.update(Json{{"cpu",record.cpu},{"pc",record.pc},{"cause",record.cause},{"address",record.address},
                        {"task",record.task.data()},{"elf_sha256",hex(record.elf_sha256)}});
    }
    return out;
}

// --- System operations ----------------------------------------------------------

template <SystemOp Op> Json system(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.system(static_cast<uint8_t>(Op)));
}
Json benchStall(const Invocation &in)
{
    in.count(2);
    return toJson(in.client.benchStall(static_cast<uint8_t>(in.id(1,254)),static_cast<uint16_t>(in.id(2,10000))));
}
const char *linkConfirmationName(LinkConfirmation c)
{
    switch (c)
    {
    case LinkConfirmation::Confirmed: return "confirmed";
    case LinkConfirmation::Unconfirmed: return "unconfirmed";
    case LinkConfirmation::NoTrial: return "no_trial";
    case LinkConfirmation::Reverted: return "reverted";
    case LinkConfirmation::WrongDevice: return "wrong_device";
    }
    return "unknown";
}
Json linkConfirm(const Invocation &in)
{
    in.count(0);
    const auto info = in.client.info();
    const auto confirmation = confirmLinkTrial(in.client, info.device_id);
    Json out{{"confirmed", confirmation == LinkConfirmation::Confirmed},
             {"outcome", linkConfirmationName(confirmation)},
             {"baud", in.session.baud()}};
    try
    {
        const auto state = linkState(in.client);
        out["link_trial_ms"] = state.info.link_trial_ms;
        out["running"] = {{"baud", state.running.baud},
                          {"tx_pin", state.running.tx_pin},
                          {"rx_pin", state.running.rx_pin},
                          {"transport", hwcaps::nameOf(state.running.transport)}};
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): without a link state (an older device, no answer) the rest is still shown
    catch (const Error &)
    {
    }
    return out;
}
// How to confirm the link trial that a reboot starts. Adds it to `out`; readable
// mode prints all of it here and leaves nothing for the caller.
Json linkTrial(const Invocation &in, const LinkExpectation &expected, Json out)
{
    const auto &trial = expected.trial;
    const bool rewired = !trial.sameWiring(expected.confirmed);
    // A change of transport is confirmed by a host on the new one (multi_controller/D-169).
    const bool new_transport = trial.transport != expected.confirmed.transport;
    const unsigned seconds = rewired ? 120 : 30;
    std::string confirm_cmd = "drivelink-cli --endpoint " +
                              (new_transport ? std::string(trial.uart() ? "serial://<UART port>" : "serial://<USB port>")
                                             : in.endpoint);
    if (!in.device.empty() && !new_transport) { confirm_cmd += " --device " + in.device + " --lease"; }
    confirm_cmd += " link-confirm";
    out["link_trial_pending"] = true;
    out["link_trial_s"] = seconds;
    out["trial_transport"] = hwcaps::nameOf(trial.transport);
    out["trial_baud"] = trial.baud;
    out["trial_tx_pin"] = trial.tx_pin;
    out["trial_rx_pin"] = trial.rx_pin;
    out["confirm_command"] = confirm_cmd;
    if (in.json) { return out; }
    readable(out);
    if (trial.uart())
    {
        std::cout << "Link trial pending (UART, " << trial.baud << " baud, TX " << unsigned(trial.tx_pin)
                  << ", RX " << unsigned(trial.rx_pin) << ")";
    }
    else
    {
        std::cout << "Link trial pending (USB CDC)";
    }
    std::cout << "; reverts after " << seconds << " s unless confirmed"
              << (new_transport ? " from a host on the new transport"
                  : rewired     ? " (move UART wires to the new pins first)"
                                : "")
              << ".\n"
              << "Confirm with: " << confirm_cmd << '\n';
    return nullptr;
}
Json reboot(const Invocation &in)
{
    in.count(0);
    std::optional<LinkExpectation> expected;
    try
    {
        const auto state = linkState(in.client);
        if (state.changed()) { expected = expectLinkTrial(state); }
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): without a link state (an older device, no answer) the reboot goes ahead and no trial is shown
    catch (const Error &)
    {
    }
    auto out = toJson(in.client.system(static_cast<uint8_t>(SystemOp::Reboot)));
    return expected ? linkTrial(in, *expected, std::move(out)) : out;
}

// --- Diagnostics ----------------------------------------------------------------

Json diagInfo(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.diagInfo());
}
Json diagEntries(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.diagEntries());
}
Json diagClear(const Invocation &in)
{
    in.count(0);
    return toJson(in.client.diagClear());
}

// --- Time -----------------------------------------------------------------------

Json modelJson(const ClockModel &m)
{
    return {{"offset_valid",m.offset_valid},{"drift_valid",m.drift_valid},
        {"device_reference_us",m.device_reference_us},{"host_reference_us",m.host_reference_us},
        {"slope",m.slope},{"drift_ppm",m.drift_ppm},{"samples",m.samples},
        {"span_us",m.span_us},{"updated_us",m.updated_us},{"age_us",m.age_us},{"residual_us",m.residual_us},
        {"min_rtt_us",m.min_rtt_us},{"max_rtt_us",m.max_rtt_us}};
}
// One ping, taken into `estimator`.
Json timeSample(const Invocation &in, ClockEstimator &estimator)
{
    auto &session=in.session;
    const auto s=session.timePing();
    double rtt=0,device=0,host=0;const auto valid=ClockEstimator::measure(s,rtt,device,host);
    const auto before=estimator.model(s.host_rx_us);
    const auto prediction=before.drift_valid?before.map(s.esp_rx_us):0.0;
    const bool accepted=estimator.add(s);
    const auto m=estimator.model(s.host_rx_us);
    // Through an agent the sample measures the agent's clock (esp_* are agent
    // times): report whether the composed device clock is valid, map nothing.
    const bool via_agent=session.agentHello().has_value();
    auto mapped=mapTime(session.clockModel(),s.esp_rx_us,s.boot_generation);
    if(session.generation()!=s.boot_generation) {mapped.valid=false;}
    Json sample={{"id",s.id},{"host_tx_us",s.host_tx_us},{"esp_rx_us",s.esp_rx_us},
        {"esp_tx_us",s.esp_tx_us},{"host_rx_us",s.host_rx_us},{"boot_generation",s.boot_generation},
        {"accepted",accepted},{"rtt_us",valid?Json(rtt):Json(nullptr)},
        {"prior_prediction_us",before.drift_valid?Json(prediction):Json(nullptr)}, {"prior_slope",before.slope},
        {"model",modelJson(m)}};
    if(in.json) {
        sample["mapping_valid"]=mapped.valid;sample["mapping_generation"]=mapped.generation;
        sample["mapped_host_us"]=mapped.valid && !via_agent?Json(mapped.host_us):Json(nullptr);
        sample["mapped_uncertainty_us"]=mapped.valid && !via_agent?Json(mapped.uncertainty_us):Json(nullptr);
    }
    return sample;
}
// Pings for `duration` seconds, or once without one.
Json timeSamples(const Invocation &in, uint32_t duration)
{
    ClockEstimator estimator;Json samples=Json::array();unsigned timeouts=0;
    InterruptScope interrupt_scope;
    const auto start=std::chrono::steady_clock::now();auto next=start;
    do {
        try {
            samples.push_back(timeSample(in,estimator));
        } catch(const Error &e) { if(e.kind!=ErrorKind::Timeout || !duration) { throw; } ++timeouts; }
        if(!duration || interrupted) { break; }
        const auto elapsed=std::chrono::steady_clock::now()-start;
        next=std::max(next,std::chrono::steady_clock::now())+
            (elapsed<std::chrono::seconds(5)?std::chrono::milliseconds(100):std::chrono::milliseconds(1000));
        const auto end=start+std::chrono::seconds(duration);
        if(next>=end) { break; }
        std::this_thread::sleep_until(next);
    } while(!interrupted);
    return {{"samples",samples},{"timeouts",timeouts},{"dropped_events",in.session.droppedEvents()}};
}
constexpr const char *kTimeUsage = "time-ping | time-sync [DURATION_S]";
Json timePing(const Invocation &in)
{
    if(in.args.size()>1) { usage(kTimeUsage); }
    return timeSamples(in,0);
}
Json timeSync(const Invocation &in)
{
    if(in.args.size()>2) { usage(kTimeUsage); }
    const auto duration=in.args.size()==2?in.id(1,3600):180U;
    if(!duration) { usage("duration must be positive"); }
    return timeSamples(in,duration);
}

// --- Events ---------------------------------------------------------------------

// Prints the next COUNT events, or with `status_only` STATUS frames.
Json watch(const Invocation &in, bool status_only)
{
    if (in.args.size() > 2)
    {
        usage("status/events [COUNT]");
    }
    const auto n = in.args.size() == 2 ? in.id(1, 1000000) : 1;
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for (uint32_t i = 0; i < n;)
    {
        const Frame frame = nextFrame(in.session, deadline, "no stream/event received");
        if (status_only && frame.type != protocol::defs::msg::kStatusStream)
        {
            continue;
        }
        emit(toJson(in.client.event(frame)), in.json);
        ++i;
        deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    }
    return nullptr;
}
Json status(const Invocation &in) { return watch(in, true); }
Json events(const Invocation &in) { return watch(in, false); }

constexpr Command kCommands[] = {
    {"info", info},
    {"name", name},
    {"task-stats", taskStats},
    {"heap-stats", heapStats},
    {"crash-record", crashRecord},
    {"arm", system<SystemOp::Arm>},
    {"disarm", system<SystemOp::Disarm>},
    {"ack-fault", system<SystemOp::AckFault>},
    {"save", system<SystemOp::Save>},
    {"revert", system<SystemOp::Revert>},
    {"factory-reset", system<SystemOp::FactoryReset>},
    {"exit-safe-mode", system<SystemOp::ExitSafeMode>},
    {"bench-crash", system<SystemOp::BenchCrash>},
    {"reboot-to-loader", system<SystemOp::RebootToLoader>},
    {"reboot", reboot},
    {"link-confirm", linkConfirm},
    {"bench-stall", benchStall},
    {"diag-info", diagInfo},
    {"diag-entries", diagEntries},
    {"diag-clear", diagClear},
    {"time-ping", timePing},
    {"time-sync", timeSync},
    {"status", status},
    {"events", events},
};
} // namespace
std::span<const Command> deviceCommands() { return kCommands; }
} // namespace cli
