/*
 * test_engine_rr.c — engine + Round-Robin on a hard-coded 5-node, 2-core graph
 * (D2 acceptance: the event log must equal the hand calculation line by line).
 *
 * B's cost model is replaced by fixed test doubles defined below:
 *   time(task, core)  = base[task] * (core == 0 ? 1 : 2)
 *   energy            = dur * (core == 0 ? 2 : 1)
 *   comm(src,dst,B)   = 0 if same core else B / 10
 * DAG: 0 -> {1, 2} -> 3 -> 4
 */
#include "sched_policies.h"
#include "scheduler.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- B test doubles ---- */
static const double base[5] = {4, 3, 5, 2, 3};

double est_time(int task, int core)
{
    return base[task] * (core == 0 ? 1.0 : 2.0);
}
double actual_time(int task, int core)
{
    return est_time(task, core);
}
double energy(int task, int core, double dur)
{
    (void)task;
    return dur * (core == 0 ? 2.0 : 1.0);
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : bytes / 10.0;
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

/* ---- graph ---- */
static int succ_off[6] = {0, 2, 3, 4, 5, 5};
static int succ[5] = {1, 2, 3, 3, 4};
static int pred_off[6] = {0, 0, 1, 2, 4, 5};
static int pred[5] = {0, 0, 1, 2, 3};
static double edge_data[5] = {20, 40, 20, 20, 10};
static double deadline[5] = {10, 10, 10, 10, 19.5};

static Dag make_dag(void)
{
    Dag d = {5, 5, succ_off, succ, pred_off, pred, edge_data, NULL, NULL, NULL};
    return d;
}

/* Hand-derived: makespan 20, energy 34, 3 migrations. */
static const char expected_log[] = "t=0.000 DISPATCH task=0 core=0 start=0.000 finish=4.000\n"
                                   "t=4.000 FINISH task=0 core=0\n"
                                   "t=4.000 DISPATCH task=1 core=1 start=6.000 finish=12.000\n"
                                   "t=4.000 DISPATCH task=2 core=0 start=4.000 finish=9.000\n"
                                   "t=9.000 FINISH task=2 core=0\n"
                                   "t=12.000 FINISH task=1 core=1\n"
                                   "t=12.000 DISPATCH task=3 core=1 start=12.000 finish=16.000\n"
                                   "t=16.000 FINISH task=3 core=1\n"
                                   "t=16.000 DISPATCH task=4 core=0 start=17.000 finish=20.000\n"
                                   "t=20.000 FINISH task=4 core=0\n";

static uint64_t bits(double x)
{
    uint64_t u;
    memcpy(&u, &x, sizeof u);
    return u;
}

static int run_logged(const Config *cfg, Result *res, char *buf, size_t cap)
{
    FILE *f = tmpfile();
    if (f == NULL) {
        return SCHED_ERR_IO;
    }
    int rc = run(cfg, res, f);
    size_t n = 0;
    if (fseek(f, 0, SEEK_SET) == 0) {
        n = fread(buf, 1, cap - 1, f);
    }
    buf[n] = '\0';
    (void)fclose(f);
    return rc;
}

static void test_five_node_log(void)
{
    Dag d = make_dag();
    Config cfg = {&d, 2, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result r = {0, 0, 0, 0, 0};
    char log[2048] = {0};
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(strcmp(log, expected_log) == 0);
    if (strcmp(log, expected_log) != 0) {
        (void)fprintf(stderr, "--- actual log ---\n%s------------------\n", log);
    }
    CHECK(fabs(r.makespan - 20.0) < 1e-9);
    CHECK(fabs(r.energy - 34.0) < 1e-9);
    CHECK(r.migrations == 3);
    CHECK(r.deadline_miss == 0);
    CHECK(r.sched_time_us >= 0.0);
}

/* Task 0 lists its successors as 4, 3, 2, 1, so that is the order in which they become
 * ready. First ready first served, not by id: 1 must wait. Cores rotate with the number
 * of dispatches (1 so far => core 1), not with the id: 3 goes to core 2. Hand-derived. */
static void test_rr_order_and_rotation(void)
{
    int so[6] = {0, 4, 4, 4, 4, 4};
    int sc[4] = {4, 3, 2, 1};
    int po[6] = {0, 0, 1, 2, 3, 4};
    int pc[4] = {0, 0, 0, 0};
    Dag d = {5, 4, so, sc, po, pc, NULL, NULL, NULL, NULL};
    Config cfg = {&d, 1, 2, 1, 0.0, &sched_policy_rr, NULL};
    Result r = {0, 0, 0, 0, 0};
    char log[2048] = {0};
    static const char expect[] = "t=0.000 DISPATCH task=0 core=0 start=0.000 finish=4.000\n"
                                 "t=4.000 FINISH task=0 core=0\n"
                                 "t=4.000 DISPATCH task=4 core=1 start=4.000 finish=10.000\n"
                                 "t=4.000 DISPATCH task=3 core=2 start=4.000 finish=8.000\n"
                                 "t=4.000 DISPATCH task=2 core=0 start=4.000 finish=9.000\n"
                                 "t=8.000 FINISH task=3 core=2\n"
                                 "t=8.000 DISPATCH task=1 core=2 start=8.000 finish=14.000\n"
                                 "t=9.000 FINISH task=2 core=0\n"
                                 "t=10.000 FINISH task=4 core=1\n"
                                 "t=14.000 FINISH task=1 core=2\n";
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(strcmp(log, expect) == 0);
    if (strcmp(log, expect) != 0) {
        (void)fprintf(stderr, "--- actual RR log ---\n%s---------------------\n", log);
    }
}

/* sched_time_us is the time of all decisions, in microseconds. A policy that takes a
 * known time per decision gives a lower limit, the whole run() an upper one; both are
 * measured on the same clock, so a slow machine does not matter. */
enum { SPIN_US = 200 };
static int spins;

static double now_us(void)
{
    struct timespec t = {0, 0};
    CHECK(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

static int slow_select(const SimState *s, int task, void *ctx)
{
    const double until = now_us() + SPIN_US;
    while (now_us() < until) {
    }
    spins++;
    return sched_policy_rr.select_core(s, task, ctx);
}

static void test_sched_time(void)
{
    Dag d = make_dag();
    Policy slow = sched_policy_rr;
    slow.select_core = slow_select;
    Config cfg = {&d, 2, 0, 1, 0.0, &slow, NULL};
    Result r = {0, 0, 0, 0, 0};
    const double before = now_us();
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    const double outside = now_us() - before;
    CHECK(spins == 5);
    CHECK(r.sched_time_us > 0.99 * SPIN_US * spins && r.sched_time_us < 1.01 * outside);
}

static void test_deadline_and_null_log(void)
{
    Dag d = make_dag();
    d.deadline = deadline; /* task 4 finishes at 20 > 19.5 */
    Config cfg = {&d, 1, 1, 1, 0.0, &sched_policy_rr, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    CHECK(r.deadline_miss >= 1);
}

static void test_determinism(void)
{
    Dag d = make_dag();
    Config cfg = {&d, 2, 0, 7, 0.0, &sched_policy_rr, NULL};
    Result a = {0, 0, 0, 0, 0};
    Result b = {0, 0, 0, 0, 0};
    char la[2048] = {0};
    char lb[2048] = {0};
    CHECK(run_logged(&cfg, &a, la, sizeof la) == SCHED_OK);
    CHECK(run_logged(&cfg, &b, lb, sizeof lb) == SCHED_OK);
    CHECK(strcmp(la, lb) == 0);
    /* sched_time_us is wall-clock and excluded from reproducibility checks. */
    CHECK(bits(a.makespan) == bits(b.makespan));
    CHECK(bits(a.energy) == bits(b.energy));
    CHECK(a.migrations == b.migrations && a.deadline_miss == b.deadline_miss);
}

static void test_single_task_and_cores(void)
{
    int so[2] = {0, 0};
    int po[2] = {0, 0};
    Dag d = {1, 0, so, NULL, po, NULL, NULL, NULL, NULL, NULL};
    Config cfg = {&d, 0, 1, 1, 0.0, &sched_policy_rr, NULL}; /* one E-core only */
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    CHECK(fabs(r.makespan - 4.0) < 1e-9); /* base 4, core 0 has factor 1 */
    CHECK(r.migrations == 0);
}

static void test_bad_arguments(void)
{
    Dag d = make_dag();
    Config cfg = {&d, 2, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(NULL, &r, NULL) == SCHED_ERR_ARG);
    CHECK(run(&cfg, NULL, NULL) == SCHED_ERR_ARG);
    cfg.n_p = 0;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG); /* no cores */
    cfg.n_p = -1;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.n_p = 2;
    cfg.sigma = -1.0;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.sigma = NAN;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.sigma = 0.0;
    int off[3] = {0, 3, 5};
    int seq[5] = {0, 1, 3, 2, 4};
    StaticSchedule tbl = {5, 2, off, seq};
    cfg.table = &tbl; /* table mode must not be combined with another policy */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.table = NULL;

    int bad_succ[5] = {1, 2, 3, 9, 4}; /* out-of-range successor */
    Dag bad = make_dag();
    bad.succ = bad_succ;
    cfg.dag = &bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    int bad_pred[5] = {0, 0, 1, 1, 3}; /* pred list disagrees with succ list */
    bad = make_dag();
    bad.pred = bad_pred;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    Policy no_prio = {"bad", NULL, NULL, NULL, NULL};
    cfg.dag = &d;
    cfg.policy = &no_prio;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
}

static void test_cycle_is_deadlock(void)
{
    /* 0 -> 1 -> 0: no entry task, nothing can ever run. */
    int so[3] = {0, 1, 2};
    int sc[2] = {1, 0};
    int po[3] = {0, 1, 2};
    int pc[2] = {1, 0};
    Dag d = {2, 2, so, sc, po, pc, NULL, NULL, NULL, NULL};
    Config cfg = {&d, 1, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_DEADLOCK);

    /* 0, 1 and 2 run; 3 -> 4 -> 3 never can. */
    int so5[6] = {0, 0, 0, 0, 1, 2};
    int sc5[2] = {4, 3};
    int po5[6] = {0, 0, 0, 0, 1, 2};
    int pc5[2] = {4, 3};
    Dag part = {5, 2, so5, sc5, po5, pc5, NULL, NULL, NULL, NULL};
    cfg.dag = &part;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_DEADLOCK);
}

/* A policy that never picks a core must not stall the simulation. */
static double flat_prio(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return 0.0;
}
static int always_defer(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return -1;
}
static int bad_core(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return 99;
}

static void test_defer_guard_and_bad_policy(void)
{
    Dag d = make_dag();
    Policy defer = {"defer", flat_prio, always_defer, NULL, NULL};
    Config cfg = {&d, 2, 0, 1, 0.0, &defer, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    CHECK(r.makespan > 0.0);

    Policy bad = {"bad-core", flat_prio, bad_core, NULL, NULL};
    cfg.policy = &bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_VALUE);
}

static void test_accessors_reject_bad_input(void)
{
    CHECK(sim_now(NULL) < 1e-12);
    CHECK(sim_dag(NULL) == NULL);
    CHECK(sim_n_cores(NULL) == 0);
    CHECK(sim_core_busy(NULL, 0) == 1);
    CHECK(sim_core_is_perf(NULL, 0) == 0);
    CHECK(isinf(sim_core_free_at(NULL, 0)));
    CHECK(sim_task_core(NULL, 0) == -1);
    CHECK(isinf(sim_task_finish(NULL, 0)));
    CHECK(isinf(sim_data_ready(NULL, 0, 0)));
    CHECK(isinf(sim_eft(NULL, 0, 0)));
}

/* G4: tasks 0 and 3 both finish at t=4. Deciding once after both events lets the
 * higher-ranked task 2 take the fast core 0 (makespan 10); deciding after each
 * event would hand core 0 to task 1 first (makespan 14). Hand-derived. */
static void test_g4_simultaneous_events(void)
{
    int so[5] = {0, 1, 1, 1, 2};
    int sc[2] = {1, 2};
    int po[5] = {0, 0, 1, 2, 2};
    int pc[2] = {0, 3};
    double rank[4] = {10, 1, 5, 8};
    Dag d = {4, 2, so, sc, po, pc, NULL, NULL, NULL, rank};
    Config cfg = {&d, 2, 0, 1, 0.0, &sched_policy_eft, NULL};
    Result r = {0, 0, 0, 0, 0};
    char log[2048] = {0};
    static const char expect[] = "t=0.000 DISPATCH task=0 core=0 start=0.000 finish=4.000\n"
                                 "t=0.000 DISPATCH task=3 core=1 start=0.000 finish=4.000\n"
                                 "t=4.000 FINISH task=0 core=0\n"
                                 "t=4.000 FINISH task=3 core=1\n"
                                 "t=4.000 DISPATCH task=2 core=0 start=4.000 finish=9.000\n"
                                 "t=4.000 DISPATCH task=1 core=1 start=4.000 finish=10.000\n"
                                 "t=9.000 FINISH task=2 core=0\n"
                                 "t=10.000 FINISH task=1 core=1\n";
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(strcmp(log, expect) == 0);
    if (strcmp(log, expect) != 0) {
        (void)fprintf(stderr, "--- actual G4 log ---\n%s---------------------\n", log);
    }
    CHECK(fabs(r.makespan - 10.0) < 1e-9);
}

int main(void)
{
    test_five_node_log();
    test_rr_order_and_rotation();
    test_sched_time();
    test_g4_simultaneous_events();
    test_deadline_and_null_log();
    test_determinism();
    test_single_task_and_cores();
    test_bad_arguments();
    test_cycle_is_deadlock();
    test_defer_guard_and_bad_policy();
    test_accessors_reject_bad_input();
    if (failures != 0) {
        (void)fprintf(stderr, "test_engine_rr: %d check(s) failed\n", failures);
        return 1;
    }
    (void)puts("test_engine_rr: all checks passed");
    return 0;
}
