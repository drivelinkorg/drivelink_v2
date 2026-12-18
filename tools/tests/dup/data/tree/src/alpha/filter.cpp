#include <cstddef>

int smooth(const int *samples, std::size_t count, int weight)
{
    int total = 0;
    int previous = samples[0];
    for (std::size_t index = 1; index < count; ++index) {
        int current = samples[index];
        total += (current - previous) * weight;
        if (total > 1000) {
            total = 1000;
        }
        previous = current;
    }
    return total / static_cast<int>(count);
}
