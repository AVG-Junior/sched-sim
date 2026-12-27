/*
 * test_weighted.c — the weighted cost, its policy, the EMA correction and bias.
 * Small cases are worked out by hand; the HEFT example with every term active is
 * in test_heft_example.c. Self-contained: defines its own B test doubles.
 */
#include "cost.h"
#include "sched_options.h"
#include "sched_policies.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- B test doubles: a small table, or a formula for the big graph ---- */
enum { MAXC = 4 };
static const double (*est_tab)[MAXC]; /* NULL = formula */
static double power_tab[MAXC] = {1, 1, 1, 1};
static double est_scale = 1.0; /* 0.1 makes sums of times inexact */
static int b_calls;            /* cost() and ema_update() must never be called */

double est_time(int task, int core)
{
    return est_tab != NULL ? est_tab[task][core]
                           : est_scale * (1.0 + (double)((task * 7 + core * 5) % 11));
}
double actual_time(int task, int core)
{
    return est_time(task, core);
}
double energy(int task, int core, double dur)
{
    (void)task;
    return power_tab[core] * dur;
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : bytes / 4.0;
}
double cost(const SimState *s, int task, int core)
{
    (void)s;
    (void)task;
    (void)core;
    b_calls++;
    return 0.0;
}
void ema_update(int task, int core, double actual)
{
    (void)task;
    (void)core;
    (void)actual;
    b_calls++;
}

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-12 * (1.0 + fabs(b));
}

/* ---- the formula ---- */
static void test_formula(void)
{
    const CostScales ref = {4, 10, 8};
    const CostParams w = {0.5, 2, 3, 0, NULL};
    CostInput in = {.now = 10, .eft = 18, .energy = 5, .move = 0.25, .lft = 16};
    /* (18-10)/4 + 0.5*5/10 + 2*0.25 + 3*(18-16)/4 */
    CHECK(near(sched_cost_eval(&in, &ref, &w), 2 + 0.25 + 0.5 + 1.5));
    in.lft = 20; /* early: no reward */
    CHECK(near(sched_cost_eval(&in, &ref, &w), 2.75));
    in.lft = (double)INFINITY;
    CHECK(near(sched_cost_eval(&in, &ref, &w), 2.75));
    in.lft = 16;
    const CostScales no_time = {0, 10, 8};
    CHECK(near(sched_cost_eval(&in, &no_time, &w), 0.75));
    const CostScales no_energy = {4, 0, 8};
    CHECK(near(sched_cost_eval(&in, &no_energy, &w), 4));
}

/* ---- hand-worked choices ---- */
static int off_one[2] = {0, 0};
static int none[1];

static int core_of(const Dag *d, int n_cores, const CostParams *cp, int task)
{
    Policy pol = sched_policy_weighted(cp);
    Config cfg = {d, 1, n_cores - 1, 1, 0.0, &pol, NULL};
    Result r;
    RunTrace tr;
    CHECK(run_with(&cfg, NULL, &r, NULL, &tr) == SCHED_OK);
    int core = tr.tasks != NULL ? tr.tasks[task].core : -9;
    run_trace_free(&tr);
    return core;
}

static double avoid_core_1(const SimState *s, int task, int core)
{
    CHECK(near(sim_cost_scales(s).bytes, 1) && near(sim_cost_scales(s).time, 3.25));
    (void)task;
    return core == 1 ? 10.0 : 0.0;
}

static double nan_move(const SimState *s, int task, int core)
{
    (void)s;
    (void)task;
    (void)core;
    return (double)NAN;
}

