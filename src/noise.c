/* noise.c — xoshiro256** PRNG and lognormal execution-time noise (see noise.h). */
#include "noise.h"

#include <math.h>

#define SCHED_TWO_PI 6.283185307179586476925286766559

uint64_t splitmix64_next(uint64_t *state)
{
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint64_t rotl(uint64_t x, int k)
{
    return (x << k) | (x >> (64 - k));
}

void rng_seed(Rng *r, uint64_t seed)
{
    uint64_t sm = seed;
    for (int i = 0; i < 4; i++) {
        r->s[i] = splitmix64_next(&sm);
    }
}

uint64_t rng_next(Rng *r)
{
    uint64_t *s = r->s;
    uint64_t result = rotl(s[1] * 5, 7) * 9;
    uint64_t t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 45);
    return result;
}

double rng_uniform_pos(Rng *r)
{
    return (double)((rng_next(r) >> 11) + 1) * 0x1.0p-53;
}

int noise_normals(uint64_t seed, size_t n, double *z)
{
    if (n > 0 && z == NULL) {
        return NOISE_ERR_ARG;
    }
    Rng r;
    rng_seed(&r, seed);
    for (size_t i = 0; i < n; i += 2) {
        double u1 = rng_uniform_pos(&r);
        double u2 = rng_uniform_pos(&r);
        double rad = sqrt(-2.0 * log(u1));
        double th = SCHED_TWO_PI * u2;
        z[i] = rad * cos(th);
        if (i + 1 < n) {
            z[i + 1] = rad * sin(th);
        }
    }
    return NOISE_OK;
}

int noise_build(uint64_t seed, double sigma, size_t n, double *mult)
{
    if ((n > 0 && mult == NULL) || !(sigma >= 0.0) || !isfinite(sigma)) {
        return NOISE_ERR_ARG;
    }
    if (!(sigma > 0.0)) {
        for (size_t i = 0; i < n; i++) {
            mult[i] = 1.0; /* exact: no noise at sigma = 0 */
        }
        return NOISE_OK;
    }
    int rc = noise_normals(seed, n, mult); /* Z first, transformed in place */
    if (rc != NOISE_OK) {
        return rc;
    }
    double s = sqrt(log1p(sigma * sigma));
    double mu = -0.5 * s * s;
    for (size_t i = 0; i < n; i++) {
        mult[i] = exp(mu + s * mult[i]);
    }
    return NOISE_OK;
}
