/*
 * test_heft_example.c — HEFT paper example (10 tasks, 3 processors).
 *
 *  - The static HEFT and PEFT plans and the engine's table runs must reproduce
 *    makespans 80 and 85, respectively, and each task's core and times.
 *  - Dynamic EFT must reproduce tests/expected/eft_example.log exactly. Both
 *    expected files come from tests/expected/gen_heft_examples.py, which shares
 *    no code with the engine.
 *  - With sigma > 0, policies must not see a busy core's true finish time.
 *  - The weighted-cost policy, without and with bias + EMA, must reproduce
 *    weighted_example.log and weighted_ema_example.log (same script).
 *  - Dynamic PEFT must reproduce peft_dynamic_example.log and its -wait variant, and
 *    a table run held to its planned starts not_before_example.txt (same script).
 * Fixture and B test doubles: tests/heft_fixture.c.
 */
#include "heft_fixture.h"
#include "noise.h"
#include "sched_cost.h"
#include "sched_heft.h"
#include "sched_options.h"
#include "sched_peft.h"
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

enum { NT = HEFT_NT, NC = HEFT_NC, LOGCAP = 8192 };

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- helpers ---- */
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

static int run_logged_with(const Config *cfg, const RunOptions *opts, Result *res, char *buf,
                           size_t cap)
{
    FILE *f = tmpfile();
    if (f == NULL) {
        return SCHED_ERR_IO;
    }
    int rc = run_with(cfg, opts, res, f, NULL);
    size_t n = 0;
    if (fseek(f, 0, SEEK_SET) == 0) {
        n = fread(buf, 1, cap - 1, f);
    }
    buf[n] = '\0';
    (void)fclose(f);
    return rc;
}

static int run_logged(const Config *cfg, Result *res, char *buf, size_t cap)
{
    return run_logged_with(cfg, NULL, res, buf, cap);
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

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-9;
}

