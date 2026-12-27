/*
 * test_trace.c — run_traced(): every RunTrace field on a small graph worked out
 * by hand, and consistency on a 40-task graph with noise. The B test doubles
 * here keep quantities apart that would coincide with simpler ones:
 * energy = 2 * duration, communication = 1 + bytes / 2.
 */
#include "sched_cost.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "sched_trace.h"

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

/* ---- B test doubles ---- */
static const double diamond_w[4][2] = {{2, 3}, {3, 5}, {4, 6}, {1, 2}};
static const double tie_w[2][4] = {{9, 4, 4, 7}, {8, 1, 5, 5}};
static int use_diamond;
static int use_tie;
static double time_scale = 1.0; /* 0.7 makes sums of times inexact */
static double power = 2.0;      /* energy per unit of time */
static double comm_bad;         /* not 0: returned for every transfer between cores */

double est_time(int task, int core)
{
    if (use_tie) {
        return tie_w[task][core];
    }
    return use_diamond ? diamond_w[task][core]
                       : time_scale * (1.0 + (double)((task * 7 + core * 5) % 11));
}
double actual_time(int task, int core)
{
    return est_time(task, core);
}
double energy(int task, int core, double dur)
{
    (void)task;
    (void)core;
    return power * dur;
}
double comm_time(int src_core, int dst_core, double bytes)
{
    if (src_core == dst_core) {
        return 0.0;
    }
    return comm_bad < 0.0 || comm_bad > 0.0 || isnan(comm_bad) ? comm_bad : 1.0 + bytes / 2.0;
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

/* ---- helpers ---- */
static int same(double a, double b)
{
    return !(a < b) && !(b < a);
}

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-9 * (1.0 + fabs(b));
}

static int is_zero(const RunTrace *tr)
{
    return tr->tasks == NULL && tr->cores == NULL && tr->transfers == NULL && tr->v == 0 &&
           tr->n_cores == 0 && tr->e == 0;
}

/* ---- hand-computed diamond: 0 -> {1, 2} -> 3, order core 0: 0 1 3, core 1: 2 ---- */
static int d_succ_off[5] = {0, 2, 3, 4, 4};
static int d_succ[4] = {1, 2, 3, 3};
static int d_pred_off[5] = {0, 0, 1, 2, 4};
static int d_pred[4] = {0, 0, 1, 2};
static double d_bytes[4] = {4, 10, 6, 8};
static double d_deadline[4] = {2, 4, 0 /* set to INFINITY */, 19.5};
static int d_core_off[3] = {0, 3, 4};
static int d_seq[4] = {0, 1, 3, 2};
static int d_seq_bad[4] = {1, 0, 3, 2}; /* 1 before its predecessor 0 */

static Dag diamond(void)
{
    Dag d = {4, 4, d_succ_off, d_succ, d_pred_off, d_pred, d_bytes, NULL, NULL, NULL};
    return d;
}

