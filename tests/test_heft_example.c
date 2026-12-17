/*
 * test_heft_example.c — HEFT paper example (10 tasks, 3 processors), sigma = 0.
 *
 *  - Table mode with the HEFT schedule must reproduce makespan 80 and every
 *    task's core/start/finish from tests/expected/heft_example.txt.
 *  - Dynamic EFT must reproduce tests/expected/eft_example.log exactly. Both
 *    expected files come from tests/expected/gen_heft_examples.py, which shares
 *    no code with the engine.
 * B's cost model is a test double: time = w[task][core]; communication time =
 * edge bytes between different cores, 0 on the same core.
 */
#include "sched_policies.h"
#include "scheduler.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SCHED_EXPECTED_DIR
#error "SCHED_EXPECTED_DIR must point at tests/expected"
#endif

enum { NT = 10, NC = 3, LOGCAP = 8192 };

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- B test doubles ---- */
static const double w[NT][NC] = {{14, 16, 9},  {13, 19, 18}, {11, 13, 19}, {13, 8, 17},
                                 {12, 13, 10}, {13, 16, 9},  {7, 15, 11},  {5, 11, 14},
                                 {18, 12, 20}, {21, 7, 16}};

double est_time(int task, int core)
{
    return w[task][core];
}
double actual_time(int task, int core)
{
    return w[task][core];
}
double energy(int task, int core, double dur)
{
    (void)task;
    (void)core;
    return dur;
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : bytes;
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

/* ---- DAG (0-based task ids: n1 = 0 ... n10 = 9) ---- */
static int succ_off[NT + 1] = {0, 5, 7, 8, 10, 11, 12, 13, 14, 15, 15};
static int succ[15] = {1, 2, 3, 4, 5, 7, 8, 6, 7, 8, 8, 7, 9, 9, 9};
static int pred_off[NT + 1] = {0, 0, 1, 2, 3, 4, 5, 6, 9, 12, 15};
static int pred[15] = {0, 0, 0, 0, 0, 2, 1, 3, 5, 1, 3, 4, 6, 7, 8};
static double edge_data[15] = {18, 12, 9, 11, 14, 19, 16, 23, 27, 23, 13, 15, 17, 11, 13};
static double rank_u[NT] = {108.0,
                            77.0,
                            80.0,
                            80.0,
                            69.0,
                            63.333333333333336,
                            42.666666666666664,
                            35.666666666666664,
                            44.333333333333336,
                            14.666666666666666};

static Dag make_dag(int with_rank)
{
    Dag d = {NT,   15,        succ_off, succ, pred_off,
             pred, edge_data, NULL,     NULL, with_rank ? rank_u : NULL};
    return d;
}

/* HEFT schedule as per-core sequences (P1: n2,n8  P2: n4,n6,n9,n10  P3: n1,n3,n5,n7). */
static int tbl_off[NC + 1] = {0, 2, 6, 10};
static int tbl_seq[NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 6};

static StaticSchedule make_table(void)
{
    StaticSchedule t = {NT, NC, tbl_off, tbl_seq};
    return t;
}

/* ---- helpers ---- */
typedef struct {
    double start, finish;
    int core;
    int seen;
} Rec;

/* Tiny parsers (strtol/strtod keep clang-tidy's cert-err34-c happy). */
static const char *lit(const char *p, const char *text)
{
    size_t n = strlen(text);
    return p != NULL && strncmp(p, text, n) == 0 ? p + n : NULL;
}

static const char *num(const char *p, double *out)
{
    char *end = NULL;
    if (p == NULL) {
        return NULL;
    }
    *out = strtod(p, &end);
    return end == p ? NULL : end;
}

static const char *integer(const char *p, int *out)
{
    char *end = NULL;
    if (p == NULL) {
        return NULL;
    }
    long x = strtol(p, &end, 10);
    if (end == p || x < INT_MIN || x > INT_MAX) {
        return NULL;
    }
    *out = (int)x;
    return end;
}

/* "t=<t> DISPATCH task=<i> core=<c> start=<s> finish=<f>" */
static int parse_dispatch(const char *line, int *task, int *core, double *st, double *fin)
{
    double t;
    const char *p = num(lit(line, "t="), &t);
    p = integer(lit(p, " DISPATCH task="), task);
    p = integer(lit(p, " core="), core);
    p = num(lit(p, " start="), st);
    p = num(lit(p, " finish="), fin);
    return p != NULL;
}

/* "n<task> P<proc> <ast> <aft>" (1-based, as in heft_example.txt) */
static int parse_expected(const char *line, int *task, int *proc, double *ast, double *aft)
{
    const char *p = integer(lit(line, "n"), task);
    while (p != NULL && *p == ' ') {
        p++;
    }
    p = integer(lit(p, "P"), proc);
    p = num(p, ast);
    p = num(p, aft);
    return p != NULL;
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

static size_t read_file(const char *name, char *buf, size_t cap)
{
    char path[512];
    int n = snprintf(path, sizeof path, "%s/%s", SCHED_EXPECTED_DIR, name);
    if (n < 0 || (size_t)n >= sizeof path) {
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        (void)fprintf(stderr, "cannot open %s\n", path);
        failures++;
        buf[0] = '\0';
        return 0;
    }
    size_t len = fread(buf, 1, cap - 1, f);
    buf[len] = '\0';
    (void)fclose(f);
    return len;
}

/* Collects DISPATCH records (task -> core/start/finish) from an event log. */
static void parse_dispatches(const char *log, Rec rec[NT])
{
    memset(rec, 0, NT * sizeof rec[0]);
    const char *line = log;
    while (*line != '\0') {
        int task;
        int core;
        double st;
        double fin;
        if (parse_dispatch(line, &task, &core, &st, &fin) && task >= 0 && task < NT) {
            rec[task] = (Rec){st, fin, core, 1};
        }
        const char *nl = strchr(line, '\n');
        if (nl == NULL) {
            break;
        }
        line = nl + 1;
    }
}

/* ---- tests ---- */
static void test_table_makespan_80(void)
{
    Dag d = make_dag(0); /* table mode does not need rank_u */
    StaticSchedule t = make_table();
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &t};
    Result r = {0, 0, 0, 0, 0};
    char log[LOGCAP] = {0};
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(fabs(r.makespan - 80.0) < 1e-9);

    Rec got[NT];
    parse_dispatches(log, got);
    char exp[LOGCAP] = {0};
    (void)read_file("heft_example.txt", exp, sizeof exp);
    int matched = 0;
    for (const char *line = exp; *line != '\0';) {
        int task;
        int proc;
        double ast;
        double aft;
        if (parse_expected(line, &task, &proc, &ast, &aft)) {
            int i = task - 1;
            matched++;
            CHECK(i >= 0 && i < NT && got[i].seen);
            if (i >= 0 && i < NT) {
                CHECK(got[i].core == proc - 1);
                CHECK(fabs(got[i].start - ast) < 1e-9);
                CHECK(fabs(got[i].finish - aft) < 1e-9);
            }
        }
        const char *nl = strchr(line, '\n');
        if (nl == NULL) {
            break;
        }
        line = nl + 1;
    }
    CHECK(matched == NT);
    CHECK(r.migrations > 0);
}

static void test_eft_matches_reference(void)
{
    Dag d = make_dag(1);
    Config cfg = {&d, NC, 0, 1, 0.0, &sched_policy_eft, NULL};
    Result r = {0, 0, 0, 0, 0};
    char log[LOGCAP] = {0};
    char exp[LOGCAP] = {0};
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(read_file("eft_example.log", exp, sizeof exp) > 0);
    CHECK(strcmp(log, exp) == 0);
    if (strcmp(log, exp) != 0) {
        (void)fprintf(stderr, "--- actual EFT log ---\n%s----------------------\n", log);
    }
    /* Differs from HEFT's 80: EFT sends n5 to P2 at t=26 and n6 stays on P3. */
    CHECK(fabs(r.makespan - 76.0) < 1e-9);
}

static void test_eft_needs_rank_u(void)
{
    Dag d = make_dag(0);
    Config cfg = {&d, NC, 0, 1, 0.0, &sched_policy_eft, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_VALUE);
}

static uint64_t bits(double x)
{
    uint64_t u;
    memcpy(&u, &x, sizeof u);
    return u;
}

static void test_repeatable(void)
{
    Dag d = make_dag(1);
    StaticSchedule t = make_table();
    Config cfgs[2] = {{&d, NC, 0, 5, 0.0, &sched_policy_eft, NULL}, {&d, NC, 0, 5, 0.0, NULL, &t}};
    for (int k = 0; k < 2; k++) {
        Result a = {0, 0, 0, 0, 0};
        Result b = {0, 0, 0, 0, 0};
        char la[LOGCAP] = {0};
        char lb[LOGCAP] = {0};
        CHECK(run_logged(&cfgs[k], &a, la, sizeof la) == SCHED_OK);
        CHECK(run_logged(&cfgs[k], &b, lb, sizeof lb) == SCHED_OK);
        CHECK(strcmp(la, lb) == 0);
        CHECK(bits(a.makespan) == bits(b.makespan) && bits(a.energy) == bits(b.energy));
        CHECK(a.migrations == b.migrations);
    }
}

static void test_bad_tables(void)
{
    Dag d = make_dag(1);
    StaticSchedule t = make_table();
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &t};
    Result r = {0, 0, 0, 0, 0};

    /* explicit built-in table policy is accepted; any other policy is not */
    cfg.policy = &sched_policy_table;
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    cfg.policy = &sched_policy_rr;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.policy = NULL;

    int dup_seq[NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 4}; /* n5 twice, n7 missing */
    StaticSchedule bad = make_table();
    bad.seq = dup_seq;
    cfg.table = &bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    int oob_seq[NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 10}; /* task id out of range */
    bad = make_table();
    bad.seq = oob_seq;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    bad = make_table();
    bad.v = NT - 1; /* size mismatch with DAG */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    bad = make_table();
    bad.n_cores = 2; /* mismatch with n_p + n_e */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    int off_bad[NC + 1] = {0, 6, 2, 10}; /* not monotone */
    bad = make_table();
    bad.core_off = off_bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    /* n3 (2) listed before its predecessor n1 (0) on the same core: no progress possible */
    int cyc_seq[NT] = {1, 7, 3, 5, 8, 9, 2, 0, 4, 6};
    bad = make_table();
    bad.seq = cyc_seq;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_DEADLOCK);
}

static void test_table_accessors_without_table(void)
{
    CHECK(sim_table_core(NULL, 0) == -1);
    CHECK(sim_table_pos(NULL, 0) == -1);
    CHECK(sim_core_dispatched(NULL, 0) == 0);
}

int main(void)
{
    test_table_makespan_80();
    test_eft_matches_reference();
    test_eft_needs_rank_u();
    test_repeatable();
    test_bad_tables();
    test_table_accessors_without_table();
    if (failures != 0) {
        (void)fprintf(stderr, "test_heft_example: %d check(s) failed\n", failures);
        return 1;
    }
    (void)puts("test_heft_example: all checks passed");
    return 0;
}