/* ---- tests ---- */
static void test_static_example(Dag d, int (*build)(const Dag *, int, StaticPlan *),
                                const char *expected, double makespan)
{
    StaticPlan plan;
    int rc = build(&d, NC, &plan);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        return;
    }
    CHECK(fabs(plan.makespan - makespan) < 1e-9);

    d.rank_u = NULL; /* The engine replays the plan using just the table. */
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &plan.table};
    Result r = {0};
    RunTrace trace;
    rc = run_traced(&cfg, &r, NULL, &trace);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        sched_static_free(&plan);
        return;
    }
    CHECK(fabs(r.makespan - makespan) < 1e-9);

    char exp[LOGCAP] = {0};
    CHECK(read_file(expected, exp, sizeof exp) > 0);
    int seen[NT] = {0};
    int matched = 0;
    for (const char *line = exp; *line != '\0';) {
        int task;
        int proc;
        double ast;
        double aft;
        if (parse_expected(line, &task, &proc, &ast, &aft)) {
            int i = task - 1;
            CHECK(i >= 0 && i < NT);
            if (i >= 0 && i < NT) {
                CHECK(!seen[i]);
                matched += !seen[i];
                seen[i] = 1;
                CHECK(fabs(plan.planned_start[i] - ast) < 1e-9);
                CHECK(fabs(plan.planned_finish[i] - aft) < 1e-9);
                CHECK(trace.tasks[i].core == proc - 1);
                CHECK(fabs(trace.tasks[i].start - ast) < 1e-9);
                CHECK(fabs(trace.tasks[i].finish - aft) < 1e-9);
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
    run_trace_free(&trace);
    sched_static_free(&plan);
}

static void test_cpop_paper_example(void)
{
    Dag d = heft_make_dag(0);
    StaticPlan plan;
    int rc = sched_cpop_build(&d, NC, &plan);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        return;
    }
    CHECK(fabs(plan.makespan - 86.0) < 1e-9);
    const Config cfg = {&d, NC, 0, 1, 0.0, NULL, &plan.table};
    Result result = {0};
    RunTrace trace = {0};
    rc = run_traced(&cfg, &result, NULL, &trace);
    CHECK(rc == SCHED_OK);
    if (rc == SCHED_OK) {
        CHECK(fabs(result.makespan - 86.0) < 1e-9);
        /* The paper's critical path is n1, n2, n9, n10 on P2 (core 1). */
        const int critical[] = {0, 1, 8, 9};
        for (size_t i = 0; i < sizeof critical / sizeof critical[0]; i++) {
            CHECK(trace.tasks[critical[i]].core == 1);
        }
    }
    run_trace_free(&trace);
    sched_static_free(&plan);
}

static void test_peft_oct(void)
{
    Dag d = heft_make_dag(0);
    d.pred = NULL;
    d.pred_off = NULL; /* The public OCT builder only needs successor CSR. */
    PeftOct oct;
    int rc = sched_peft_oct_build(&d, NC, &oct);
    CHECK(rc == SCHED_OK);
    if (rc == SCHED_OK) {
        CHECK(oct.v == NT && oct.n_cores == NC);
        /* n9 can place n10 on the same core or pay the 13-us transfer. */
        const size_t stride = (size_t)NC;
        const double *n9 = &oct.cost[8 * stride];
        CHECK(fabs(n9[0] - 20.0) < 1e-9);
        CHECK(fabs(n9[1] - 7.0) < 1e-9);
        CHECK(fabs(n9[2] - 16.0) < 1e-9);
        /* n1 has the largest rank (139/3), setting a 2^-34 step for every row. */
        CHECK(fabs(oct.rank[8] - 0x1.caaaaaaaa8000p+3) < 1e-13);
        const double *n10 = &oct.cost[9 * stride];
        for (size_t core = 0; core < stride; core++) {
            CHECK(fabs(n10[core]) < 1e-9);
        }
    }
    sched_peft_oct_free(&oct);
    CHECK(oct.v == 0 && oct.n_cores == 0 && oct.cost == NULL && oct.rank == NULL);

    int offsets[] = {0, 1};
    int successors[] = {0};
    Dag cycle = {.v = 1, .e = 1, .succ_off = offsets, .succ = successors};
    CHECK(sched_peft_oct_build(&cycle, 1, &oct) == SCHED_ERR_DEADLOCK);
    CHECK(oct.cost == NULL && oct.rank == NULL);
    sched_peft_oct_free(&oct);

    /* Different rows with the same sum used to differ by one rounding bit. */
    int tie_offsets[] = {0, 1, 2, 2, 2};
    int tie_successors[] = {2, 3};
    double tie_bytes[] = {1, 6};
    Dag equal = {
        .v = 4, .e = 2, .succ_off = tie_offsets, .succ = tie_successors, .edge_data = tie_bytes};
    rc = sched_peft_oct_build(&equal, NC, &oct);
    CHECK(rc == SCHED_OK);
    if (rc == SCHED_OK) {
        CHECK(fabs(oct.rank[0] - 35.0 / 3.0) < 1e-9);
        CHECK(!(oct.rank[0] < oct.rank[1]) && !(oct.rank[1] < oct.rank[0]));
    }
    sched_peft_oct_free(&oct);
}

static void test_peft_reverse_ids(void)
{
    /* The OCT traversal follows dependencies, even when task ids run backwards. */
    int succ_off[] = {0, 0, 1, 2};
    int succ[] = {0, 1}; /* 2 -> 1 -> 0 */
    int pred_off[] = {0, 1, 2, 2};
    int pred[] = {1, 2};
    Dag d = {
        .v = 3, .e = 2, .succ_off = succ_off, .succ = succ, .pred_off = pred_off, .pred = pred};
    StaticPlan plan;
    int rc = sched_peft_build(&d, 1, &plan);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        return;
    }
    CHECK(plan.table.seq[0] == 2 && plan.table.seq[1] == 1 && plan.table.seq[2] == 0);
    CHECK(fabs(plan.planned_start[0] - 24.0) < 1e-9);
    CHECK(fabs(plan.makespan - 38.0) < 1e-9);

    const Config cfg = {&d, 1, 0, 1, 0.0, NULL, &plan.table};
    Result r = {0};
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    CHECK(fabs(r.makespan - 38.0) < 1e-9);
    sched_static_free(&plan);
}

