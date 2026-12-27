/*
 * test_alloc.c — memory behaviour of run_with(), with every allocation call of the
 * library going through the wrappers below (ld --wrap, see tests/CMakeLists.txt):
 *  - no allocation once the simulation has started, in any function it calls
 *    (scripts/ci/check_no_malloc_in_loop.sh only reads the loop's own text);
 *  - each allocation in turn fails: SCHED_ERR_NOMEM, nothing leaked, outputs zero.
 */
#include "sched_cost.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "sched_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int n_allocs;  /* calls since reset() */
static int fail_at;   /* which call fails, from 1; 0 = none */
static int n_live;    /* blocks not yet freed */
static int est_calls; /* calls of est_time() since reset() */
static int at_start;  /* n_allocs at the first of them */

static void reset(int fail)
{
    n_allocs = 0;
    fail_at = fail;
    est_calls = 0;
    at_start = -1;
}

/* NOLINTBEGIN(bugprone-reserved-identifier): the names ld --wrap prescribes */
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t n, size_t size);
void *__wrap_realloc(void *p, size_t n);
void __wrap_free(void *p);

static void *count(void *p, int is_new)
{
    n_live += p != NULL && is_new;
    return p;
}

void *__wrap_malloc(size_t n)
{
    return ++n_allocs == fail_at ? NULL : count(__real_malloc(n), 1);
}

void *__wrap_calloc(size_t n, size_t size)
{
    return ++n_allocs == fail_at ? NULL : count(__real_calloc(n, size), 1);
}

void *__wrap_realloc(void *p, size_t n)
{
    return ++n_allocs == fail_at ? NULL : count(__real_realloc(p, n), p == NULL);
}

void __wrap_free(void *p)
{
    n_live -= p != NULL;
    __real_free(p);
}
/* NOLINTEND(bugprone-reserved-identifier) */

/* ---- B test doubles ---- */
double est_time(int task, int core)
{
    if (est_calls++ == 0) {
        at_start = n_allocs;
    }
    return 1.0 + (double)((task * 3 + core * 2) % 5);
}
double actual_time(int task, int core)
{
    return est_time(task, core);
}
double energy(int task, int core, double dur)
{
    (void)task;
    (void)core;
    return dur;
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : 1.0 + bytes;
}
double cost(const SimState *s, int task, int core)
{
    return sim_eft(s, task, core);
}
void ema_update(int task, int core, double actual)
{
    (void)task;
    (void)core;
    (void)actual;
}

/* ---- 0 -> {1, 2, 3} -> 4 on three cores; one run per mode of the engine ---- */
static int succ_off[6] = {0, 3, 4, 5, 6, 6};
static int succ[6] = {1, 2, 3, 4, 4, 4};
static int pred_off[6] = {0, 0, 1, 2, 3, 6};
static int pred[6] = {0, 0, 0, 1, 2, 3};
static double bytes[6] = {1, 2, 3, 3, 2, 1};
static int type[5] = {0, 1, 0, 1, 0};
static double deadline[5] = {5, 9, 9, 9, 12};
static double rank_u[5] = {9, 6, 5, 4, 1};
static const Dag dag = {5, 6, succ_off, succ, pred_off, pred, bytes, type, deadline, rank_u};
static const int core_off[4] = {0, 2, 4, 5};
static const int seq[5] = {0, 1, 2, 4, 3};
static const StaticSchedule table = {5, 3, core_off, seq};
static const double bias[6] = {1.2, 0.8, 1, 1, 1.5, 0.7};
static const RunOptions with_ema = {0.3, bias, 2, NULL, NULL};
static const CostParams params = {1, 1, 1, 1, NULL};

static const double oct_cost[15] = {4, 4, 4, 1, 1, 1, 2, 2, 2, 3, 3, 3, 0, 0, 0};
static const double oct_rank[5] = {4, 1, 2, 3, 0};
static const PeftOct oct = {5, 3, oct_cost, oct_rank};
static const double not_before[5] = {2, 0, 9, 30, 20};

enum { TABLE_HELD = 6, N_MODES = 7 };

static int run_mode(int mode, const RunOptions *opts, Result *r, FILE *log, RunTrace *tr)
{
    const Policy weighted = sched_policy_weighted(&params);
    const Policy peft = sched_policy_peft(&oct, 1);
    const Policy *pols[N_MODES] = {
        NULL, &sched_policy_rr, &sched_policy_eft, &sched_policy_eft_wait, &weighted, &peft, NULL};
    Config cfg = {&dag, 1, 2, 7, 0.4, pols[mode], pols[mode] == NULL ? &table : NULL};
    RunOptions held = {0, NULL, 0, not_before, NULL};
    if (mode == TABLE_HELD) {
        if (opts != NULL) {
            held = *opts;
            held.not_before = not_before;
        }
        opts = &held;
    }
    return run_with(&cfg, opts, r, log, tr);
}

/* No trace here: sched_policy_weighted calls est_time() to build its scales, before
 * the trace is allocated. Every other allocation comes before the first call. */
static void test_no_alloc_after_start(void)
{
    FILE *log = fopen("/dev/null", "w");
    CHECK(log != NULL);
    for (int mode = 0; mode < N_MODES && log != NULL; mode++) {
        for (int ema = 0; ema < 2; ema++) {
            Result r;
            reset(0);
            CHECK(run_mode(mode, ema ? &with_ema : NULL, &r, log, NULL) == SCHED_OK);
            CHECK(est_calls >= dag.v && at_start > 0); /* else the wrappers are not in use */
            CHECK(n_allocs == at_start);
            CHECK(n_live == 0);
        }
    }
    if (log != NULL) {
        (void)fclose(log);
    }
}

static void test_each_alloc_fails(void)
{
    for (int mode = 0; mode < N_MODES; mode++) {
        int rc = SCHED_ERR_NOMEM;
        int k = 0;
        while (rc != SCHED_OK && k < 1000) {
            Result r;
            RunTrace tr;
            memset(&r, 0x25, sizeof r); /* positive garbage */
            memset(&tr, 0xA5, sizeof tr);
            reset(++k);
            rc = run_mode(mode, &with_ema, &r, NULL, &tr);
            if (n_allocs < k) { /* the run needs fewer than k, so nothing failed */
                CHECK(rc == SCHED_OK && tr.v == dag.v && r.makespan > 0);
                run_trace_free(&tr);
            } else {
                CHECK(rc == SCHED_ERR_NOMEM);
                CHECK(r.makespan <= 0 && r.energy <= 0 && r.sched_time_us <= 0);
                CHECK(r.migrations == 0 && r.deadline_miss == 0);
                CHECK(tr.tasks == NULL && tr.cores == NULL && tr.transfers == NULL && tr.v == 0);
            }
            CHECK(n_live == 0);
            n_live = 0;
        }
        CHECK(rc == SCHED_OK && k > 10); /* state, noise, heaps, trace: 10 at the least */
    }
}

int main(void)
{
    test_no_alloc_after_start();
    test_each_alloc_fails();
    if (failures != 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
