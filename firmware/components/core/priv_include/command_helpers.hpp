#pragma once

#include "core/command_service.hpp"

// What the files of CommandService share: reading a reference and writing a page of a list.
namespace core {
namespace cw = drivelink::protocol::core_wire;
namespace wire = drivelink::protocol::wire;
inline Status bad(Detail d=Detail::BadValue) { return Status::fail(Result::InvalidArgument,d); }
inline Ref ref(wire::Reader &r) { Ref v{}; v.type=r.readU8(); v.instance=r.readU8(); v.id=r.readU16Le(); return v; }
inline void page(wire::Writer &w,uint16_t total,uint16_t next,uint8_t n) { w.appendU16Le(total);w.appendU16Le(next);w.appendU8(n); }

inline Status finishPage(wire::Writer &w, size_t total, uint16_t next, uint8_t count)
{
    if (next < total && count == 0) {
        return bad(Detail::BufferTooSmall);
    }
    const uint16_t cursor = next < total ? next : cw::kEnd;
    w.patchU8(2, static_cast<uint8_t>(cursor));
    w.patchU8(3, static_cast<uint8_t>(cursor >> 8));
    w.patchU8(4, count);
    return {};
}
}