static void test_diamond(void)
{
    static const TaskTrace want[4] = {
        /* ready dispatch start finish data_ready est energy lft core miss est_ema bias */
        {0, 0, 0, 2, 0, 2, 4, 2, 0, 0, 2, 1},
        {2, 2, 2, 5, 2, 3, 6, 4, 0, 1, 3, 1},
        {2, 2, 8, 14, 8, 6, 12, 0, 1, -1, 6, 1},
        {14, 14, 19, 20, 19, 1, 2, 19.5, 0, 1, 1, 1},
    };
    static const CoreTrace want_core[2] = {{6, 5, 9, 12, 1, 3, 7}, {6, 6, 8, 12, 0, 1, 3.5}};
    static const double idle_power[2] = {0.5, 0.25}; /* both cores compute 6 of 20 */
    const RunOptions opts = {0, NULL, 0, NULL, idle_power};
    static const TransferTrace want_edge[4] = {{4, 2, 2, 0, 1, 0, 0},
                                               {10, 2, 8, 0, 2, 0, 1},
                                               {6, 5, 5, 1, 3, 0, 0},
                                               {8, 14, 19, 2, 3, 1, 0}};
    Dag d = diamond();
    d_deadline[2] = (double)INFINITY;
    d.deadline = d_deadline;
    StaticSchedule t = {4, 2, d_core_off, d_seq};
    Config cfg = {&d, 1, 1, 1, 0.0, NULL, &t};
    Result r;
    RunTrace tr;
    use_diamond = 1;
    CHECK(run_with(&cfg, &opts, &r, NULL, &tr) == SCHED_OK);
    CHECK(tr.v == 4 && tr.n_cores == 2 && tr.e == 4);
    if (tr.tasks == NULL) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        const TaskTrace *g = &tr.tasks[i];
        const TaskTrace *w = &want[i];
        CHECK(same(g->ready, w->ready) && same(g->dispatch, w->dispatch));
        CHECK(same(g->start, w->start) && same(g->finish, w->finish));
        CHECK(same(g->data_ready, w->data_ready) && same(g->est, w->est));
        CHECK(same(g->energy, w->energy) && g->core == w->core && g->miss == w->miss);
        CHECK(same(g->est_ema, w->est_ema) && same(g->bias, w->bias));
        CHECK(i == 2 ? isinf(g->lft) : same(g->lft, w->lft));
    }
    for (int j = 0; j < 2; j++) {
        const CoreTrace *g = &tr.cores[j];
        const CoreTrace *w = &want_core[j];
        CHECK(same(g->busy, w->busy) && same(g->wait, w->wait) && same(g->idle, w->idle));
        CHECK(same(g->energy, w->energy) && g->is_perf == w->is_perf && g->n_tasks == w->n_tasks);
        CHECK(same(g->energy_idle, w->energy_idle));
    }
    CHECK(same(tr.energy_idle, 10.5) && same(r.energy, 24)); /* idle energy is kept apart */
    for (int k = 0; k < 4; k++) {
        const TransferTrace *g = &tr.transfers[k];
        const TransferTrace *w = &want_edge[k];
        CHECK(same(g->bytes, w->bytes) && same(g->start, w->start) && same(g->arrive, w->arrive));
        CHECK(g->src == w->src && g->dst == w->dst);
        CHECK(g->src_core == w->src_core && g->dst_core == w->dst_core);
    }
    CHECK(same(tr.transfer_volume, 18) && tr.task_miss == 2 && tr.dag_miss == 1);
    CHECK(same(r.makespan, 20) && r.migrations == 2 && r.deadline_miss == 2);
    run_trace_free(&tr);
    CHECK(is_zero(&tr));
}

/* ---- failures and edge cases leave a trace that is safe to free ---- */
static void test_failures(void)
{
    Dag d = diamond();
    StaticSchedule bad = {4, 2, d_core_off, d_seq_bad};
    Config cfg = {&d, 1, 1, 1, 0.0, NULL, &bad};
    Result r;
    RunTrace tr;
    use_diamond = 1;

    memset(&tr, 0xA5, sizeof tr); /* garbage: *trace is output only */
    CHECK(run_traced(NULL, &r, NULL, &tr) == SCHED_ERR_ARG && is_zero(&tr));
    run_trace_free(&tr);
    memset(&tr, 0xA5, sizeof tr);
    CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_ERR_DEADLOCK && is_zero(&tr));
    run_trace_free(&tr);
    run_trace_free(NULL);

    /* No edges, no deadlines. */
    static int off0[5] = {0, 0, 0, 0, 0};
    Dag flat = {4, 0, off0, d_succ, off0, d_pred, d_bytes, NULL, NULL, NULL};
    Config fc = {&flat, 1, 1, 1, 0.0, &sched_policy_rr, NULL};
    CHECK(run_traced(&fc, &r, NULL, &tr) == SCHED_OK);
    CHECK(tr.e == 0 && tr.v == 4 && same(tr.transfer_volume, 0));
    CHECK(tr.task_miss == -1 && tr.dag_miss == -1);
    run_trace_free(&tr);
}

