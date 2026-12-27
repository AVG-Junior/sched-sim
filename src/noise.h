/*
 * noise.h — deterministic PRNG and execution-time noise (internal to C).
 *
 * PRNG: xoshiro256** seeded through splitmix64 (no rand(); identical streams
 * on every platform). Noise: one standard-normal Z per task, drawn from the
 * run's seed only, so every sigma and every policy sees the same Z table.
 * Multiplier m = exp(mu + s*Z), s = sqrt(ln(1 + sigma^2)), mu = -s^2/2:
 * lognormal with mean 1 and coefficient of variation sigma (median < 1).
 * sigma = 0 gives exactly 1.0.
 */
#ifndef SCHED_NOISE_H
#define SCHED_NOISE_H

#include <stddef.h>
#include <stdint.h>

#define NOISE_OK 0
#define NOISE_ERR_ARG (-1)

typedef struct {
    uint64_t s[4];
} Rng;

/* splitmix64 step: advances *state and returns the next output. */
uint64_t splitmix64_next(uint64_t *state);

/* Seeds xoshiro256** with four splitmix64 outputs of `seed`. */
void rng_seed(Rng *r, uint64_t seed);

/* Next xoshiro256** output. */
uint64_t rng_next(Rng *r);

/* Uniform double in (0, 1], 53-bit resolution. */
double rng_uniform_pos(Rng *r);

/* Fills z[0..n) with standard-normal draws (Box-Muller, pairs). z[i] depends
 * only on `seed` and i, not on n. Returns NOISE_ERR_ARG if z is NULL and n > 0. */
int noise_normals(uint64_t seed, size_t n, double *z);

/* Fills mult[0..n) with lognormal multipliers for `sigma` (see above).
 * NOISE_ERR_ARG: mult NULL with n > 0, or sigma negative/NaN/infinite. */
int noise_build(uint64_t seed, double sigma, size_t n, double *mult);

#endif /* SCHED_NOISE_H */
