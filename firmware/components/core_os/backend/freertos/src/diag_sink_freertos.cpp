// core_os's diag sink on the device (ESP-IDF and STM32): each call forwards
// to the diag component (core_os/diag_sink.hpp; the native backend records
// the calls for the tests instead).

#include "core_os/diag_sink.hpp"
#include "diag.hpp"

namespace core_os {

void reportDiag(DiagCode code, Err err, uint32_t arg0, uint32_t arg1, uint8_t instance)
{
    diag::report(code, err, arg0, arg1, instance);
}

void countDiag(DiagCode code, uint32_t n, uint8_t instance)
{
    diag::count(code, n, instance);
}

void raiseDiag(DiagCode code, uint8_t instance)
{
    diag::raise(code, instance);
}

void clearDiag(DiagCode code, uint8_t instance)
{
    diag::clear(code, instance);
}

void setDiagTiming(DiagTiming which, uint32_t value)
{
    switch (which) {
        case DiagTiming::CounterPeriodMs: diag::setCounterPeriodMs(value); break;
        case DiagTiming::PollMs: diag::setPollMs(value); break;
    }
}

bool diagBlocksArm()
{
    return diag::blocksArm();
}

bool diagDisarmsActive()
{
    return diag::disarmsActive();
}

void setDiagDisarmHandler(void *ctx, DiagDisarmFn fn)
{
    diag::setDisarmHandler(ctx, fn);
}

} // namespace core_os
