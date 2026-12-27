#include "drivelink/client.hpp"
#include "drivelink/protocol/ota_image.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "image_file.hpp"
#include "ota_internal.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <thread>

namespace drivelink {
namespace p=protocol;
namespace {
using p::wire::Reader;using p::wire::Writer;
constexpr uint8_t kFamily=static_cast<uint8_t>(p::defs::Family::Ota);
uint8_t op(p::defs::OtaOp value) { return static_cast<uint8_t>(value); }
[[noreturn]] void malformed() { throw Error(ErrorKind::Protocol,"malformed OTA response"); }
void empty(const Reply &reply) { if (!reply.body.empty()) { malformed(); } }
void checkReply(const Reply &reply,uint8_t operation) {
    if (reply.result) {
        if (reply.detail==static_cast<uint8_t>(p::defs::Detail::OtaOffset)) {
            Reader r(reply.body.data(),reply.body.size());const auto offset=r.readU32Le();if (!r.done()) { malformed(); }
            throw DeviceError("OTA offset/data rejected; expected offset "+std::to_string(offset),reply.result,reply.detail,kFamily,operation);
        }
        if (reply.detail==static_cast<uint8_t>(p::defs::Detail::OtaBackend)) {
            Reader reader(reply.body.data(),reply.body.size());
            const auto category=reader.readU8();
            const auto raw=reader.readI32Le();
            const auto stage=reader.readU8();
            if (!reader.done() || !category || category>9 || !stage || stage>8 || !raw) { malformed(); }
            throw DeviceError("OTA backend failed at stage "+std::to_string(stage)+" (category "+
                              std::to_string(category)+", error "+std::to_string(raw)+")",reply.result,reply.detail,kFamily,operation);
        }
        empty(reply);throw DeviceError("OTA operation refused",reply.result,reply.detail,kFamily,operation);
    }
    if (reply.detail) { malformed(); }
}
uint32_t next(const Reply &reply,uint8_t operation) {
    checkReply(reply,operation);Reader r(reply.body.data(),reply.body.size());const auto n=r.readU32Le();
    if (!r.done()) { malformed(); }return n;
}
Bytes writeBody(uint32_t offset,std::span<const uint8_t> bytes) {
    if (bytes.empty() || bytes.size()>p::kOtaChunkBytes) { throw Error(ErrorKind::Usage,"OTA chunk must be 1..512 bytes"); }
    Bytes body(6+bytes.size());Writer w(body.data(),body.size());w.appendU32Le(offset);w.appendU16Le(static_cast<uint16_t>(bytes.size()));
    for (auto b:bytes) { w.appendU8(b); }return body;
}

}
// One upload: what it sends, and what the host knows of its outcome.
class Client::OtaUpload {
public:
    // Checks the image and the device. Until run(), a failure changes nothing on the device.
    OtaUpload(Client &client,std::span<const uint8_t> image,uint8_t window,
              const std::function<bool(const OtaProgress &)> &progress);
    OtaStatus run();
private:
    struct Batch { std::array<Bytes,p::kOtaWindow> bodies;size_t count=0;uint32_t begin=0,end=0; };

    bool ours(const OtaStatus &s) const { return s.state!=0 && s.size==m_size && s.sha256==m_digest; }
    uint32_t verify(const OtaStatus &s,uint32_t lower,uint32_t upper) const;
    uint32_t begin();
    void writeFrom(uint32_t offset);
    Batch batchAt(uint32_t offset) const;
    bool send(const Batch &batch);
    bool accepted(const Reply &reply,const Batch &batch,size_t index) const;
    void report(uint32_t offset) const;
    OtaStatus finish();
    std::optional<OtaStatus> cleanUp(std::string &message);