/* Bad input must fail, not give a plausible schedule. */
static void test_bad_values(void)
{
    static const double bad[3] = {(double)NAN, -1, (double)INFINITY};
    static double lft[4] = {1, 1, 1, 1};
    Dag d = diamond();
    StaticSchedule t = {4, 2, d_core_off, d_seq};
    Config cfg = {&d, 1, 1, 1, 0.0, NULL, &t};
    Result r;
    RunTrace tr;
    use_diamond = 1;
    for (int k = 0; k < 3; k++) {
        comm_bad = bad[k];
        CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_ERR_VALUE && is_zero(&tr));
    }
    comm_bad = 0;
    d.deadline = lft;
    for (int k = 0; k < 4; k++) {
        lft[k] = (double)NAN;
        CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
        lft[k] = -(double)INFINITY;
        CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
        lft[k] = -1; /* odd, but a deadline: always missed */
        CHECK(run(&cfg, &r, NULL) == SCHED_OK && r.deadline_miss >= 1);
        lft[k] = (double)INFINITY;
        CHECK(run(&cfg, &r, NULL) == SCHED_OK && r.deadline_miss == 3 - k);
    }
    /* The table policy, or a copy of it, without a table. */
    Policy copy = sched_policy_table;
    cfg.policy = &sched_policy_table;
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    cfg.table = NULL;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.policy = &copy;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
}

/* ---- 40 tasks: edges u -> 2u+1, 2u+2, u+5 ---- */
enum { BV = 40, BE = 3 * BV, BC = 4, LOGCAP = 16384 };

static int b_succ_off[BV + 1], b_succ[BE], b_pred_off[BV + 1], b_pred[BE];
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
        b_succ_off[u] = ns;
        b_pred_off[u] = np;
        b_rank[u] = (double)(BV - u);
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
    b_succ_off[BV] = ns;
    b_pred_off[BV] = np;
    Dag d = {BV, ns, b_succ_off, b_succ, b_pred_off, b_pred, b_bytes, NULL, NULL, b_rank};
    return d;
}

/* Rebuilds busy, wait and idle of each core from the task rows alone. */
static void check_cores(const RunTrace *tr, double makespan)
{
    int n_total = 0;
    for (int j = 0; j < tr->n_cores; j++) {
        double busy = 0;
        double wait = 0;
        double idle = 0;
        double en = 0;
        double last = 0;
        int n = 0;
        for (;;) {
            const TaskTrace *next = NULL;
            for (int i = 0; i < tr->v; i++) {
                const TaskTrace *t = &tr->tasks[i];
                if (t->core == j && !(t->dispatch < last) &&
                    (next == NULL || t->dispatch < next->dispatch)) {
                    next = t;
                }
            }
            if (next == NULL) {
                break;
            }
            busy += next->finish - next->start;
            wait += next->start - next->dispatch;
            idle += next->dispatch - last;
            en += next->energy;
            last = next->finish;
            n++;
        }
        idle += makespan - last;
        CHECK(near(tr->cores[j].busy, busy) && near(tr->cores[j].wait, wait));
        CHECK(near(tr->cores[j].idle, idle) && near(tr->cores[j].energy, en));
        CHECK(tr->cores[j].n_tasks == n && !(tr->cores[j].idle < 0));
        n_total += n;
    }
    CHECK(n_total == tr->v);
}

static void check_edges(const Dag *d, const RunTrace *tr, const Result *r)
{
    double arrive[BV] = {0};
    double volume = 0;
    int cross = 0;
    for (int k = 0; k < tr->e; k++) {
        const TransferTrace *x = &tr->transfers[k];
        const double comm = comm_time(x->src_core, x->dst_core, x->bytes);
        CHECK(has_edge(x->src, x->dst) && x->dst == d->succ[k]);
        CHECK(x->src_core == tr->tasks[x->src].core && x->dst_core == tr->tasks[x->dst].core);
        CHECK(same(x->start, tr->tasks[x->src].finish) && same(x->arrive, x->start + comm));
        if (arrive[x->dst] < x->arrive) {
            arrive[x->dst] = x->arrive;
        }
        if (x->src_core != x->dst_core) {
            cross++;
            volume += x->bytes;
        }
    }
    CHECK(cross > 0 && cross == r->migrations && near(tr->transfer_volume, volume));
    for (int i = 0; i < tr->v; i++) {
        const TaskTrace *t = &tr->tasks[i];
        CHECK(same(t->data_ready, arrive[i]));
        CHECK(same(t->start, t->dispatch < t->data_ready ? t->data_ready : t->dispatch));
        CHECK(!(t->dispatch < t->ready));
    }
}

static size_t slurp(FILE *f, char *buf)
{
    if (fseek(f, 0, SEEK_SET) != 0) {
        return 0;
    }
    return fread(buf, 1, LOGCAP, f);
}

