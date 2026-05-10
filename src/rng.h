#ifndef KROUGE_RNG_H
#define KROUGE_RNG_H

#include <stdbool.h>
#include <stdint.h>

void     rng_seed(uint64_t seed);
uint32_t rng_u32(void);
int      rng_range(int n);   /* [0, n) */
int      rng_between(int lo, int hi); /* [lo, hi] */
bool     rng_bool(void);

#endif