static void test_eft_matches_reference(void)
{
    Dag d = heft_make_dag(1);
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

static void test_dynamic_peft_matches_reference(void)
{
    static const char *const file[2] = {"peft_dynamic_example.log",
                                        "peft_dynamic_wait_example.log"};
    static const char *const name[2] = {"dynamic-peft", "dynamic-peft-wait"};
    static const double makespan[2] = {95, 85};
    static char log[LOGCAP];
    static char exp[LOGCAP];
    Dag d = heft_make_dag(0); /* rank_u is not needed */
    PeftOct oct;
    CHECK(sched_peft_oct_build(&d, NC, &oct) == SCHED_OK);
    for (int wait = 0; oct.cost != NULL && wait < 2; wait++) {
        const Policy pol = sched_policy_peft(&oct, wait);
        const Config cfg = {&d, NC, 0, 1, 0.0, &pol, NULL};
        Result r = {0, 0, 0, 0, 0};
        CHECK(strcmp(pol.name, name[wait]) == 0);
        CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
        CHECK(read_file(file[wait], exp, sizeof exp) > 0 && strcmp(log, exp) == 0);
        CHECK(fabs(r.makespan - makespan[wait]) < 1e-9);
    }
    sched_peft_oct_free(&oct);
}

static int rc_with_oct(const Dag *d, const PeftOct *oct)
{
    const Policy pol = sched_policy_peft(oct, 0);
    const Config cfg = {d, NC, 0, 1, 0.0, &pol, NULL};
    Result r = {0, 0, 0, 0, 0};
    return run(&cfg, &r, NULL);
}

/* The table is indexed without further checks, so a wrong one must not get in. */
static void test_bad_octs(void)
{
    static const double bad[3] = {(double)NAN, (double)INFINITY, -1};
    Dag d = heft_make_dag(0);
    double cost[NT * NC] = {0};
    double rank[NT] = {0};
    const PeftOct ok = {NT, NC, cost, rank};
    const PeftOct wrong[4] = {{NT - 1, NC, cost, rank},
                              {NT, NC - 1, cost, rank},
                              {NT, NC, NULL, rank},
                              {NT, NC, cost, NULL}};
    CHECK(rc_with_oct(&d, &ok) == SCHED_OK);
    CHECK(rc_with_oct(&d, NULL) == SCHED_ERR_ARG);
    for (int k = 0; k < 4; k++) {
        CHECK(rc_with_oct(&d, &wrong[k]) == SCHED_ERR_ARG);
    }
    for (int k = 0; k < 3; k++) {
        cost[NT * NC - 1] = bad[k];
        CHECK(rc_with_oct(&d, &ok) == SCHED_ERR_ARG);
        cost[NT * NC - 1] = 0;
        rank[NT - 1] = bad[k];
        CHECK(rc_with_oct(&d, &ok) == SCHED_ERR_ARG);
        rank[NT - 1] = 0;
    }
    /* A replaced select_core still reads the table through priority. */
    Policy half = sched_policy_peft(&wrong[0], 1);
    half.select_core = sched_policy_eft.select_core;
    const Config cfg = {&d, NC, 0, 1, 0.0, &half, NULL};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
}

/* n1 takes 14, 16 and 9: these entries make EFT + OCT equal to 16 on every core. */
static void test_peft_tie_goes_to_smaller_core(void)
{
    Dag d = heft_make_dag(0);
    const double cost[NT * NC] = {2, 0, 7};
    const double rank[NT] = {0};
    const PeftOct oct = {NT, NC, cost, rank};
    for (int wait = 0; wait < 2; wait++) {
        const Policy pol = sched_policy_peft(&oct, wait);
        const Config cfg = {&d, NC, 0, 1, 0.0, &pol, NULL};
        Result r = {0, 0, 0, 0, 0};
        RunTrace tr;
        CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_OK);
        CHECK(tr.v == NT && tr.tasks[0].core == 0);
        run_trace_free(&tr);
    }
}

/* Without noise or bias, every plan runs exactly as planned. */
static void test_planned_starts_reproduce_plan(void)
{
    int (*const build[3])(const Dag *, int, StaticPlan *) = {sched_heft_build, sched_peft_build,
                                                             sched_cpop_build};
    Dag d = heft_make_dag(1);
    for (int k = 0; k < 3; k++) {
        StaticPlan plan;
        CHECK(build[k](&d, NC, &plan) == SCHED_OK);
        const Config cfg = {&d, NC, 0, 1, 0.0, NULL, &plan.table};
        const RunOptions opts = {0, NULL, 0, plan.planned_start, NULL};
        Result r = {0, 0, 0, 0, 0};
        RunTrace tr;
        CHECK(run_with(&cfg, &opts, &r, NULL, &tr) == SCHED_OK);
        CHECK(tr.v == NT);
        for (int i = 0; i < tr.v; i++) {
            CHECK(near(tr.tasks[i].start, plan.planned_start[i]));
            CHECK(near(tr.tasks[i].finish, plan.planned_finish[i]));
        }
        run_trace_free(&tr);
        sched_static_free(&plan);
    }
}