static void test_noisy_runs(void)
{
    static char la[LOGCAP];
    static char lb[LOGCAP];
    const Policy *pols[3] = {&sched_policy_rr, &sched_policy_eft, &sched_policy_eft_wait};
    Dag d = big_dag();
    use_diamond = 0;
    for (int p = 0; p < 3; p++) {
        for (uint64_t seed = 1; seed <= 5; seed++) {
            Config cfg = {&d, 1, BC - 1, seed, 0.8, pols[p], NULL};
            Result a;
            Result b;
            RunTrace tr;
            FILE *fa = tmpfile();
            FILE *fb = tmpfile();
            CHECK(fa != NULL && fb != NULL);
            if (fa != NULL && fb != NULL) {
                CHECK(run(&cfg, &a, fa) == SCHED_OK);
                CHECK(run_traced(&cfg, &b, fb, &tr) == SCHED_OK);
                /* Tracing must not change the run. */
                size_t na = slurp(fa, la);
                size_t nb = slurp(fb, lb);
                CHECK(na > 0 && na < LOGCAP && na == nb && memcmp(la, lb, na) == 0);
                CHECK(same(a.makespan, b.makespan) && same(a.energy, b.energy));
                CHECK(a.migrations == b.migrations && a.deadline_miss == b.deadline_miss);

                double en = 0;
                int noisy = 0;
                for (int i = 0; i < tr.v; i++) {
                    const TaskTrace *t = &tr.tasks[i];
                    CHECK(same(t->est, est_time(i, t->core)));
                    noisy += !near(t->finish - t->start, t->est);
                    en += t->energy;
                }
                CHECK(noisy > BV / 2 && near(b.energy, en));
                check_cores(&tr, b.makespan);
                check_edges(&d, &tr, &b);
                run_trace_free(&tr);
            }
            if (fa != NULL) {
                (void)fclose(fa);
            }
            if (fb != NULL) {
                (void)fclose(fb);
            }
        }
    }
}

/* Finite inputs whose sums overflow must fail, not end at INFINITY. */
static void test_overflow(void)
{
    static int off0[BV + 1]; /* no edges */
    Dag flat = {BV, 0, off0, b_succ, off0, b_pred, b_bytes, NULL, NULL, NULL};
    Config cfg = {&flat, 1, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result r;
    RunTrace tr;
    use_diamond = 0;
    time_scale = 1e307; /* every task at most 1.1e308, no energy */
    power = 0;
    CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_ERR_VALUE && is_zero(&tr));
    /* Small estimates, actual times 1 and 8 times 2e307: only the last finish overflows. */
    time_scale = 1;
    static const double bias = 2e307;
    const RunOptions opts = {0, &bias, 1, NULL, NULL};
    power = 0;
    flat.v = 2;
    CHECK(run_with(&cfg, &opts, &r, NULL, &tr) == SCHED_ERR_VALUE && is_zero(&tr));
    flat.v = BV;
    /* Task 0 ends at 1e308; task 1 is short but estimated at 8e307. */
    static int types[2] = {0, 1};
    static const double by_type[2] = {10, 1e-300};
    const RunOptions two = {0, by_type, 2, NULL, NULL};
    time_scale = 1e307;
    flat.v = 2;
    flat.task_type = types;
    CHECK(run_with(&cfg, &two, &r, NULL, &tr) == SCHED_ERR_VALUE && is_zero(&tr));
    flat.v = BV;
    time_scale = 1;
    power = 1e307;
    CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_ERR_VALUE && is_zero(&tr));
    power = 2;
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
}

