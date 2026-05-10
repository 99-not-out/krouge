#include "rng.h"

/* PCG32 — minimal, seedable, fast. */
static uint64_t s_state = 0x853c49e6748fea9bULL;
static uint64_t s_inc   = 0xda3e39cb94b95bdbULL;

uint32_t rng_u32(void) {
    uint64_t old = s_state;
    s_state = old * 6364136223846793005ULL + s_inc;
    uint32_t xorshifted = (uint32_t)(((old >> 18u) ^ old) >> 27u);
    uint32_t rot = (uint32_t)(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((-rot) & 31));
}

void rng_seed(uint64_t seed) {
    s_state = 0u;
    s_inc = (seed << 1u) | 1u;
    (void)rng_u32();
    s_state += seed;
    (void)rng_u32();
}

int rng_range(int n) {
    if (n <= 0) return 0;
    return (int)(rng_u32() % (uint32_t)n);
}

int rng_between(int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + rng_range(hi - lo + 1);
}

bool rng_bool(void) {
    return (rng_u32() & 1u) != 0u;
}