static void test_each_term_changes_the_choice(void)
{
    /* One task: core 0 takes 2 at power 3, core 1 takes 3 at power 1.
     * Mean time 2.5, mean energy 4.5. */
    static const double one[1][MAXC] = {{2, 3}};
    static double rank1[1] = {1};
    static double lft[1] = {2};
    Dag d = {1, 0, off_one, none, off_one, none, NULL, NULL, NULL, rank1};
    CostParams cp = {0, 0, 0, 0, NULL};
    est_tab = one;
    power_tab[0] = 3;
    CHECK(core_of(&d, 2, &cp, 0) == 0); /* 0.8 < 1.2 */
    cp.beta = 1;
    CHECK(core_of(&d, 2, &cp, 0) == 1); /* 0.8 + 6/4.5 > 1.2 + 3/4.5 */
    cp.delta = 2;
    CHECK(core_of(&d, 2, &cp, 0) == 1); /* no deadline yet */
    d.deadline = lft;
    CHECK(core_of(&d, 2, &cp, 0) == 0); /* core 1 is late by 1: + 2/2.5 */
    power_tab[0] = 1;

    /* Equal cost: the smaller core id. */
    static const double tie[1][MAXC] = {{5, 3, 3}};
    const CostParams zero = {0, 0, 0, 0, NULL};
    est_tab = tie;
    CHECK(core_of(&d, 3, &zero, 0) == 1);

    /* 0 -> 1, 2 bytes (0.5 time). Task 0 on core 0 until 1; task 1 finishes at 5
     * there, at 4.5 on core 1. Mean time 3.25; moving costs 2 bytes / mean 1. */
    static const double two[2][MAXC] = {{1, 5}, {4, 3}};
    static int soff[3] = {0, 1, 1};
    static int succ[1] = {1};
    static int poff[3] = {0, 0, 1};
    static int pred[1] = {0};
    static double bytes[1] = {2};
    static double rank2[2] = {2, 1};
    Dag c = {2, 1, soff, succ, poff, pred, bytes, NULL, NULL, rank2};
    est_tab = two;
    cp = zero;
    CHECK(core_of(&c, 2, &cp, 1) == 1);
    cp.gamma = 0.1; /* 0.2 > 0.5 / 3.25 = 0.154 */
    CHECK(core_of(&c, 2, &cp, 1) == 0);
    cp.gamma = 0.07; /* 0.14 < 0.154 */
    CHECK(core_of(&c, 2, &cp, 1) == 1);
    cp.move = avoid_core_1;
    CHECK(core_of(&c, 2, &cp, 1) == 0);
}

/* ---- 40 tasks: edges u -> 2u+1, 2u+2, u+5 (as test_trace.c), 3 task types ---- */
enum { BV = 40, BE = 3 * BV, BC = 4, BT = 3, LOGCAP = 16384 };
static int b_soff[BV + 1], b_succ[BE], b_poff[BV + 1], b_pred[BE], b_type[BV];
static double b_bytes[BE], b_rank[BV];

static int has_edge(int u, int w)
{
    return u >= 0 && u < w && w < BV && (w == 2 * u + 1 || w == 2 * u + 2 || w == u + 5);
}

static Dag big_dag(void)
{
    int ns = 0;
    int np = 0;
    for (int u = 0; u < BV; u++) {
        b_soff[u] = ns;
        b_poff[u] = np;
        b_rank[u] = (double)(BV - u);
        b_type[u] = u % BT;
        for (int w = 0; w < BV; w++) {
            if (has_edge(u, w)) {
                b_bytes[ns] = (double)(1 + ns % 9);
                b_succ[ns++] = w;
            }
            if (has_edge(w, u)) {
                b_pred[np++] = w;
            }
        }
    }
    b_soff[BV] = ns;
    b_poff[BV] = np;
    Dag d = {BV, ns, b_soff, b_succ, b_poff, b_pred, b_bytes, b_type, NULL, b_rank};
    return d;
}

static size_t log_of(const Config *cfg, const RunOptions *opts, char *buf)
{
    FILE *f = tmpfile();
    size_t n = 0;
    CHECK(f != NULL);
    if (f != NULL) {
        Result r;
        CHECK(run_with(cfg, opts, &r, f, NULL) == SCHED_OK);
        if (fseek(f, 0, SEEK_SET) == 0) {
            n = fread(buf, 1, LOGCAP, f);
        }
        (void)fclose(f);
    }
    CHECK(n > 0 && n < LOGCAP);
    return n;
}