static void test_not_before_matches_reference(void)
{
    static char exp[LOGCAP];
    static char got[LOGCAP];
    Dag d = heft_make_dag(1);
    d.task_type = heft_type;
    StaticPlan plan;
    CHECK(sched_heft_build(&d, NC, &plan) == SCHED_OK);
    const Config cfg = {&d, NC, 0, 1, 0.0, NULL, &plan.table};
    const RunOptions opts = {0, heft_bias, HEFT_NTYPES, plan.planned_start, NULL};
    Result r = {0, 0, 0, 0, 0};
    RunTrace tr;
    CHECK(run_with(&cfg, &opts, &r, NULL, &tr) == SCHED_OK);
    CHECK(tr.v == NT && near(r.makespan, 87.5));
    size_t n = 0;
    for (int i = 0; i < tr.v; i++) {
        const TaskTrace *t = &tr.tasks[i];
        const int len = snprintf(got + n, sizeof got - n, "%d %d %.3f %.3f %.3f\n", i, t->core,
                                 t->dispatch, t->start, t->finish);
        n += len > 0 ? (size_t)len : 0;
    }
    CHECK(read_file("not_before_example.txt", exp, sizeof exp) > 0);
    const char *rows = exp;
    while (*rows == '#') { /* two comment lines */
        rows = strchr(rows, '\n');
        CHECK(rows != NULL);
        rows = rows != NULL ? rows + 1 : "";
    }
    CHECK(n > 0 && strcmp(got, rows) == 0);
    run_trace_free(&tr);
    sched_static_free(&plan);
}

static void test_bad_not_before(void)
{
    static const double bad[3] = {(double)NAN, (double)INFINITY, -1};
    Dag d = heft_make_dag(1);
    const StaticSchedule t = heft_make_table();
    double limit[NT] = {0};
    const RunOptions opts = {0, NULL, 0, limit, NULL};
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &t};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run_with(&cfg, &opts, &r, NULL, NULL) == SCHED_OK && near(r.makespan, 80));
    for (int k = 0; k < 3; k++) {
        limit[NT - 1] = bad[k];
        CHECK(run_with(&cfg, &opts, &r, NULL, NULL) == SCHED_ERR_ARG);
    }
    limit[NT - 1] = 200; /* long after everything else: an idle machine must wait, not give up */
    CHECK(run_with(&cfg, &opts, &r, NULL, NULL) == SCHED_OK && near(r.makespan, 207));
    cfg.table = NULL;
    cfg.policy = &sched_policy_eft;
    CHECK(run_with(&cfg, &opts, &r, NULL, NULL) == SCHED_ERR_ARG);
}

static void test_eft_needs_rank_u(void)
{
    Dag d = heft_make_dag(0);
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
    Dag d = heft_make_dag(1);
    StaticSchedule t = heft_make_table();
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
    Dag d = heft_make_dag(1);
    StaticSchedule t = heft_make_table();
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &t};
    Result r = {0, 0, 0, 0, 0};

    /* explicit built-in table policy is accepted; any other policy is not */
    cfg.policy = &sched_policy_table;
    CHECK(run(&cfg, &r, NULL) == SCHED_OK);
    cfg.policy = &sched_policy_rr;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);
    cfg.policy = NULL;

    int dup_seq[NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 4}; /* n5 twice, n7 missing */
    StaticSchedule bad = heft_make_table();
    bad.seq = dup_seq;
    cfg.table = &bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    int oob_seq[NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 10}; /* task id out of range */
    bad = heft_make_table();
    bad.seq = oob_seq;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    bad = heft_make_table();
    bad.v = NT - 1; /* size mismatch with DAG */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    bad = heft_make_table();
    bad.n_cores = 2; /* mismatch with n_p + n_e */
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    int off_bad[NC + 1] = {0, 6, 2, 10}; /* not monotone */
    bad = heft_make_table();
    bad.core_off = off_bad;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_ARG);

    /* n3 (2) listed before its predecessor n1 (0) on the same core: no progress possible */
    int cyc_seq[NT] = {1, 7, 3, 5, 8, 9, 2, 0, 4, 6};
    bad = heft_make_table();
    bad.seq = cyc_seq;
    CHECK(run(&cfg, &r, NULL) == SCHED_ERR_DEADLOCK);
}