/* Idle power is only reported: same run with and without it, NAN when it is unknown. */
static void test_idle_power(void)
{
    static const double bad[3] = {-1, (double)NAN, (double)INFINITY};
    double p[2] = {0, 3};
    const RunOptions opts = {0, NULL, 0, NULL, p};
    Dag d = diamond();
    StaticSchedule t = {4, 2, d_core_off, d_seq};
    Config cfg = {&d, 1, 1, 1, 0.5, NULL, &t};
    Result a;
    Result b;
    RunTrace tr;
    RunTrace tp;
    use_diamond = 1;
    CHECK(run_traced(&cfg, &a, NULL, &tr) == SCHED_OK);
    CHECK(run_with(&cfg, &opts, &b, NULL, &tp) == SCHED_OK);
    if (tr.cores != NULL && tp.cores != NULL) {
        CHECK(same(a.makespan, b.makespan) && same(a.energy, b.energy));
        for (int i = 0; i < 4; i++) {
            CHECK(same(tr.tasks[i].start, tp.tasks[i].start));
            CHECK(same(tr.tasks[i].finish, tp.tasks[i].finish));
        }
        CHECK(isnan(tr.cores[0].energy_idle) && isnan(tr.cores[1].energy_idle));
        CHECK(isnan(tr.energy_idle));
        CHECK(same(tp.cores[0].energy_idle, 0)); /* no power is a value, not "unknown" */
        CHECK(near(tp.cores[1].energy_idle, 3 * (b.makespan - tp.cores[1].busy)));
        CHECK(same(tp.energy_idle, tp.cores[1].energy_idle));
    }
    run_trace_free(&tr);
    run_trace_free(&tp);

    /* One core, no edges: it computes all the time. */
    static int off0[5];
    Dag flat = {4, 0, off0, d_succ, off0, d_pred, d_bytes, NULL, NULL, NULL};
    Config one = {&flat, 1, 0, 1, 0.5, &sched_policy_rr, NULL};
    p[0] = 1;
    CHECK(run_with(&one, &opts, &b, NULL, &tp) == SCHED_OK && near(tp.energy_idle, 0));
    run_trace_free(&tp);

    for (int j = 0; j < 2; j++) {
        for (int k = 0; k < 3; k++) {
            p[0] = p[1] = 1;
            p[j] = bad[k];
            CHECK(run_with(&cfg, &opts, &b, NULL, &tr) == SCHED_ERR_ARG && is_zero(&tr));
        }
    }
    /* Overflow on one core, then only in the sum; the result does not depend on the trace. */
    cfg.sigma = 0; /* 14 idle on each core */
    for (int k = 0; k < 2; k++) {
        p[0] = k == 0 ? 0 : 1e307;
        p[1] = k == 0 ? 1e308 : 1e307;
        for (int with = 0; with < 2; with++) {
            memset(&b, 0x25, sizeof b);
            memset(&tr, 0, sizeof tr);
            CHECK(run_with(&cfg, &opts, &b, NULL, with ? &tr : NULL) == SCHED_ERR_VALUE);
            CHECK(is_zero(&tr) && same(b.makespan, 0) && same(b.energy, 0) && b.migrations == 0);
        }
    }
}

/* Checked even when both ends of the edge share a core and nothing is sent. */
static void test_bad_bytes(void)
{
    static const double bad[3] = {-1, (double)NAN, (double)INFINITY};
    double bytes[4] = {1, 1, 1, 1};
    Dag d = diamond();
    d.edge_data = bytes;
    Config cfg = {&d, 1, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result r;
    use_diamond = 1;
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    for (int k = 0; k < 3; k++) {
        bytes[k] = bad[k];
        CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
        bytes[k] = 1;
    }
    bytes[0] = bytes[3] = 1e308; /* each is finite, the transfer volume would not be */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_VALUE);
}

/* An event log that cannot be written must not look like a good run. The log is
 * small enough to stay in the buffer, so with _IOFBF only a flush notices. */
static void test_log_failure(void)
{
    static char buf[1 << 16];
    static const struct {
        const char *path, *mode;
        int buffering;
    } bad[3] = {{"/dev/full", "w", _IOFBF}, {"/dev/full", "w", _IONBF}, {"/dev/null", "r", _IOFBF}};
    Dag d = diamond();
    StaticSchedule t = {4, 2, d_core_off, d_seq};
    Config cfg = {&d, 1, 1, 1, 0.0, NULL, &t};
    use_diamond = 1;
    for (int k = 0; k < 3; k++) {
        FILE *f = fopen(bad[k].path, bad[k].mode);
        CHECK(f != NULL);
        if (f == NULL) {
            continue;
        }
        CHECK(setvbuf(f, buf, bad[k].buffering, sizeof buf) == 0);
        Result r;
        RunTrace tr;
        memset(&r, 0xA5, sizeof r);
        CHECK(run_traced(&cfg, &r, f, &tr) == SCHED_ERR_IO && is_zero(&tr));
        CHECK(same(r.makespan, 0) && same(r.energy, 0) && r.migrations == 0);
        (void)fclose(f);
    }
}

/* Two independent tasks, four cores. Task 0: cores 1 and 2 tie at 4, so core 1.
 * Task 1: core 1 is busy until 4 and would finish at 5; cores 2 and 3 tie at 5.
 * An idle core beats an equal busy one, and the smaller id wins: core 2. */
