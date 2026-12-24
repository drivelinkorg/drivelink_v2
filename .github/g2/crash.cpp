// TEMPORARY (ci_gate G2): appended to test_aux_update.cpp by repeat.py build.
#include <windows.h>
#include <psapi.h>
#include <cstdio>
static LONG CALLBACK g2Crash(PEXCEPTION_POINTERS info) {
    static std::atomic<int> n{0};
    const auto code=info->ExceptionRecord->ExceptionCode;
    if((code!=EXCEPTION_ACCESS_VIOLATION && code<0xC0000000) || code==0xE06D7363 || n++>3) {return EXCEPTION_CONTINUE_SEARCH;}
    void *frames[60];const auto count=CaptureStackBackTrace(0,60,frames,nullptr);
    std::fprintf(stderr,"G2CRASH code %lx at %p thread %lu op %llu addr %llx\n",code,info->ExceptionRecord->ExceptionAddress,GetCurrentThreadId(),
        info->ExceptionRecord->ExceptionInformation[0],info->ExceptionRecord->ExceptionInformation[1]);
    for(unsigned i=0;i<count;++i) {
        HMODULE m=nullptr;char name[MAX_PATH]="?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,static_cast<const char *>(frames[i]),&m);
        if(m) {GetModuleFileNameA(m,name,MAX_PATH);}
        std::fprintf(stderr,"G2FRAME %s +%llx\n",name,(unsigned long long)frames[i]-(unsigned long long)m);
    }
    std::fflush(stderr);return EXCEPTION_CONTINUE_SEARCH;
}
static const auto g2Installed=AddVectoredExceptionHandler(1,&g2Crash);