static int same_log(const Config *a, const RunOptions *oa, const Config *b, const RunOptions *ob)
{
    static char la[LOGCAP];
    static char lb[LOGCAP];
    size_t na = log_of(a, oa, la);
    size_t nb = log_of(b, ob, lb);
    return na == nb && memcmp(la, lb, na) == 0;
}

static void test_zero_weights_are_eft(void)
{
    static const double sigma[3] = {0.0, 0.3, 0.8};
    Dag d = big_dag();
    est_tab = NULL;
    for (int wait = 0; wait <= 1; wait++) {
        const CostParams cp = {0, 0, 0, wait, NULL};
        const Policy w = sched_policy_weighted(&cp);
        const Policy *eft = wait ? &sched_policy_eft_wait : &sched_policy_eft;
        for (int g = 0; g < 3; g++) {
            for (uint64_t seed = 1; seed <= 5; seed++) {
                Config a = {&d, 1, BC - 1, seed, sigma[g], &w, NULL};
                Config b = a;
                b.policy = eft;
                CHECK(same_log(&a, NULL, &b, NULL));
            }
        }
    }
}

/* ---- EMA ---- */
enum { CHAIN = 9 };

/* A chain on one core. est_ema / est of task k shows what was learned before it. */
static void test_ema_follows_closed_form(void)
{
    static const double est[CHAIN][MAXC] = {{3}, {5}, {2}, {0}, {7}, {3}, {4}, {6}, {5}};
    static int soff[CHAIN + 1];
    static int succ[CHAIN];
    static int poff[CHAIN + 1];
    static int pred[CHAIN];
    static int type[CHAIN];
    static double rank[CHAIN];
    static const double bias[2] = {2.0, 0.5};
    const RunOptions o = {0.25, bias, 2, NULL, NULL};
    for (int i = 0; i < CHAIN; i++) {
        soff[i] = i;
        succ[i] = i + 1;
        poff[i] = i > 0 ? i - 1 : 0;
        pred[i] = i;
        type[i] = i % 2;
    }
    soff[CHAIN] = CHAIN - 1;
    poff[CHAIN] = CHAIN - 1;
    Dag d = {CHAIN, CHAIN - 1, soff, succ, poff, pred, NULL, type, NULL, rank};
    Config cfg = {&d, 1, 0, 1, 0.0, &sched_policy_eft, NULL};
    est_tab = est;
    for (int again = 0; again < 2; again++) { /* the second run starts from 1.0 again */
        Result r;
        RunTrace tr;
        int n[2] = {0, 0};
        CHECK(run_with(&cfg, &o, &r, NULL, &tr) == SCHED_OK);
        for (int i = 0; tr.tasks != NULL && i < CHAIN; i++) {
            const TaskTrace *t = &tr.tasks[i];
            const double b = bias[type[i]];
            CHECK(near(t->est_ema, t->est * (b + (1 - b) * pow(0.75, n[type[i]]))));
            CHECK(near(t->finish - t->start, t->est * b) && near(t->bias, b));
            n[type[i]] += est[i][0] > 0; /* task 3 has a zero estimate: nothing learned */
        }
        run_trace_free(&tr);
    }
}

/* One task after another, each on its own core. What a P-core learns, every other
 * P-core uses and no E-core does, and the other way round; types stay apart. */
