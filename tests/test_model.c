/*
 * test_model.c — module B's model (src/model.c): hand-worked values, bad
 * parameters, the bias table, and one run through the engine.
 */
#include "sched_model.h"
#include "sched_options.h"
#include "sched_policies.h"

#include <math.h>
#include <stdio.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-12 * (1.0 + fabs(b));
}

static const ModelParams params = {
    .n_p = 1, .latency = 0.5, .bandwidth = 4, .p = {3, 0.5}, .e = {1, 0.25}};

static void test_formulas(void)
{
    CHECK(sched_model_set(&params) == SCHED_OK);
    CHECK(near(comm_time(0, 1, 8), 2.5));
    CHECK(near(comm_time(1, 0, 8), 2.5));
    CHECK(near(comm_time(1, 1, 8), 0));
    CHECK(near(comm_time(0, 1, 0), 0)); /* no data: no latency either */
    CHECK(isnan(comm_time(0, 1, (double)NAN)));
    CHECK(near(energy(7, 0, 10), 30));
    CHECK(near(energy(7, 1, 10), 10));
    CHECK(near(idle_energy(0, 100, 60), 20));
    CHECK(near(idle_energy(1, 100, 60), 10));
    CHECK(near(idle_energy(0, 1, 1 + 1e-15), 0));
}

static void test_times(void)
{
    CHECK(isnan(est_time(0, 0))); /* no table yet */
    static const double by_type[2 * 2] = {10, 20, 30, 45};
    ModelParams m = params;
    m.n_p = 2;
    CHECK(sched_model_set(&m) == SCHED_OK);
    CHECK(sched_model_set_times(by_type, 2, 2, 6) == SCHED_OK); /* 2P + 4E */
    CHECK(near(est_time(0, 0), 10) && near(est_time(0, 1), 10));
    CHECK(near(est_time(0, 2), 20) && near(est_time(0, 5), 20));
    CHECK(near(est_time(1, 1), 30) && near(est_time(1, 2), 45));
    CHECK(isnan(est_time(2, 0)) && isnan(est_time(-1, 0)));
    CHECK(isnan(est_time(0, 6)) && isnan(est_time(0, -1)));

    static const double by_core[2 * 3] = {14, 16, 9, 13, 19, 18};
    CHECK(sched_model_set_times(by_core, 2, 3, 3) == SCHED_OK);
    CHECK(near(est_time(0, 2), 9) && near(est_time(1, 1), 19)); /* n_p plays no part */

    CHECK(sched_model_set_times(by_core, 2, 3, 6) == SCHED_ERR_ARG);
    CHECK(sched_model_set_times(NULL, 2, 3, 3) == SCHED_ERR_ARG);
    CHECK(sched_model_set_times(by_core, 0, 3, 3) == SCHED_ERR_ARG);
    CHECK(sched_model_set_times(by_core, 2, 0, 0) == SCHED_ERR_ARG);
    CHECK(near(est_time(0, 2), 9)); /* the old table stays */
}

static void test_bad_params_keep_the_old_model(void)
{
    const double bad[] = {-1, (double)NAN, (double)INFINITY};
    CHECK(sched_model_set(&params) == SCHED_OK);
    CHECK(sched_model_set(NULL) == SCHED_ERR_ARG);
    for (int i = 0; i < 3; i++) {
        for (int field = 0; field < 6; field++) {
            ModelParams m = params;
            double *f[] = {&m.latency, &m.bandwidth, &m.p.active,
                           &m.p.idle,  &m.e.active,  &m.e.idle};
            *f[field] = bad[i];
            CHECK(sched_model_set(&m) == SCHED_ERR_ARG);
        }
    }
    ModelParams m = params;
    m.bandwidth = 0;
    CHECK(sched_model_set(&m) == SCHED_ERR_ARG);
    m = params;
    m.n_p = -1;
    CHECK(sched_model_set(&m) == SCHED_ERR_ARG);
    CHECK(near(comm_time(0, 1, 8), 2.5));
    m = sched_model_default(2);
    CHECK(m.n_p == 2 && sched_model_set(&m) == SCHED_OK);
}

