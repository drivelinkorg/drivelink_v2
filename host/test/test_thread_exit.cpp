// MinGW only (CMakeLists.txt). GCC keeps thread_local objects there in memory
// that libgcc frees when the thread ends, before their destructors run. A
// destructor then reads freed memory, which does harm only when another thread
// has reused the block. Filling the block makes the access fault every time.
// Windows swallows a fault at that point, so a vectored handler counts it.
#include "doctest.h"
#include "test_options.hpp"
#include <asio.hpp>
#include <windows.h>
#include <malloc.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <future>
#include <string>

namespace {
std::atomic<unsigned> filled{0},faults{0};
LONG CALLBACK countFault(EXCEPTION_POINTERS *info) {
    if(info->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION) {++faults;}
    return EXCEPTION_CONTINUE_SEARCH;
}
void fillAndFree(void *block) {
    if(block) {std::memset(block,0xEE,_msize(block));++filled;}
    std::free(block);
}
// Points one DLL's import of free() at `replacement`; false if it has none.
bool replaceFree(const char *dll,void (*replacement)(void *)) {
    auto *base=reinterpret_cast<uint8_t *>(GetModuleHandleA(dll));
    if(!base) {return false;}
    const auto *dos=reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt=reinterpret_cast<const IMAGE_NT_HEADERS *>(base+dos->e_lfanew);
    const auto &directory=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if(!directory.VirtualAddress) {return false;}
    for(auto *from=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base+directory.VirtualAddress);from->Name;++from) {
        auto *name=reinterpret_cast<const IMAGE_THUNK_DATA *>(base+from->OriginalFirstThunk);
        auto *slot=reinterpret_cast<IMAGE_THUNK_DATA *>(base+from->FirstThunk);
        for(;name->u1.AddressOfData;++name,++slot) {
            if(IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) {continue;}
            const auto *import=reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base+name->u1.AddressOfData);
            if(std::strcmp(reinterpret_cast<const char *>(import->Name),"free")!=0) {continue;}
            DWORD access=0;
            if(!VirtualProtect(slot,sizeof(*slot),PAGE_READWRITE,&access)) {return false;}
            slot->u1.Function=reinterpret_cast<ULONG_PTR>(replacement);
            return VirtualProtect(slot,sizeof(*slot),access,&access)!=0;
        }
    }
    return false;
}
}

TEST_CASE("a service thread destroys nothing in its freed thread storage") {
    REQUIRE(replaceFree("libgcc_s_seh-1.dll",fillAndFree));
    void *handler=AddVectoredExceptionHandler(1,countFault);
    asio::io_context io;
    asio::ip::tcp::acceptor peer{io,{asio::ip::address_v4::loopback(),0}}; // the backlog accepts
    std::promise<bool> completed;auto result=completed.get_future();
    {
        drivelink::Session session("tcp://127.0.0.1:"+std::to_string(peer.local_endpoint().port()),testOptions());
        session.async<int>([] {return 1;},[&](auto value) {completed.set_value(value.has_value());});
        REQUIRE(result.wait_for(std::chrono::seconds(10))==std::future_status::ready);
    } // joins the service thread
    RemoveVectoredExceptionHandler(handler);
    REQUIRE(replaceFree("libgcc_s_seh-1.dll",std::free));
    CHECK(result.get());
    CHECK(filled>0);
    CHECK(faults==0);
}