static void test_ema_is_shared_by_kind(void)
{
    enum { N = 6, NC = 4 };
    static int soff[N + 1] = {0, 1, 2, 3, 4, 5, 5};
    static int succ[N - 1] = {1, 2, 3, 4, 5};
    static int poff[N + 1] = {0, 0, 1, 2, 3, 4, 5};
    static int pred[N - 1] = {0, 1, 2, 3, 4};
    static int type[N] = {0, 0, 0, 0, 1, 0};
    static const int core_off[NC + 1] = {0, 1, 3, 4, 6};
    static const int seq[N] = {0, 2, 4, 1, 3, 5}; /* cores 0, 2, 1, 3, 1, 3 for tasks 0..5 */
    static const StaticSchedule table = {N, NC, core_off, seq};
    static const double bias[2 * NC] = {3, 3, 2, 2, 5, 5, 5, 5};
    /* ratio before each task, lambda = 0.5 */
    static const double by_kind[N] = {1, 1, 2, 1.5, 1, 1.75};  /* 2P + 2E */
    static const double one_kind[N] = {1, 2, 2, 2.5, 1, 2.25}; /* 4P or 4E */
    const Dag d = {N, N - 1, soff, succ, poff, pred, NULL, type, NULL, NULL};
    const RunOptions o = {.ema_lambda = 0.5, .bias = bias, .n_types = 2};
    est_tab = NULL;
    for (int n_p = 0; n_p <= NC; n_p += 2) {
        const Config cfg = {&d, n_p, NC - n_p, 1, 0.0, NULL, &table};
        const double *want = n_p == 2 ? by_kind : one_kind;
        Result r;
        RunTrace tr;
        CHECK(run_with(&cfg, &o, &r, NULL, &tr) == SCHED_OK);
        for (int i = 0; tr.tasks != NULL && i < N; i++) {
            CHECK(near(tr.tasks[i].est_ema, tr.tasks[i].est * want[i]));
        }
        run_trace_free(&tr);
    }
}

static void test_ema_without_error_changes_nothing(void)
{
    Dag d = big_dag();
    const RunOptions o = {0.3, NULL, BT, NULL, NULL};
    Config cfg = {&d, 1, BC - 1, 1, 0.0, &sched_policy_eft_wait, NULL};
    est_tab = NULL;
    est_scale = 0.1;
    CHECK(same_log(&cfg, &o, &cfg, NULL));
    Result r;
    RunTrace tr;
    CHECK(run_with(&cfg, &o, &r, NULL, &tr) == SCHED_OK);
    for (int i = 0; i < tr.v; i++) { /* exactly: no drift from rounding */
        const TaskTrace *t = &tr.tasks[i];
        CHECK(!(t->est_ema < t->est) && !(t->est < t->est_ema));
    }
    run_trace_free(&tr);
    est_scale = 1.0;
}

/* Estimates off by a factor 2: EMA must get closer to the noise-free truth. */
static void test_ema_reduces_error(void)
{
    double bias[BT * BC];
    for (int k = 0; k < BT * BC; k++) {
        bias[k] = 2.0;
    }
    Dag d = big_dag();
    const RunOptions o = {0.2, bias, BT, NULL, NULL};
    double err_raw = 0;
    double err_ema = 0;
    est_tab = NULL;
    for (uint64_t seed = 1; seed <= 20; seed++) {
        Config cfg = {&d, 1, BC - 1, seed, 0.3, &sched_policy_eft, NULL};
        Result r;
        RunTrace tr;
        CHECK(run_with(&cfg, &o, &r, NULL, &tr) == SCHED_OK);
        for (int i = 0; i < tr.v; i++) {
            const TaskTrace *t = &tr.tasks[i];
            err_raw += fabs(t->est - t->est * t->bias);
            err_ema += fabs(t->est_ema - t->est * t->bias);
        }
        run_trace_free(&tr);
    }
    CHECK(err_raw > 0 && err_ema < 0.9 * err_raw);
}

/* ---- errors ---- */
static int run_rc(const Dag *d, const Policy *p, const RunOptions *o)
{
    Config cfg = {d, 1, BC - 1, 1, 0.0, p, NULL};
    Result r;
    RunTrace tr;
    int rc = run_with(&cfg, o, &r, NULL, &tr);
    CHECK(rc == SCHED_OK || tr.tasks == NULL);
    run_trace_free(&tr);
    return rc;
}

static int wrapped_select(const SimState *s, int task, void *ctx)
{
    static const CostParams cp = {0, 0, 0, 0, NULL};
    (void)ctx;
    return sched_policy_weighted(&cp).select_core(s, task, (void *)&cp);
}

