/*
 * test_noise.c — PRNG and lognormal noise (src/noise.c).
 * Golden values come from an independent Python implementation; splitmix64's
 * first output for seed 0 is also the published reference value.
 */
#include "noise.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int close_rel(double a, double b, double tol)
{
    return fabs(a - b) <= tol * fabs(b);
}

static void test_golden_prng(void)
{
    uint64_t st = 0;
    CHECK(splitmix64_next(&st) == 0xe220a8397b1dcdafULL);
    CHECK(splitmix64_next(&st) == 0x6e789e6aa1b965f4ULL);
    CHECK(splitmix64_next(&st) == 0x06c45d188009454fULL);

    Rng r;
    rng_seed(&r, 12345);
    CHECK(rng_next(&r) == 0xbe6a36374160d49bULL);
    CHECK(rng_next(&r) == 0x214aaa0637a688c6ULL);
    CHECK(rng_next(&r) == 0xf69d16de9954d388ULL);
    CHECK(rng_next(&r) == 0x0c60048c4e96e033ULL);
}

static void test_golden_noise(void)
{
    const double z_ref[4] = {-1.6132237513849164, 1.5344873235334187, 0.7816920450573492,
                             -0.4001934943234841};
    const double m_ref[4] = {0.5965051377475419, 1.5028688264331431, 1.2048860101122685,
                             0.8516583739789093};
    double z[4];
    double m[4];
    CHECK(noise_normals(42, 4, z) == NOISE_OK);
    CHECK(noise_build(42, 0.3, 4, m) == NOISE_OK);
    for (int i = 0; i < 4; i++) {
        CHECK(close_rel(z[i], z_ref[i], 1e-12)); /* libm may differ by an ulp */
        CHECK(close_rel(m[i], m_ref[i], 1e-12));
    }
}

static void test_sigma_zero_is_exactly_one(void)
{
    double m[7];
    CHECK(noise_build(7, 0.0, 7, m) == NOISE_OK);
    for (int i = 0; i < 7; i++) {
        CHECK(!(m[i] < 1.0) && !(m[i] > 1.0));
    }
}

static void test_seed_and_size_independence(void)
{
    double a[9];
    double b[9];
    double c[9];
    double small[3];
    CHECK(noise_build(5, 0.4, 9, a) == NOISE_OK);
    CHECK(noise_build(5, 0.4, 9, b) == NOISE_OK);
    CHECK(noise_build(6, 0.4, 9, c) == NOISE_OK);
    CHECK(noise_build(5, 0.4, 3, small) == NOISE_OK);
    int same = 1;
    int diff = 0;
    for (int i = 0; i < 9; i++) {
        same = same && !(a[i] < b[i]) && !(b[i] < a[i]);
        diff += (a[i] < c[i]) || (c[i] < a[i]);
    }
    CHECK(same);
    CHECK(diff == 9); /* another seed gives another table */
    for (int i = 0; i < 3; i++) {
        CHECK(!(a[i] < small[i]) && !(small[i] < a[i])); /* z[i] does not depend on n */
    }
}

static int cmp_double(const void *pa, const void *pb)
{
    double a = *(const double *)pa;
    double b = *(const double *)pb;
    return (a > b) - (a < b);
}

static void test_statistics(void)
{
    enum { N = 100000 };
    double *m = malloc(N * sizeof *m);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    const double sigma = 0.3;
    CHECK(noise_build(2026, sigma, N, m) == NOISE_OK);
    double sum = 0.0;
    double sq = 0.0;
    int positive = 1;
    for (int i = 0; i < N; i++) {
        sum += m[i];
        sq += m[i] * m[i];
        positive = positive && m[i] > 0.0;
    }
    double mean = sum / N;
    double sd = sqrt(sq / N - mean * mean);
    CHECK(positive);
    CHECK(fabs(mean - 1.0) < 0.01); /* E[m] = 1 */
    CHECK(fabs(sd - sigma) < 0.01); /* CV = sigma */
    qsort(m, N, sizeof *m, cmp_double);
    CHECK(m[N / 2] < 1.0); /* median = exp(mu) < 1: long right tail */
    free(m);
}

/* The same Z table must underlie every sigma (fair comparison across sigma). */
static void test_shared_z_across_sigma(void)
{
    double z[6];
    double lo[6];
    double hi[6];
    CHECK(noise_normals(99, 6, z) == NOISE_OK);
    CHECK(noise_build(99, 0.1, 6, lo) == NOISE_OK);
    CHECK(noise_build(99, 0.8, 6, hi) == NOISE_OK);
    const double sig[2] = {0.1, 0.8};
    const double *tab[2] = {lo, hi};
    for (int k = 0; k < 2; k++) {
        double s = sqrt(log1p(sig[k] * sig[k]));
        double mu = -0.5 * s * s;
        for (int i = 0; i < 6; i++) {
            CHECK(fabs((log(tab[k][i]) - mu) / s - z[i]) < 1e-9);
        }
    }
}

static void test_bad_arguments(void)
{
    double m[1];
    CHECK(noise_build(1, 0.3, 0, NULL) == NOISE_OK); /* n = 0 is fine */
    CHECK(noise_normals(1, 0, NULL) == NOISE_OK);
    CHECK(noise_build(1, 0.3, 1, NULL) == NOISE_ERR_ARG);
    CHECK(noise_normals(1, 1, NULL) == NOISE_ERR_ARG);
    CHECK(noise_build(1, -0.1, 1, m) == NOISE_ERR_ARG);
    CHECK(noise_build(1, NAN, 1, m) == NOISE_ERR_ARG);
    CHECK(noise_build(1, INFINITY, 1, m) == NOISE_ERR_ARG);
}

int main(void)
{
    test_golden_prng();
    test_golden_noise();
    test_sigma_zero_is_exactly_one();
    test_seed_and_size_independence();
    test_statistics();
    test_shared_z_across_sigma();
    test_bad_arguments();
    if (failures != 0) {
        (void)fprintf(stderr, "test_noise: %d check(s) failed\n", failures);
        return 1;
    }
    (void)puts("test_noise: all checks passed");
    return 0;
}
