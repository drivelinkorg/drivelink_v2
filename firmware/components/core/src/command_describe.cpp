// The Describe commands of CommandService and the descriptor hash.
#include "core/command_service.hpp"
#include "command_helpers.hpp"
#include "core/config_blob.hpp"
#include "core/link_settings.hpp"
#include "drivelink/protocol/gen/types.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include <algorithm>
#include <cstring>

namespace core {
namespace {
uint32_t hashDescriptorOverride(const defs::TypeDesc &type, uint32_t hash)
{
    // Generated descriptors use their canonical hashes. Native fixtures can
    // substitute live descriptors, so include the fields they actually serve.
    std::array<uint8_t, defs::kDescriptorMinPayload> bytes{};
    wire::Writer header(bytes.data(), bytes.size());
    header.appendU8(type.loops);
    cw::string(header, type.name);
    header.appendU16Le(static_cast<uint16_t>(type.items.size()));
    hash = crc32(bytes.data(), header.size(), hash);
    for (const auto &item : type.items) {
        wire::Writer fields(bytes.data(), bytes.size());
        cw::item(fields, item);
        hash = crc32(bytes.data(), fields.size(), hash);
        const uint8_t count = static_cast<uint8_t>(item.enum_values.size());
        hash = crc32(&count, 1, hash);
        for (const auto &value : item.enum_values) {
            wire::Writer entry(bytes.data(), bytes.size());
            entry.appendU8(value.value);
            cw::string(entry, value.name);
            hash = crc32(bytes.data(), entry.size(), hash);
        }
    }
    return hash;
}
}

void CommandService::prepareDescriptors()
{
    if (!m_types.empty()) { return; }
    size_t n = 0;
    m_type_storage[n++] = &m_core.systemType();
    m_type_storage[n++] = &defs::loop::kDesc;
    for (const auto *type : m_core.registry().types()) { m_type_storage[n++] = &type->desc; }
    std::sort(m_type_storage.begin(), m_type_storage.begin() + n,
              [](const auto *left, const auto *right) { return left->type_id < right->type_id; });
    m_types = std::span{m_type_storage}.first(n);
    m_descriptor_hash = defs::kDescriptorCommonHash;
    for (const auto *type : m_types) {
        // The board's link defaults in the system type are no override: the
        // board id and hwcaps hash in GET_INFO fix them (multi_controller/D-173).
        const bool overridden = type != defs::findType(defs::kTypeTable, type->type_id) &&
                                !(type->type_id == defs::kSystemTypeId && isBoardSystemType(*type, m_core.board()));
        std::array<uint8_t, 6> bytes{};
        wire::Writer entry(bytes.data(), bytes.size());
        entry.appendU8(type->type_id);
        entry.appendU32Le(defs::descriptorTypeHash(type->type_id));
        entry.appendU8(overridden ? 1 : 0);
        m_descriptor_hash = crc32(bytes.data(), bytes.size(), m_descriptor_hash);
        if (overridden) { m_descriptor_hash = hashDescriptorOverride(*type, m_descriptor_hash); }
    }
}

Status CommandService::describe(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    prepareDescriptors();
    const auto op=static_cast<defs::DescribeOp>(h.op);
    uint8_t type=0;uint16_t item_id=0;
    if(op==defs::DescribeOp::GetItems || op==defs::DescribeOp::GetEnum) { type=r.readU8(); }
    if(op==defs::DescribeOp::GetEnum) { item_id=r.readU16Le(); }
    const auto start=r.readU16Le();if(!r.done()) { return bad(); }
    const auto *t=defs::findType(m_types,type);
    const auto *item=t?defs::findItem(*t,item_id):nullptr;
    size_t total=0;
    switch(op) {
    case defs::DescribeOp::GetTypes:total=m_types.size();break;
    case defs::DescribeOp::GetItems:if(!t) { return bad(Detail::UnknownType); }total=t->items.size();break;
    case defs::DescribeOp::GetEnum:if(!item) { return bad(Detail::UnknownRef); }total=item->enum_values.size();break;
    case defs::DescribeOp::GetCodes:total=defs::diag::kCodeTable.size();break;
    default:return bad(Detail::Unsupported);
    }
    if(start>total) { return bad(); }
    page(w,static_cast<uint16_t>(total),cw::kEnd,0);uint16_t next=start;uint8_t count=0;
    for(;next<total && count<255;++next) {
        size_t size=0;
        if(op==defs::DescribeOp::GetTypes) { size=4+std::strlen(m_types[next]->name); }
        if(op==defs::DescribeOp::GetItems) { size=cw::itemSize(t->items[next]); }
        if(op==defs::DescribeOp::GetEnum) { size=3+std::strlen(item->enum_values[next].name); }
        if(op==defs::DescribeOp::GetCodes) { size=8+std::strlen(defs::diag::kCodeTable[next].name); }
        if(size>w.remaining()) { break; }
        if(op==defs::DescribeOp::GetTypes) { const auto &d=*m_types[next];w.appendU8(d.type_id);w.appendU8(d.loops);cw::string(w,d.name); }
        if(op==defs::DescribeOp::GetItems) { cw::item(w,t->items[next]); }
        if(op==defs::DescribeOp::GetEnum) { auto e=item->enum_values[next];w.appendU8(e.value);cw::string(w,e.name); }
        if(op==defs::DescribeOp::GetCodes) {
            const auto &c=defs::diag::kCodeTable[next];w.appendU8(static_cast<uint8_t>(c.source));w.appendU16Le(c.code);
            w.appendU8(static_cast<uint8_t>(c.severity));w.appendU8(static_cast<uint8_t>(c.kind));
            w.appendU8((c.clears?1:0)|(c.blocks_arm?2:0)|(c.disarms?4:0));cw::string(w,c.name);
        }
        ++count;
    }
    return finishPage(w, total, next, count);
}
}
