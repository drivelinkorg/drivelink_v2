// Planted bugs for tools/sanitizers.py: a sanitizer build that doesn't report them would call
// every test clean. Without an argument it lists its bugs, one per line: the name, a tab and a
// part of the report it must cause. With a name it runs that bug.
#include <climits>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>

namespace {

struct Bug {
    const char *name;
    const char *report;
    void (*run)();
};

// The compiler can't see the values, so it neither warns about a bug nor removes it.
volatile int s_eight = 8;
volatile int s_sink;

#ifdef __SANITIZE_THREAD__
int s_shared;

constexpr Bug kBugs[] = {
    {"data-race", "data race",
     [] {
         std::thread other([] { s_shared = s_eight; });
         s_shared = 1;
         other.join();
         s_sink = s_shared;
     }},
};
#else
constexpr Bug kBugs[] = {
    {"heap-overflow", "heap-buffer-overflow",
     [] {
         const auto data = std::make_unique<char[]>(static_cast<size_t>(s_eight));
         std::memset(data.get(), 1, static_cast<size_t>(s_eight) + 1);
         s_sink = data[0];
     }},
    {"stack-overflow", "stack-buffer-overflow",
     [] {
         char data[8];
         std::memset(data, 1, static_cast<size_t>(s_eight) + 1);
         s_sink = data[0];
     }},
    {"use-after-free", "heap-use-after-free",
     [] {
         auto owner = std::make_unique<int>(s_eight);
         const int *volatile stale = owner.get();
         owner.reset();
         s_sink = *stale;
     }},
    {"leak", "leaked",
     [] {
         int *volatile lost = new int(s_eight);
         s_sink = *lost;
         lost = nullptr;
     }},
    {"signed-overflow", "signed integer overflow",
     [] {
         int value = INT_MAX;
         value += s_eight;
         s_sink = value;
     }},
};
#endif

} // namespace

int main(int argc, char **argv)
{
    for (const Bug &bug : kBugs) {
        if (argc < 2) {
            std::printf("%s\t%s\n", bug.name, bug.report);
        } else if (std::strcmp(argv[1], bug.name) == 0) {
            bug.run();
            return 0;
        }
    }
    return argc < 2 ? 0 : 2;
}
