// The loader has no heap. Its driver classes have virtual destructors, which
// make the compiler emit deleting destructors that name operator delete; they
// are never called because nothing is allocated. These stubs keep libc's
// malloc and stdio (and _sbrk) out of the image. A call is a bug and stops.

#include <cstddef>

#include "stm32h7xx.h"

namespace {
[[noreturn]] void loaderTrap() {
    __disable_irq();
    __BKPT(0);
    for (;;) {
    }
}
}  // namespace

void operator delete(void*) noexcept { loaderTrap(); }
void operator delete(void*, std::size_t) noexcept { loaderTrap(); }

extern "C" void __cxa_pure_virtual() { loaderTrap(); }