static void test_table_accessors_without_table(void)
{
    CHECK(sim_table_core(NULL, 0) == -1);
    CHECK(sim_table_pos(NULL, 0) == -1);
    CHECK(sim_core_dispatched(NULL, 0) == 0);
}

static void test_eft_wait_matches_reference(void)
{
    Dag d = heft_make_dag(1);
    Config cfg = {&d, NC, 0, 1, 0.0, &sched_policy_eft_wait, NULL};
    Result r = {0, 0, 0, 0, 0};
    char log[LOGCAP] = {0};
    char exp[LOGCAP] = {0};
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(read_file("eft_wait_example.log", exp, sizeof exp) > 0);
    CHECK(strcmp(log, exp) == 0);
    if (strcmp(log, exp) != 0) {
        (void)fprintf(stderr, "--- actual EFT-wait log ---\n%s---------------------------\n", log);
    }
    /* Waiting is not free here: n5 waits for P3 at t=26 and the tail slips to 82. */
    CHECK(fabs(r.makespan - 82.0) < 1e-9);
}

/* Records actual / est for each finished task (the noise multiplier it got). */
typedef struct {
    double ratio[NT];
    int seen[NT];
} NoiseProbe;

static void probe_finish(const SimState *s, int task, int core, double actual, void *ctx)
{
    (void)s;
    NoiseProbe *p = ctx;
    p->ratio[task] = actual / heft_w[task][core];
    p->seen[task] = 1;
}

/* Fairness: with sigma > 0 every policy draws the same multiplier per task. */
static void test_noise_is_shared_across_policies(void)
{
    const double sigma = 0.3;
    const uint64_t seed = 11;
    double mult[NT];
    CHECK(noise_build(seed, sigma, NT, mult) == NOISE_OK);
    const Policy *base[3] = {&sched_policy_rr, &sched_policy_eft, &sched_policy_eft_wait};
    Dag d = heft_make_dag(1);
    for (int k = 0; k < 3; k++) {
        NoiseProbe probe;
        memset(&probe, 0, sizeof probe);
        Policy pol = *base[k];
        pol.on_finish = probe_finish;
        pol.ctx = &probe;
        Config cfg = {&d, NC, 0, seed, sigma, &pol, NULL};
        Result r = {0, 0, 0, 0, 0};
        CHECK(run(&cfg, &r, NULL) == SCHED_OK);
        for (int i = 0; i < NT; i++) {
            CHECK(probe.seen[i]);
            CHECK(fabs(probe.ratio[i] - mult[i]) <= 1e-12 * mult[i]);
        }
    }
    /* table mode goes through the same path: its makespan moves with sigma */
    StaticSchedule t = heft_make_table();
    Config tc = {&d, NC, 0, seed, sigma, NULL, &t};
    Result r = {0, 0, 0, 0, 0};
    CHECK(run(&tc, &r, NULL) == SCHED_OK);
    CHECK(fabs(r.makespan - 80.0) > 1e-6);
}

/* Wraps EFT-wait and predicts what each core's free_at should look like from
 * estimates alone: start + est while busy, the finish time once idle. */
typedef struct {
    double est_free[NC];
    int n_busy_checks;
} FreeAtProbe;

static int free_at_select(const SimState *s, int task, void *ctx)
{
    FreeAtProbe *p = ctx;
    for (int j = 0; j < NC; j++) {
        if (sim_core_busy(s, j)) {
            CHECK(near(sim_core_free_at(s, j), p->est_free[j]));
            p->n_busy_checks++;
        }
    }
    int core = sched_policy_eft_wait.select_core(s, task, NULL);
    if (core >= 0) {
        p->est_free[core] = fmax(sim_now(s), sim_data_ready(s, task, core)) + heft_w[task][core];
    }
    return core;
}

static void free_at_finish(const SimState *s, int task, int core, double actual, void *ctx)
{
    (void)task;
    (void)actual;
    (void)ctx;
    CHECK(near(sim_core_free_at(s, core), sim_now(s)));
}

