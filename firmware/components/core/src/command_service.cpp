#include "core/command_service.hpp"
#include "command_helpers.hpp"
#include <algorithm>

namespace core {
size_t fastDisarm(Core &core, std::span<const uint8_t> request, std::span<uint8_t> response) {
    namespace cw = drivelink::protocol::core_wire;
    cw::Header h;
    drivelink::protocol::wire::Reader r(request.data(), request.size());
    const bool valid = cw::decodeHeader(r, h) && r.done() &&
        h.family == static_cast<uint8_t>(defs::Family::System) && h.op == static_cast<uint8_t>(defs::SystemOp::Disarm);
    if (response.size() < cw::kResponseHeader) { return 0; }
    if (valid) { core.disarm(); }
    drivelink::protocol::wire::Writer w(response.data(), response.size());
    cw::response(w, h, valid ? Result::Ok : Result::InvalidArgument, valid ? Detail::None : Detail::BadValue);
    return w.size();
}
static uint8_t captureFlags(const CaptureInfo &info, const CaptureSnapshot &snap)
{
    return static_cast<uint8_t>((info.configured ? 1 : 0) | (snap.irregular ? 2 : 0));
}
size_t captureDoneEvent(Core &core, std::span<uint8_t> payload)
{
    CaptureSnapshot snap;
    if (payload.size() < kCaptureDoneEventBytes || !core.capture().takeDone(snap)) { return 0; }
    wire::Writer w(payload.data(), payload.size());
    w.appendU8(cw::kVersion); w.appendU8(static_cast<uint8_t>(defs::CoreEvent::CaptureDone));
    w.appendU32Le(snap.recorded); w.appendU32Le(snap.trigger_index);
    w.appendU8(captureFlags(core.capture().info(), snap));
    return w.size();
}
size_t testgenDoneEvent(Core &core, std::span<uint8_t> payload)
{
    uint8_t loop = 0; TestgenSnapshot snap;
    if (payload.size() < 8 || !core.testgen().takeDone(loop, snap)) { return 0; }
    wire::Writer w(payload.data(), payload.size());
    w.appendU8(cw::kVersion); w.appendU8(static_cast<uint8_t>(defs::CoreEvent::TestgenDone));
    w.appendU8(loop); w.appendU32Le(snap.run); w.appendU8(static_cast<uint8_t>(snap.reason));
    return w.size();
}
Status CommandService::ota(cw::Header h,wire::Reader &r,wire::Writer &w)
{
    auto &ota=m_core.ota();
    switch (static_cast<defs::OtaOp>(h.op)) {
    case defs::OtaOp::Begin: {
        const auto size=r.readU32Le();drivelink::protocol::Sha256Digest digest{};
        for (auto &b:digest) { b=r.readU8(); }
        if (!r.done()) { return bad(); }
        if (w.remaining()<4) { return bad(Detail::BufferTooSmall); }
        const auto st=ota.begin(size,digest);if (st.ok()) { w.appendU32Le(ota.offset()); }return st;
    }
    case defs::OtaOp::Write: {
        const auto offset=r.readU32Le();const auto n=r.readU16Le();
        if (!r.ok() || !n || n>drivelink::protocol::kOtaChunkBytes || r.remaining()!=n) { return bad(); }
        if (w.remaining()<4) { return bad(Detail::BufferTooSmall); }
        // Reader's view is valid for this config call only.
        for (size_t i=0;i<n;++i) { m_ota_chunk[i]=r.readU8(); }
        const auto st=ota.write(offset,{m_ota_chunk.data(),n});
        if (st.ok() || st.detail==Detail::OtaOffset) { w.appendU32Le(ota.offset()); }return st;
    }
    case defs::OtaOp::Finish:if (!r.done()) { return bad(); }return ota.finish();
    case defs::OtaOp::Abort:if (!r.done()) { return bad(); }return ota.abort();
    case defs::OtaOp::Confirm:if (!r.done()) { return bad(); }return ota.confirm();
    case defs::OtaOp::Status: {
        if (!r.done()) { return bad(); }
        if (w.remaining()<89) { return bad(Detail::BufferTooSmall); }
        // STATUS is still readable on an error; its state/error explain it.
        (void)ota.refresh();const auto &boot=ota.bootInfo();
        w.appendU8(static_cast<uint8_t>(ota.state()));w.appendU8(boot.running);w.appendU8(boot.selected);w.appendU8(boot.pending);
        w.appendU32Le(ota.size());w.appendU32Le(ota.offset());w.appendU32Le(boot.capacity);
        w.appendU16Le(std::min<uint16_t>(drivelink::protocol::kOtaChunkBytes,static_cast<uint16_t>(m_info.max_payload-10U)));
        w.appendU8(std::clamp<uint8_t>(m_info.ota_window,1,drivelink::protocol::kOtaWindow));
        w.appendU8(static_cast<uint8_t>(core_os::otaErrorCategory(ota.lastError())));
        w.appendU32Le(static_cast<uint32_t>(ota.lastError()));w.appendU8(static_cast<uint8_t>(ota.stage()));
        for (auto b:ota.digest()) { w.appendU8(b); }for (auto b:boot.elf) { w.appendU8(b); }return {};
    }
    default:return bad(Detail::Unsupported);
    }
}
Status CommandService::auxUpdate(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    namespace au = drivelink::protocol::aux_update;
    auto &update = m_core.auxUpdate();
    const bool recover = h.op == static_cast<uint8_t>(defs::AuxUpdateOp::Recover);
    if (recover || h.op == static_cast<uint8_t>(defs::AuxUpdateOp::Begin)) {
        const auto kind = recover ? defs::AuxUpdateKind::Recovery : defs::AuxUpdateKind::Update;
        au::Begin begin;
        return au::readBegin(r, begin) ? update.begin(kind, begin) : bad();
    }
    if (h.op == static_cast<uint8_t>(defs::AuxUpdateOp::Write)) {
        const auto offset = r.readU32Le(); const auto n = r.readU16Le();
        if (!r.ok() || !n || n > au::kChunkBytes || r.remaining() != n) { return bad(); }
        if (w.remaining() < au::kWriteAckBytes) { return bad(Detail::BufferTooSmall); }
        for (size_t i = 0; i < n; ++i) { m_ota_chunk[i] = r.readU8(); }
        au::WriteAck ack;
        const auto st = update.write(offset, {m_ota_chunk.data(), n}, ack);
        if (st.ok() || st.detail == Detail::AuxUpdateOffset || st.detail == Detail::AuxUpdateFull) {
            au::writeWriteAck(w, ack);
        }
        return st;
    }
    if (!r.done()) { return bad(); }
    switch (static_cast<defs::AuxUpdateOp>(h.op)) {
    case defs::AuxUpdateOp::Finish: return update.finish();
    case defs::AuxUpdateOp::Abort: return update.abort();
    case defs::AuxUpdateOp::Status: {
        if (w.remaining() < au::kStatusBytes) { return bad(Detail::BufferTooSmall); }
        auto status = update.progress();
        status.chunk = std::min<uint16_t>(au::kChunkBytes, static_cast<uint16_t>(m_info.max_payload - 10U));
        au::writeStatus(w, status);
        return {};
    }
    default: return bad(Detail::Unsupported);
    }
}
Status CommandService::testgen(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    auto &gen = m_core.testgen();
    const auto loop = r.readU8();
    if (!r.ok()) { return bad(); }
    switch (static_cast<defs::TestgenOp>(h.op)) {
    case defs::TestgenOp::Start: {
        if (m_core.ota().transaction()) { return Status::fail(Result::Busy,Detail::OtaActive); }
        TestgenConfig c; c.loop = loop; c.target = ref(r);
        c.waveform = static_cast<TestgenWaveform>(r.readU8());
        c.offset = defs::f32FromBits(r.readU32Le()); c.amplitude = defs::f32FromBits(r.readU32Le());
        c.frequency_start = defs::f32FromBits(r.readU32Le()); c.frequency_end = defs::f32FromBits(r.readU32Le());
        c.duration_ms = r.readU32Le(); c.repeat = r.readU32Le();
        if (!r.done()) { return bad(); }
        if (w.remaining() < 4) { return bad(Detail::BufferTooSmall); }
        uint32_t run = 0; const auto st = gen.start(c, run);
        if (st.ok()) { w.appendU32Le(run); }
        return st;
    }
    case defs::TestgenOp::Stop:
        if (!r.done()) { return bad(); }
        return gen.stop(loop);
    case defs::TestgenOp::Status: {
        if (!r.done()) { return bad(); }
        if (w.remaining() < 48) { return bad(Detail::BufferTooSmall); }
        TestgenSnapshot snap; const auto st = gen.snapshot(loop, snap);
        if (!st.ok()) { return st; }
        const auto &c = *gen.config(loop);
        w.appendU8(loop); w.appendU8(static_cast<uint8_t>(snap.state)); w.appendU8(static_cast<uint8_t>(snap.reason));
        w.appendU32Le(snap.run); w.appendU32Le(snap.elapsed_ms); w.appendU32Le(snap.repetitions); w.appendU32Le(snap.value_bits);
        w.appendU8(c.target.type); w.appendU8(c.target.instance); w.appendU16Le(c.target.id);
        w.appendU8(static_cast<uint8_t>(c.waveform));
        w.appendU32Le(defs::f32Bits(c.offset)); w.appendU32Le(defs::f32Bits(c.amplitude));
        w.appendU32Le(defs::f32Bits(c.frequency_start)); w.appendU32Le(defs::f32Bits(c.frequency_end));
        w.appendU32Le(c.duration_ms); w.appendU32Le(c.repeat);
        return {};
    }
    default: return bad(Detail::Unsupported);
    }
}
Status CommandService::capture(cw::Header h,wire::Reader &r,wire::Writer &w)
{
    auto &cap=m_core.capture();
    switch (static_cast<defs::CaptureOp>(h.op)) {
    case defs::CaptureOp::Config: {
        const auto loop=r.readU8();const auto divider=r.readU16Le();
        const auto samples=r.readU32Le();const auto pre=r.readU32Le();
        CaptureTrigger trigger;
        const auto kind=r.readU8();trigger.ref=ref(r);const auto edge=r.readU8();trigger.value=r.readU32Le();
        const auto count=r.readU8();
        if(!r.ok() || r.remaining()!=size_t{4}*count) { return bad(); }
        if(count>kMaxCaptureRefs) { return bad(Detail::BatchTooLarge); }
        if(kind>static_cast<uint8_t>(CaptureTriggerKind::Threshold) || edge>static_cast<uint8_t>(CaptureEdge::Falling)) { return bad(); }
        trigger.kind=static_cast<CaptureTriggerKind>(kind);trigger.edge=static_cast<CaptureEdge>(edge);
        for(size_t i=0;i<count;++i) { m_refs[i]=ref(r); }
        return cap.configure(loop,divider,samples,pre,trigger,{m_refs.data(),count});
    }
    case defs::CaptureOp::Arm: if(!r.done()) { return bad(); }
        if (m_core.ota().transaction()) { return Status::fail(Result::Busy,Detail::OtaActive); }return cap.arm();
    case defs::CaptureOp::Abort: if(!r.done()) { return bad(); } return cap.abort();
    case defs::CaptureOp::Trigger: if(!r.done()) { return bad(); } return cap.trigger();
    case defs::CaptureOp::Status: {
        if(!r.done()) { return bad(); }
        const auto &info=cap.info();const auto snap=cap.snapshot();
        if(w.remaining()<44U+4U*info.count) { return bad(Detail::BufferTooSmall); }
        w.appendU8(static_cast<uint8_t>(snap.state));w.appendU8(captureFlags(info,snap));
        w.appendU8(info.loop);w.appendU16Le(info.divider);w.appendU32Le(info.samples);w.appendU32Le(info.pre_trigger);
        w.appendU8(static_cast<uint8_t>(info.trigger.kind));
        w.appendU8(info.trigger.ref.type);w.appendU8(info.trigger.ref.instance);w.appendU16Le(info.trigger.ref.id);
        w.appendU8(static_cast<uint8_t>(info.trigger.edge));w.appendU32Le(info.trigger.value);
        w.appendU32Le(snap.recorded);w.appendU32Le(snap.trigger_index);w.appendU32Le(snap.period_us);
        w.appendU64Le(static_cast<uint64_t>(snap.trigger_us));w.appendU8(info.count);
        for(size_t i=0;i<info.count;++i) {
            w.appendU8(info.refs[i].type);w.appendU8(info.refs[i].instance);w.appendU16Le(info.refs[i].id);
        }
        return {};
    }
    case defs::CaptureOp::Read: {
        const auto first=r.readU32Le();const auto count=r.readU16Le();
        if(!r.done() || !count) { return bad(); }
        if(cap.snapshot().state!=CaptureState::Done) { return bad(Detail::WrongState); }
        const size_t n=cap.info().count;
        const size_t room=std::min<size_t>(kCaptureReadBytes,w.remaining()>6?w.remaining()-6:0);
        if(!n || static_cast<size_t>(count)*n*4U>room) { return bad(Detail::BufferTooSmall); }
        const auto values=std::span(m_capture_values.data(),static_cast<size_t>(count)*n);
        const auto st=cap.read(first,count,values);
        if(!st.ok()) { return st; }
        w.appendU32Le(first);w.appendU16Le(count);
        for(auto v:values) { w.appendU32Le(v); }
        return {};
    }
    default: return bad(Detail::Unsupported);
    }
}
size_t CommandService::handle(std::span<const uint8_t> request,std::span<uint8_t> response,const ConnectionGuard &origin,
                              std::optional<uint32_t> received_generation)
{
    m_after=AfterReply::None;
    // A command from a closed connection executes nothing and gets no reply:
    // none could reach anyone, and a lost link must not ARM, clear or mutate
    // anything (multi_controller/D-114).
    if (!origin.isOpen()) { return 0; }
    m_origin=origin;
    const size_t cap=std::min<size_t>(response.size(),m_info.max_payload);
    if (cap<cw::kResponseHeader) { return 0; }
    wire::Reader r(request.data(),request.size()); cw::Header h;
    const bool parsed=cw::decodeHeader(r,h);
    wire::Writer body(response.data()+cw::kResponseHeader,cap-cw::kResponseHeader);
    Status st=parsed ? dispatch(h,r,body,received_generation) : bad();
    if (!body.ok()) { st=bad(Detail::BufferTooSmall); m_after=AfterReply::None; }
    wire::Writer header(response.data(),cap);
    cw::response(header,h,st.result,st.detail);
    const bool ota_family=parsed && h.family==static_cast<uint8_t>(defs::Family::Ota);
    const bool offset_body=ota_family &&
        h.op==static_cast<uint8_t>(defs::OtaOp::Write) && st.detail==Detail::OtaOffset;
    const bool aux_body=st.detail==Detail::AuxUpdateOffset || st.detail==Detail::AuxUpdateFull;
    const bool ota_error=ota_family && st.detail==Detail::OtaBackend && body.remaining()>=6;
    if (ota_error) {
        const auto &ota=m_core.ota();
        body.appendU8(static_cast<uint8_t>(core_os::otaErrorCategory(ota.lastError())));
        body.appendI32Le(ota.lastError());
        body.appendU8(static_cast<uint8_t>(ota.stage()));
    }
    return cw::kResponseHeader+((st.accepted() || offset_body || aux_body || ota_error) ? body.size() : 0);
}
Status CommandService::action(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    if(h.op!=1) { return bad(Detail::Unsupported); }
    const auto target=ref(r);ActionArgs args;
    for(auto &v:args.values) { v=r.readU32Le(); }
    const auto n=r.readU16Le();if(!r.ok() || n>kActionBlobBytes || r.remaining()!=n) { return bad(); }
    args.blob={};
    // Input remains valid until runAction returns, so no second blob buffer.
    std::array<uint8_t,kActionBlobBytes> blob{};
    for(size_t i=0;i<n;++i) { blob[i]=r.readU8(); }args.blob={blob.data(),n};
    const auto *rec=m_core.findRecord(target.type,target.instance);
    const auto *d=rec?defs::findItem(*rec->desc,target.id):nullptr;
    const size_t max_out=d && (d->blob==defs::BlobDir::Out || d->blob==defs::BlobDir::Both)?kActionBlobBytes:0;
    if(w.remaining()<18+max_out) { return bad(Detail::BufferTooSmall); }
    m_action_out={};const auto st=m_core.runAction(target,args,m_action_out);
    if(st.accepted()) {
        for(auto v:m_action_out.values) { w.appendU32Le(v); }w.appendU16Le(static_cast<uint16_t>(m_action_out.blob_size));
        w.appendBytes(m_action_out.blob.data(),m_action_out.blob_size);
    }return st;
}
Status CommandService::dispatch(cw::Header h,wire::Reader &r,wire::Writer &w,std::optional<uint32_t> received_generation)
{
    switch (static_cast<defs::Family>(h.family)) {
    case defs::Family::Ota:return ota(h,r,w);
    case defs::Family::AuxUpdate:return auxUpdate(h,r,w);
    case defs::Family::System:return system(h,r,w,received_generation);
    case defs::Family::Layout:return layout(h,r,w);
    case defs::Family::Param:return param(h,r,w);
    case defs::Family::Group:return group(h,r,w);
    case defs::Family::Describe:return describe(h,r,w);
    case defs::Family::Capture: return capture(h,r,w);
    case defs::Family::Testgen: return testgen(h,r,w);
    case defs::Family::Action:return action(h,r,w);
    default:return bad(Detail::Unsupported);
    }
}
}
