// Этап 7: splitmix64. Реализация — микс из Hash128-to-64 (SplitMix)
// Стормов (см. Мерсер «SplitMix64» reference), та же схема у PCG
// используется для приращения состояния.

#include "rng.h"

#include <cmath>

namespace unav {

namespace {

constexpr std::uint64_t kGolden = 0x9E3779B97F4A7C15ull;

// Финалайзер splitmix64: три раунда xorshift-умножение. Биекция на u64.
std::uint64_t mix64(std::uint64_t z) {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

}  // namespace

std::uint64_t Rng::next_u64() {
    state_ += kGolden;   // переполнение u64 определено = wrap, без UB
    return mix64(state_);
}

float Rng::next_float01() {
    const std::uint64_t v = next_u64();
    return static_cast<float>(v >> 40) * (1.0f / static_cast<float>(1u << 24));
}

int Rng::next_int(int lo, int hi) {
    if (hi <= lo) {
        return lo;
    }
    const std::uint64_t span =
        static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo) + 1ull;
    return lo + static_cast<int>(next_u64() % span);
}

std::uint64_t loot_stream_seed(std::uint64_t run_seed, std::uint32_t point_index) {
    std::uint64_t z = run_seed ^ (kGolden * (static_cast<std::uint64_t>(point_index) + 1ull));
    z = mix64(z);
    z = mix64(z);
    return z;
}

}  // namespace unav