static void test_eft_ties(void)
{
    static int off0[3];
    static double rank[2] = {2, 1};
    static const CostParams time_only = {0, 0, 0, 1, NULL};
    const Policy weighted = sched_policy_weighted(&time_only);
    const Policy *pols[3] = {&sched_policy_eft, &sched_policy_eft_wait, &weighted};
    Dag d = {2, 0, off0, d_succ, off0, d_pred, d_bytes, NULL, NULL, rank};
    use_tie = 1;
    for (int p = 0; p < 3; p++) {
        Config cfg = {&d, 1, 3, 1, 0.0, pols[p], NULL};
        Result r;
        RunTrace tr;
        CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_OK);
        CHECK(tr.v == 2 && tr.tasks[0].core == 1 && tr.tasks[1].core == 2);
        CHECK(same(r.makespan, 5));
        run_trace_free(&tr);
    }
    use_tie = 0;
}

static double no_prio(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return 0;
}

static int always_defer(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return -1;
}

/* A policy that defers everything: with nothing running, the engine puts the first
 * task on the core with the smallest EFT. Task 0: 4 on cores 1 and 2, so core 1.
 * Task 1 only after that, when all cores are idle again: core 1, from 4 to 5. */
static void test_forced_dispatch(void)
{
    static int off0[3];
    const Policy defer = {"defer", no_prio, always_defer, NULL, NULL};
    Dag d = {2, 0, off0, d_succ, off0, d_pred, d_bytes, NULL, NULL, NULL};
    Config cfg = {&d, 1, 3, 1, 0.0, &defer, NULL};
    Result r;
    RunTrace tr;
    use_tie = 1;
    CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_OK);
    CHECK(tr.v == 2 && tr.tasks[0].core == 1 && same(tr.tasks[0].finish, 4));
    CHECK(tr.v == 2 && tr.tasks[1].core == 1 && same(tr.tasks[1].dispatch, 4));
    CHECK(same(r.makespan, 5));
    run_trace_free(&tr);
    use_tie = 0;
}

/* A chain on one core whose deadlines leave no slack, with A's formula
 * LFT(i) = D * (rank_max - work after i) / rank_max and D = rank_max. */
static void test_on_time_is_not_a_miss(void)
{
    static int soff[BV + 1];
    static int succ[BV];
    static int poff[BV + 1];
    static int pred[BV];
    static double after[BV];
    static double lft[BV];
    use_diamond = 0;
    time_scale = 0.7;
    for (int i = 0; i < BV; i++) {
        soff[i] = i;
        succ[i] = i + 1;
        poff[i] = i > 0 ? i - 1 : 0;
        pred[i] = i;
    }
    soff[BV] = BV - 1;
    poff[BV] = BV - 1;
    after[BV - 1] = 0;
    for (int i = BV - 2; i >= 0; i--) {
        after[i] = after[i + 1] + est_time(i + 1, 0);
    }
    const double max = after[0] + est_time(0, 0);
    Dag d = {BV, BV - 1, soff, succ, poff, pred, NULL, NULL, lft, NULL};
    Config cfg = {&d, 1, 0, 1, 0.0, &sched_policy_rr, NULL};
    for (int late = 0; late <= 1; late++) { /* then one part in a million too late */
        for (int i = 0; i < BV; i++) {
            lft[i] = max * ((max - after[i]) / max) * (late ? 1 - 1e-6 : 1);
        }
        Result r;
        RunTrace tr;
        CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_OK);
        int above = 0;
        for (int i = 0; i < tr.v; i++) {
            above += tr.tasks[i].lft < tr.tasks[i].finish;
        }
        CHECK(above > 0); /* else rounding never mattered and this tests nothing */
        CHECK(r.deadline_miss == (late ? BV : 0));
        CHECK(tr.task_miss == r.deadline_miss && tr.dag_miss == late);
        run_trace_free(&tr);
    }
    time_scale = 1.0;
}

int main(void)
{
    test_bad_values();
    test_overflow();
    test_idle_power();
    test_bad_bytes();
    test_log_failure();
    test_eft_ties();
    test_forced_dispatch();
    test_on_time_is_not_a_miss();
    test_diamond();
    test_failures();
    test_noisy_runs();
    if (failures != 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