static void test_bias(void)
{
    enum { TYPES = 5000, CORES = 2, N = TYPES * CORES }; /* 1P + 1E: every entry is a draw */
    static double a[N], b[N], c[N];
    CHECK(bias_build(7, 0.2, TYPES, 1, CORES, a) == SCHED_OK);
    CHECK(bias_build(7, 0.4, TYPES, 1, CORES, b) == SCHED_OK);
    CHECK(bias_build(8, 0.2, TYPES, 1, CORES, c) == SCHED_OK);
    double sum = 0;
    double lo = 2;
    double hi = 0;
    int same = 0;
    for (int k = 0; k < N; k++) {
        CHECK(a[k] >= 0.8 && a[k] <= 1.2);
        CHECK(near(b[k] - 1, 2 * (a[k] - 1))); /* same pattern, twice the size */
        same += near(a[k], c[k]);
        sum += a[k];
        lo = fmin(lo, a[k]);
        hi = fmax(hi, a[k]);
    }
    CHECK(same < 10);
    CHECK(fabs(sum / N - 1) < 0.005); /* 4.3 standard errors */
    CHECK(lo < 0.81 && hi > 1.19);

    CHECK(bias_build(7, 0.2, TYPES, 1, CORES, c) == SCHED_OK);
    for (int k = 0; k < N; k++) {
        CHECK(!(a[k] < c[k]) && !(a[k] > c[k])); /* same seed: bit-identical */
    }

    /* 2P + 4E: cores of one kind share the value of the 1P + 1E table. */
    CHECK(bias_build(7, 0.2, 3, 2, 6, c) == SCHED_OK);
    for (int k = 0; k < 3 * 6; k++) {
        double want = a[k / 6 * 2 + (k % 6 >= 2)];
        CHECK(!(c[k] < want) && !(c[k] > want));
    }
    CHECK(bias_build(7, 0, 1, 2, 4, a) == SCHED_OK);
    CHECK(!(a[0] < 1) && !(a[0] > 1) && !(a[3] < 1) && !(a[3] > 1));

    CHECK(bias_build(7, 1, 1, 0, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, -0.1, 1, 0, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, (double)NAN, 1, 0, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, 0.2, 0, 0, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, 0.2, 1, -1, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, 0.2, 1, 2, 1, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, 0.2, 1, 0, 0, a) == SCHED_ERR_ARG);
    CHECK(bias_build(7, 0.2, 1, 0, 1, NULL) == SCHED_ERR_ARG);
}

/* Task 0 sends 8 bytes to task 1. Table: task 0 on P (0..10), message 2.5,
 * task 1 on E (12.5..32.5). E waits for data from 10 on: idle power, not active. */
static void test_through_the_engine(void)
{
    static int succ_off[] = {0, 1, 1}, succ[] = {1}, pred_off[] = {0, 0, 1}, pred[] = {0};
    static double bytes[] = {8};
    static const int core_off[] = {0, 1, 2}, seq[] = {0, 1};
    const Dag d = {2, 1, succ_off, succ, pred_off, pred, bytes, NULL, NULL, NULL};
    const StaticSchedule table = {2, 2, core_off, seq};
    const Config cfg = {&d, 1, 1, 1, 0.0, NULL, &table};
    Result r;
    RunTrace tr;
    static const double cost_table[2 * 2] = {10, 20, 10, 20};
    CHECK(sched_model_set(&params) == SCHED_OK);
    CHECK(sched_model_set_times(cost_table, 2, 2, 2) == SCHED_OK);
    int rc = run_with(&cfg, NULL, &r, NULL, &tr);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        return;
    }
    CHECK(near(r.makespan, 32.5));
    CHECK(near(r.energy, 3 * 10 + 1 * 20));
    CHECK(near(idle_energy(0, r.makespan, tr.cores[0].busy), 0.5 * 22.5));
    CHECK(near(idle_energy(1, r.makespan, tr.cores[1].busy), 0.25 * 12.5));
    run_trace_free(&tr);
}

int main(void)
{
    test_formulas();
    test_times();
    test_bad_params_keep_the_old_model();
    test_bias();
    test_through_the_engine();
    if (failures > 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
