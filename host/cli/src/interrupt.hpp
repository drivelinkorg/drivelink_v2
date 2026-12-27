#pragma once
#include <csignal>
namespace cli
{
// Set by Ctrl+C while an InterruptScope exists: the command that runs then ends
// in its own order (DISARM, an update's ABORT) instead of being killed.
inline volatile std::sig_atomic_t interrupted = 0;
struct InterruptScope {
    using Handler = void (*)(int);
    Handler previous;
    InterruptScope() : previous(std::signal(SIGINT, [](int) { interrupted = 1; })) { interrupted = 0; }
    ~InterruptScope() { std::signal(SIGINT, previous); }
};
} // namespace cli