static void test_errors(void)
{
    static const double bad[3] = {-1, (double)NAN, (double)INFINITY};
    Dag d = big_dag();
    est_tab = NULL;
    const CostParams ok = {1, 1, 1, 1, NULL};
    const Policy pol = sched_policy_weighted(&ok);
    CHECK(run_rc(&d, &pol, NULL) == SCHED_OK);
    const RunOptions full = {1, NULL, BT, NULL, NULL};
    const RunOptions over = {1.5, NULL, BT, NULL, NULL};
    CHECK(run_rc(&d, &pol, &full) == SCHED_OK && run_rc(&d, &pol, &over) == SCHED_ERR_ARG);

    for (int k = 0; k < 3; k++) {
        CostParams p[3] = {ok, ok, ok};
        p[0].beta = bad[k];
        p[1].gamma = bad[k];
        p[2].delta = bad[k];
        for (int m = 0; m < 3; m++) {
            Policy w = sched_policy_weighted(&p[m]);
            CHECK(run_rc(&d, &w, NULL) == SCHED_ERR_ARG);
        }
        RunOptions o = {bad[k], NULL, BT, NULL, NULL};
        CHECK(run_rc(&d, &pol, &o) == SCHED_ERR_ARG);
        double bias[BT * BC];
        for (int i = 0; i < BT * BC; i++) {
            bias[i] = 1.0;
        }
        RunOptions ob = {0, bias, BT, NULL, NULL};
        CHECK(run_rc(&d, &pol, &ob) == SCHED_OK);
        bias[BT * BC - 1] = bad[k];
        CHECK(run_rc(&d, &pol, &ob) == SCHED_ERR_ARG);
        bias[BT * BC - 1] = 0;
        CHECK(run_rc(&d, &pol, &ob) == SCHED_ERR_ARG);
    }
    Policy null_ctx = sched_policy_weighted(NULL);
    CHECK(run_rc(&d, &null_ctx, NULL) == SCHED_ERR_ARG);

    /* Task types only matter once EMA or bias uses them. */
    const RunOptions off = {0, NULL, 0, NULL, NULL};
    const RunOptions few = {0.2, NULL, BT - 1, NULL, NULL};
    const RunOptions zero = {0.2, NULL, 0, NULL, NULL};
    CHECK(run_rc(&d, &sched_policy_rr, &off) == SCHED_OK);
    CHECK(run_rc(&d, &sched_policy_rr, &few) == SCHED_ERR_ARG);
    CHECK(run_rc(&d, &sched_policy_rr, &zero) == SCHED_ERR_ARG);
    b_type[3] = -1;
    const RunOptions all = {0.2, NULL, BT, NULL, NULL};
    CHECK(run_rc(&d, &sched_policy_rr, NULL) == SCHED_OK);
    CHECK(run_rc(&d, &sched_policy_rr, &all) == SCHED_ERR_ARG);
    d.task_type = NULL;
    const RunOptions one_type = {0.2, NULL, 1, NULL, NULL};
    CHECK(run_rc(&d, &sched_policy_rr, &one_type) == SCHED_OK);

    /* Never pick a core by accident. */
    Policy wrapped = sched_policy_eft;
    wrapped.select_core = wrapped_select;
    CHECK(run_rc(&d, &wrapped, NULL) == SCHED_ERR_VALUE);
    const CostParams nan_cost = {0, 1, 0, 0, nan_move};
    Policy np = sched_policy_weighted(&nan_cost);
    CHECK(run_rc(&d, &np, NULL) == SCHED_ERR_VALUE);
    power_tab[BC - 1] = -1; /* bad energy on some core, even one never chosen */
    CHECK(run_rc(&d, &pol, NULL) == SCHED_ERR_VALUE);
    power_tab[BC - 1] = (double)INFINITY;
    CHECK(run_rc(&d, &pol, NULL) == SCHED_ERR_VALUE);
    power_tab[BC - 1] = 1;
    d.rank_u = NULL;
    CHECK(run_rc(&d, &pol, NULL) == SCHED_ERR_VALUE);
}

int main(void)
{
    test_formula();
    test_each_term_changes_the_choice();
    test_zero_weights_are_eft();
    test_ema_follows_closed_form();
    test_ema_is_shared_by_kind();
    test_ema_without_error_changes_nothing();
    test_ema_reduces_error();
    test_errors();
    CHECK(b_calls == 0);
    if (failures != 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