    Client &m_client;
    std::span<const uint8_t> m_image;
    const std::function<bool(const OtaProgress &)> &m_progress;
    uint32_t m_size=0;
    p::Sha256Digest m_digest{};
    OtaStatus m_status{};
    uint8_t m_window=0;
    uint16_t m_chunk_bytes=0;
    std::chrono::steady_clock::time_point m_deadline;
    uint32_t m_resent=0;
    bool m_attempted=false;  // BEGIN went out
    bool m_finishing=false;  // FINISH may have gone out
    bool m_unresolved=false; // STATUS hasn't settled the last uncertain reply yet
};

Client::OtaUpload::OtaUpload(Client &client,std::span<const uint8_t> image,uint8_t window,
                             const std::function<bool(const OtaProgress &)> &progress)
    : m_client(client),m_image(image),m_progress(progress) {
    p::AppDescriptor desc;
    if (!window || window>p::kOtaWindow || image.size()>UINT32_MAX || !p::otaImageDescriptor(image,desc)) {
        throw Error(ErrorKind::Usage,"invalid OTA image/window");
    }
    const auto device=client.info();
    if (desc.mcu_kind!=device.platform.mcu_kind || desc.board_id!=device.platform.board_id) {
        throw Error(ErrorKind::Usage,"OTA image targets a different MCU or board");
    }
    m_digest=p::sha256(image);m_size=static_cast<uint32_t>(image.size());
    m_status=client.otaStatus();
    if (m_status.pending_confirm==true || (m_status.state!=0 && m_status.state!=1)) {
        throw Error(ErrorKind::Rejected,"OTA is not ready; inspect ota-status and confirm or abort explicitly");
    }
    if (!m_status.capacity) { throw Error(ErrorKind::Rejected,"device does not support OTA updates"); }
    if (m_status.capacity<m_size) { throw Error(ErrorKind::Usage,"image exceeds device OTA capacity"); }
    m_window=std::min(window,m_status.window);
    m_chunk_bytes=m_status.chunk_bytes;
    m_deadline=std::chrono::steady_clock::now()+std::chrono::minutes(5);
}

// The offset of a STATUS that shows this upload within the bounds.
uint32_t Client::OtaUpload::verify(const OtaStatus &s,uint32_t lower,uint32_t upper) const {
    const auto offset=s.offset;
    if (!ours(s) || (s.state!=1 && s.state!=2) || offset<lower || offset>upper) {
        throw Error(ErrorKind::Protocol,"OTA state changed during upload; outcome uncertain");
    }
    return offset;
}

// The offset that the device goes on from.
uint32_t Client::OtaUpload::begin() {
    if (m_status.state==1) { (void)verify(m_status,0,m_size); }
    m_attempted=true;
    try { return m_client.otaBegin(m_size,m_digest); }
    catch (const Error &e) {
        if (!settledByStatus(e)) { throw; }
        m_unresolved=e.outcome_unknown;m_status=m_client.otaStatus();
        const auto offset=verify(m_status,0,m_size);m_unresolved=false;return offset;
    }
}

void Client::OtaUpload::report(uint32_t offset) const {
    if (m_progress && !m_progress({offset,m_size,m_resent})) { throw Error(ErrorKind::Usage,"OTA upload cancelled"); }
}

Client::OtaUpload::Batch Client::OtaUpload::batchAt(uint32_t offset) const {
    Batch batch;batch.begin=batch.end=offset;
    for (;batch.count<m_window && batch.end<m_size;++batch.count) {
        const auto n=std::min<size_t>(m_chunk_bytes,m_size-batch.end);
        batch.bodies[batch.count]=writeBody(batch.end,m_image.subspan(batch.end,n));batch.end+=static_cast<uint32_t>(n);
    }
    return batch;
}

// False when STATUS has to say where to go on.
bool Client::OtaUpload::accepted(const Reply &reply,const Batch &batch,size_t index) const {
    if (reply.result==static_cast<uint8_t>(p::defs::Result::Busy) &&
        reply.detail==static_cast<uint8_t>(p::defs::Detail::StagingBusy)) { empty(reply);return false; }
    if (reply.result==static_cast<uint8_t>(p::defs::Result::InvalidArgument) &&
        reply.detail==static_cast<uint8_t>(p::defs::Detail::OtaOffset)) {
        Reader r(reply.body.data(),reply.body.size());const auto expected=r.readU32Le();
        if (!r.done() || expected<batch.begin || expected>batch.end) { malformed(); }return false;
    }
    const auto n=next(reply,2);
    const auto chunk_end=std::min<uint32_t>(batch.end,batch.begin+static_cast<uint32_t>((index+1)*m_chunk_bytes));
    if (n<chunk_end || n>batch.end) { malformed(); }
    return true;
}

// Whether the device took the whole batch. False when STATUS has to say how far it got.
bool Client::OtaUpload::send(const Batch &batch) {
    try {
        const auto replies=m_client.m_session.otaWriteBatch({batch.bodies.data(),batch.count});
        bool all=true;
        for (size_t i=0;i<replies.size();++i) { all=accepted(replies[i],batch,i) && all; }
        return all;
    } catch (Error &e) {
        contextualize(e,kFamily,2,true);
        if (e.kind!=ErrorKind::Timeout) { throw; }
        m_unresolved=e.outcome_unknown;return false;
    }
}

void Client::OtaUpload::writeFrom(uint32_t offset) {
    unsigned retries=0;
    while (offset<m_size) {
        if (std::chrono::steady_clock::now()>m_deadline) { throw Error(ErrorKind::Timeout,"OTA upload deadline exceeded"); }
        report(offset);
        const auto batch=batchAt(offset);
        const bool reconcile=!send(batch);
        const auto current=reconcile ? verify(m_client.otaStatus(),offset,batch.end) : batch.end;
        m_unresolved=false;
        if (current==offset && ++retries>5) { throw Error(ErrorKind::Timeout,"OTA upload made no progress"); }
        if (current!=offset) { retries=0; }
        // Chunks past the acknowledged offset go out again with identical data.
        if (current<batch.end) { m_resent+=(batch.end-current+m_chunk_bytes-1U)/m_chunk_bytes; }
        offset=current;
        if (reconcile) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    }
}

OtaStatus Client::OtaUpload::finish() {
    m_finishing=true;
    try { (void)m_client.otaFinish(); }
    catch (const Error &e) {
        if (!settledByStatus(e)) { throw; }
        m_unresolved=e.outcome_unknown;
        m_status=m_client.otaStatus();(void)verify(m_status,m_size,m_size);if (m_status.state!=2) { throw; }
        m_unresolved=false;
    }
    m_status=m_client.otaStatus();(void)verify(m_status,m_size,m_size);
    if (m_status.state!=2) { malformed(); }return m_status;
}

// After a failure: aborts this upload and adds to the message what became of
// it. Returns the status of an upload that FINISH prepared after all.
std::optional<OtaStatus> Client::OtaUpload::cleanUp(std::string &message) {
    // Only this upload is ours to abort: BEGIN may have been refused
    // for another client's, which may also have taken this one's place.
    try {
        const auto left=m_client.otaStatus();
        if (ours(left)) {
            if (m_finishing && left.state==2) { return left; } // FINISH prepared it
            (void)m_client.otaAbort();message+="; update aborted";
        }
        else if (left.state==0) { message+="; no update is staged"; }
        else if (left.state==3 && !left.size) { // BEGIN failed before it stored a size
            message+="; the device's update state has failed: inspect ota-status and use ota-abort";
        }
        else { message+="; the device holds another update, which was left alone"; }
    }
    catch (...) { message+="; cleanup uncertain: reconnect and inspect ota-status; use ota-abort before reboot"; }
    return std::nullopt;
}

OtaStatus Client::OtaUpload::run() {
    try {
        writeFrom(begin());
        report(m_size);
        return finish();
    } catch (const Error &e) {
        std::string message=e.what();
        if (m_attempted) {
            if (const auto prepared=cleanUp(message)) { return *prepared; }
        }
        // Preserve all context (including DeviceError dynamic type) while adding cleanup evidence.
        if(const auto *device_error=dynamic_cast<const DeviceError *>(&e)) {
            auto error=*device_error;error.outcome_unknown|=m_unresolved;error.setMessage(message);throw error;
        }
        auto error=e;error.outcome_unknown|=m_unresolved;error.setMessage(message);throw error;
    }
}
Bytes readOtaImage(const std::string &path) {
    auto bytes=readImageFile(path,UINT32_MAX,"OTA image");
    p::AppDescriptor desc;
    if (!p::otaImageDescriptor(bytes,desc)) { throw Error(ErrorKind::Usage,"invalid DriveLink application image"); }
    return bytes;
}
OtaStatus Client::otaStatus() try
{
    const auto reply=m_session.request(kFamily,op(p::defs::OtaOp::Status));checkReply(reply,6);
    Reader r(reply.body.data(),reply.body.size());
    const auto state=r.readU8(),running=r.readU8(),selected=r.readU8(),pending=r.readU8();
    const auto size=r.readU32Le(),offset=r.readU32Le(),capacity=r.readU32Le();
    const auto chunk=r.readU16Le();const auto window=r.readU8();const auto category=r.readU8();
    const auto error=r.readI32Le();const auto stage=r.readU8();
    p::Sha256Digest digest{},elf{};for (auto &b:digest) { b=r.readU8(); }for (auto &b:elf) { b=r.readU8(); }
    if (!r.done() || state>3 || running>1 || selected>1 || pending>1 ||
        offset>size || (!capacity && state!=0 && state!=3) || (!capacity && state==0 && (size || selected!=running || pending)) || !chunk || chunk>p::kOtaChunkBytes ||
        chunk+10U>m_session.maxPayload() ||
        !window || window>p::kOtaWindow || category>9 || stage>8 || (state==3 && (!stage || !category || !error)) ||
        (state!=3 && (stage || category || error))) { malformed(); }
    return {state,running,selected,bool(pending),size,offset,capacity,chunk,window,
            error,stage,digest,elf,static_cast<p::defs::ErrorCategory>(category)};
} catch(Error &e) { contextualize(e,9,6,false);throw; }
uint32_t Client::otaBegin(uint32_t size,const p::Sha256Digest &digest) try
{
    Bytes body(36);Writer w(body.data(),body.size());w.appendU32Le(size);for (auto b:digest) { w.appendU8(b); }
    const auto offset=next(m_session.request(kFamily,op(p::defs::OtaOp::Begin),body),1);
    if (offset>size) { malformed(); }return offset;
} catch(Error &e) { contextualize(e,9,1,true);throw; }
uint32_t Client::otaWrite(uint32_t offset,std::span<const uint8_t> bytes) try
{
    const auto n=next(m_session.request(kFamily,op(p::defs::OtaOp::Write),writeBody(offset,bytes)),2);
    if (offset>UINT32_MAX-bytes.size() || n<offset+bytes.size()) { malformed(); }return n;
} catch(Error &e) { contextualize(e,9,2,true);throw; }
OperationResult Client::otaFinish() try
{ const auto r=m_session.request(kFamily,op(p::defs::OtaOp::Finish));checkReply(r,3);empty(r);return {}; } catch(Error &e) { contextualize(e,9,3,true);throw; }
OperationResult Client::otaAbort() try
{ const auto r=m_session.request(kFamily,op(p::defs::OtaOp::Abort));checkReply(r,4);empty(r);return {}; } catch(Error &e) { contextualize(e,9,4,true);throw; }
OperationResult Client::otaConfirm() try
{ const auto r=m_session.request(kFamily,op(p::defs::OtaOp::Confirm));checkReply(r,5);empty(r);return {}; } catch(Error &e) { contextualize(e,9,5,true);throw; }
OtaStatus Client::otaUpload(std::span<const uint8_t> image,uint8_t window,const std::function<bool(const OtaProgress &)> &progress) {
    return OtaUpload(*this,image,window,progress).run();
}
}
