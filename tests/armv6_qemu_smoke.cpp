#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

int main() {
    static_assert(sizeof(void*) == 4, "Expected a 32-bit ARM executable");
    std::vector<std::uint32_t> values;
    values.reserve(1024);
    for (std::uint32_t i = 0; i < 1024; ++i) {
        values.push_back((i * 2654435761u) ^ (i >> 2));
    }

    std::uint64_t checksum = 0;
    for (std::uint32_t value : values) checksum += value;
    const float root = std::sqrt(144.0f);

    if (values.size() != 1024 || checksum == 0 || root != 12.0f) {
        std::fprintf(stderr, "ARMv6 runtime smoke test failed\n");
        return 1;
    }

    std::printf("ARMv6 hard-float QEMU smoke test passed; checksum=%llu\n",
                static_cast<unsigned long long>(checksum));
    return 0;
}
