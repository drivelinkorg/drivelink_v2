// Writes the H723's `kv` region with a confirmed UART link into a file, for tools/renode_h723.py.

#include <cstdio>
#include <fstream>

#include "kv_region.hpp"

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: h723_kv_seed FILE\n");
        return 2;
    }
    if (!h723_kv_seed::seed()) {
        std::fprintf(stderr, "error: the store refused the link record\n");
        return 1;
    }
    const auto bytes = h723_kv_seed::region();
    std::ofstream file(argv[1], std::ios::binary | std::ios::trunc);
    for (const uint8_t byte : bytes) {
        file.put(static_cast<char>(byte));
    }
    file.close();
    if (!file) {
        std::fprintf(stderr, "error: can't write %s\n", argv[1]);
        return 1;
    }
    return 0;
}