/* A real scheduler cannot know the noise of a running task. */
static void test_busy_core_shows_estimate_only(void)
{
    Dag d = heft_make_dag(1);
    for (uint64_t seed = 1; seed <= 5; seed++) {
        FreeAtProbe probe;
        memset(&probe, 0, sizeof probe);
        Policy pol = sched_policy_eft_wait;
        pol.select_core = free_at_select;
        pol.on_finish = free_at_finish;
        pol.ctx = &probe;
        Config cfg = {&d, NC, 0, seed, 0.8, &pol, NULL};
        Result r = {0, 0, 0, 0, 0};
        CHECK(run(&cfg, &r, NULL) == SCHED_OK);
        CHECK(probe.n_busy_checks > 0);
    }
}

/* Static schedules must get the same bias as the dynamic policies; EMA changes
 * only what the scheduler believes, so it must not move a table run. */
static void test_table_with_bias(void)
{
    Dag d = heft_make_dag(0);
    d.task_type = heft_type;
    StaticSchedule t = heft_make_table();
    Config cfg = {&d, NC, 0, 1, 0.0, NULL, &t};
    double makespan[2] = {0, 0};
    for (int ema = 0; ema <= 1; ema++) {
        const RunOptions opts = {ema ? 0.25 : 0, heft_bias, HEFT_NTYPES, NULL, NULL};
        Result r = {0, 0, 0, 0, 0};
        RunTrace tr;
        CHECK(run_with(&cfg, &opts, &r, NULL, &tr) == SCHED_OK);
        CHECK(tr.v == NT);
        for (int i = 0; i < tr.v; i++) {
            const TaskTrace *x = &tr.tasks[i];
            const double b = heft_bias[heft_type[i] * NC + x->core];
            CHECK(near(x->bias, b) && near(x->finish - x->start, heft_w[i][x->core] * b));
        }
        run_trace_free(&tr);
        makespan[ema] = r.makespan;
    }
    CHECK(fabs(makespan[0] - 80.0) > 1.0 && near(makespan[0], makespan[1]));
}

/* Types, deadlines and unequal power, so that every cost term matters. */
static void test_weighted_matches_reference(void)
{
    static char log[LOGCAP];
    static char exp[LOGCAP];
    Dag d = heft_make_dag(1);
    d.task_type = heft_type;
    d.deadline = heft_lft;
    const CostParams plain = {0.5, 2, 1, 1, NULL};
    const CostParams biased = {1.5, 1.5, 2, 1, NULL};
    Policy pol = sched_policy_weighted(&plain);
    Config cfg = {&d, 1, NC - 1, 1, 0.0, &pol, NULL}; /* N_PERF: EMA depends on the kind */
    Result r = {0, 0, 0, 0, 0};
    heft_power[0] = 3;
    CHECK(run_logged(&cfg, &r, log, sizeof log) == SCHED_OK);
    CHECK(read_file("weighted_example.log", exp, sizeof exp) > 0 && strcmp(log, exp) == 0);
    CHECK(near(r.makespan, 89));

    pol = sched_policy_weighted(&biased);
    RunOptions opts = {0.25, heft_bias, HEFT_NTYPES, NULL, NULL};
    CHECK(run_logged_with(&cfg, &opts, &r, log, sizeof log) == SCHED_OK);
    CHECK(read_file("weighted_ema_example.log", exp, sizeof exp) > 0 && strcmp(log, exp) == 0);
    CHECK(near(r.makespan, 102.25));
    opts.ema_lambda = 0;
    CHECK(run_with(&cfg, &opts, &r, NULL, NULL) == SCHED_OK);
    CHECK(near(r.makespan, 123));
    heft_power[0] = 1;
}

int main(void)
{
    test_static_example(heft_make_dag(1), sched_heft_build, "heft_example.txt", 80.0);
    test_static_example(heft_make_dag(0), sched_peft_build, "peft_example.txt", 85.0);
    test_cpop_paper_example();
    test_peft_reverse_ids();
    test_peft_oct();
    test_eft_matches_reference();
    test_eft_needs_rank_u();
    test_dynamic_peft_matches_reference();
    test_bad_octs();
    test_peft_tie_goes_to_smaller_core();
    test_planned_starts_reproduce_plan();
    test_not_before_matches_reference();
    test_bad_not_before();
    test_eft_wait_matches_reference();
    test_noise_is_shared_across_policies();
    test_busy_core_shows_estimate_only();
    test_table_with_bias();
    test_weighted_matches_reference();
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
