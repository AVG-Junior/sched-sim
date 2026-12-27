/*
 * test_csv.c — CSV output on the HEFT example. The four files must equal
 * tests/expected/csv/ byte for byte, and with an idle power csv_idle_energy/; those come from
 * gen_heft_examples.py, which shares no code with the engine. Also: missing data, bad arguments and
 * write errors.
 */
#include "heft_fixture.h"
#include "sched_cost.h"
#include "sched_csv.h"
#include "sched_heft.h"
#include "sched_options.h"
#include "sched_policies.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef SCHED_EXPECTED_DIR
#error "SCHED_EXPECTED_DIR must point at tests/expected"
#endif

enum { CAP = 16384, NF = 4 };

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- helpers ---- */
static int open_all(CsvFiles *c)
{
    c->runs = tmpfile();
    c->tasks = tmpfile();
    c->cores = tmpfile();
    c->transfers = tmpfile();
    int ok = c->runs != NULL && c->tasks != NULL && c->cores != NULL && c->transfers != NULL;
    CHECK(ok);
    return ok;
}

static void close_all(CsvFiles *c)
{
    FILE *f[NF] = {c->runs, c->tasks, c->cores, c->transfers};
    for (int i = 0; i < NF; i++) {
        if (f[i] != NULL) {
            (void)fclose(f[i]);
        }
    }
}

/* Whole file as a string; "" on error. */
static const char *slurp(FILE *f, char *buf)
{
    size_t n = 0;
    if (f != NULL && fseek(f, 0, SEEK_SET) == 0) {
        n = fread(buf, 1, CAP - 1, f);
    }
    buf[n] = '\0';
    return buf;
}

static int all_empty(const CsvFiles *c)
{
    static char buf[CAP];
    return slurp(c->runs, buf)[0] == '\0' && slurp(c->tasks, buf)[0] == '\0' &&
           slurp(c->cores, buf)[0] == '\0' && slurp(c->transfers, buf)[0] == '\0';
}

/* Runs cfg and appends it; wall-clock time is blanked unless keep_time. */
static int append(const CsvFiles *c, const CsvRunInfo *info, const Config *cfg,
                  const RunOptions *opts, int keep_time)
{
    Result r = {0, 0, 0, 0, 0};
    RunTrace tr;
    int rc = run_with(cfg, opts, &r, NULL, &tr);
    if (!keep_time) {
        r.sched_time_us = (double)NAN;
    }
    CHECK(csv_write_run(c, info, cfg, rc, &r, &tr) == SCHED_OK);
    run_trace_free(&tr);
    return rc;
}

static void append_static(const CsvFiles *c, Config cfg, const char *run_id, const char *policy,
                          int (*build)(const Dag *, int, StaticPlan *))
{
    StaticPlan plan;
    int rc = build(cfg.dag, cfg.n_p + cfg.n_e, &plan);
    CHECK(rc == SCHED_OK);
    if (rc != SCHED_OK) {
        return;
    }
    cfg.policy = NULL;
    cfg.table = &plan.table;
    const CsvRunInfo info = {run_id, "heft10",           policy,
                             NULL,   plan.planned_start, plan.planned_finish};
    CHECK(append(c, &info, &cfg, NULL, 0) == SCHED_OK);
    sched_static_free(&plan);
}

static void compare_file(FILE *f, const char *path)
{
    static char got[CAP];
    static char want[CAP];
    FILE *w = fopen(path, "rb");
    CHECK(w != NULL);
    CHECK(slurp(w, want)[0] != '\0' && strlen(want) < CAP - 1);
    if (strcmp(slurp(f, got), want) != 0) {
        (void)fprintf(stderr, "%s differs; got:\n%s", path, got);
        failures++;
    }
    if (w != NULL) {
        (void)fclose(w);
    }
}

static void test_golden(void)
{
    static const char *const path[NF] = {
        SCHED_EXPECTED_DIR "/csv/runs.csv", SCHED_EXPECTED_DIR "/csv/tasks.csv",
        SCHED_EXPECTED_DIR "/csv/cores.csv", SCHED_EXPECTED_DIR "/csv/transfers.csv"};
    Dag d = heft_make_dag(1);
    d.task_type = heft_type; /* n_p = 1, n_e = 2 below: N_PERF in the generator */
    d.deadline = heft_lft;
    StaticSchedule t = heft_make_table();
    int bad_seq[HEFT_NT] = {1, 7, 3, 5, 8, 9, 2, 0, 4, 6}; /* n3 before its predecessor n1 */
    StaticSchedule bad = t;
    bad.seq = bad_seq;

    CsvFiles c;
    if (open_all(&c)) {
        CHECK(csv_write_headers(&c) == SCHED_OK);
        Config cfg = {&d, 1, 2, 1, 0.0, &sched_policy_eft, NULL};
        CsvRunInfo info = {"heft-eft", "heft10", NULL, NULL, NULL, NULL};
        CHECK(append(&c, &info, &cfg, NULL, 0) == SCHED_OK);
        cfg.policy = &sched_policy_eft_wait;
        info.run_id = "heft-eft-wait";
        CHECK(append(&c, &info, &cfg, NULL, 0) == SCHED_OK);
        append_static(&c, cfg, "heft-static", "static-heft", sched_heft_build);
        append_static(&c, cfg, "peft-static", "static-peft", sched_peft_build);
        cfg.policy = NULL;
        cfg.table = &bad;
        CsvRunInfo fail = {"heft-bad-order", "heft10", "static-heft", "bad-order", NULL, NULL};
        CHECK(append(&c, &fail, &cfg, NULL, 0) == SCHED_ERR_DEADLOCK);
        const CostParams cp = {1.5, 1.5, 2, 1, NULL};
        Policy pol = sched_policy_weighted(&cp);
        const RunOptions opts = {0.25, heft_bias, HEFT_NTYPES, NULL, NULL};
        CsvRunInfo we = {"heft-weighted-ema", "heft10", NULL, "wait-ema", NULL, NULL};
        cfg.table = NULL;
        cfg.policy = &pol;
        heft_power[0] = 3;
        CHECK(append(&c, &we, &cfg, &opts, 0) == SCHED_OK);
        heft_power[0] = 1;

        FILE *f[NF] = {c.runs, c.tasks, c.cores, c.transfers};
        for (int i = 0; i < NF; i++) {
            compare_file(f[i], path[i]);
        }
    }
    close_all(&c);
}

/* IDLE_POWER in the generator: four of the runs above, now with energy_idle filled in. */
static void test_golden_idle_energy(void)
{
    static const double idle_power[HEFT_NC] = {0.5, 0.25, 0.125};
    const RunOptions opts = {0, NULL, 0, NULL, idle_power};
    const RunOptions ema = {0.25, heft_bias, HEFT_NTYPES, NULL, idle_power};
    Dag d = heft_make_dag(1);
    d.task_type = heft_type;
    d.deadline = heft_lft;
    StaticSchedule t = heft_make_table();
    int bad_seq[HEFT_NT] = {1, 7, 3, 5, 8, 9, 2, 0, 4, 6};
    StaticSchedule bad = t;
    bad.seq = bad_seq;
    const CostParams cp = {1.5, 1.5, 2, 1, NULL};
    const Policy pol = sched_policy_weighted(&cp);
    const CsvRunInfo info[4] = {
        {"heft-eft", "heft10", NULL, NULL, NULL, NULL},
        {"heft-static", "heft10", "static-heft", NULL, NULL, NULL},
        {"heft-bad-order", "heft10", "static-heft", "bad-order", NULL, NULL},
        {"heft-weighted-ema", "heft10", NULL, "wait-ema", NULL, NULL}};
    const Config cfg[4] = {{&d, 1, 2, 1, 0.0, &sched_policy_eft, NULL},
                           {&d, 1, 2, 1, 0.0, NULL, &t},
                           {&d, 1, 2, 1, 0.0, NULL, &bad},
                           {&d, 1, 2, 1, 0.0, &pol, NULL}};
    CsvFiles c = {tmpfile(), NULL, tmpfile(), NULL};
    CHECK(c.runs != NULL && c.cores != NULL);
    if (c.runs != NULL && c.cores != NULL) {
        CHECK(csv_write_headers(&c) == SCHED_OK);
        for (int k = 0; k < 4; k++) {
            heft_power[0] = k == 3 ? 3 : 1;
            CHECK(append(&c, &info[k], &cfg[k], k == 3 ? &ema : &opts, 0) ==
                  (k == 2 ? SCHED_ERR_DEADLOCK : SCHED_OK));
        }
        heft_power[0] = 1;
        compare_file(c.runs, SCHED_EXPECTED_DIR "/csv_idle_energy/runs.csv");
        compare_file(c.cores, SCHED_EXPECTED_DIR "/csv_idle_energy/cores.csv");
    }
    close_all(&c);
}

/* The runs row of `cfg` alone. */
static const char *runs_row(const Config *cfg, int keep_time, char *buf)
{
    CsvRunInfo info = {"r", "d", NULL, NULL, NULL, NULL};
    CsvFiles c = {tmpfile(), NULL, NULL, NULL};
    CHECK(c.runs != NULL);
    buf[0] = '\0';
    if (c.runs != NULL) {
        (void)append(&c, &info, cfg, NULL, keep_time);
        (void)slurp(c.runs, buf);
        (void)fclose(c.runs);
    }
    return buf;
}

static void test_missing_data(void)
{
    static char b[CAP];
    Dag d = heft_make_dag(1);
    Config cfg = {&d, 1, 2, 1, 0.0, &sched_policy_eft, NULL};
    double dl[HEFT_NT];

    /* No deadline: empty, not 0. */
    CHECK(strcmp(runs_row(&cfg, 0, b), "r,d,dynamic-eft,,1,0,1,2,10,15,0,76.000,106,,8,124,,,\n") ==
          0);
    d.deadline = dl;
    for (int i = 0; i < HEFT_NT; i++) {
        dl[i] = (double)INFINITY;
    }
    CHECK(strcmp(runs_row(&cfg, 0, b), "r,d,dynamic-eft,,1,0,1,2,10,15,0,76.000,106,,8,124,,,\n") ==
          0);
    dl[0] = 5; /* only a non-exit task has one: no DAG-level answer */
    CHECK(strcmp(runs_row(&cfg, 0, b),
                 "r,d,dynamic-eft,,1,0,1,2,10,15,0,76.000,106,,8,124,1,,\n") == 0);
    dl[HEFT_NT - 1] = 76; /* finishing exactly on time is no miss */
    CHECK(strcmp(runs_row(&cfg, 0, b),
                 "r,d,dynamic-eft,,1,0,1,2,10,15,0,76.000,106,,8,124,1,0,\n") == 0);
    d.deadline = NULL;

    /* A real run reports its decision time. */
    const char *last = strrchr(runs_row(&cfg, 1, b), ',');
    CHECK(last != NULL && last[1] >= '0' && last[1] <= '9');

    /* An unnamed table; then failures without a policy or a DAG. */
    StaticSchedule t = heft_make_table();
    cfg.policy = NULL;
    cfg.table = &t;
    CHECK(strncmp(runs_row(&cfg, 0, b), "r,d,static-table,,", 18) == 0);
    cfg.table = NULL;
    CHECK(strcmp(runs_row(&cfg, 0, b), "r,d,,,1,0,1,2,10,15,-1,,,,,,,,\n") == 0);
    cfg.dag = NULL;
    CHECK(strcmp(runs_row(&cfg, 0, b), "r,d,,,1,0,1,2,,,-1,,,,,,,,\n") == 0);
}

static void test_bad_arguments(void)
{
    static const char *const bad[] = {"", "a,b", "a b", "a\"b", "a\nb", "\xE4\xB8\xAD"};
    Dag d = heft_make_dag(1);
    Config cfg = {&d, 1, 2, 1, 0.0, &sched_policy_eft, NULL};
    const CsvRunInfo ok = {"r", "d", NULL, NULL, NULL, NULL};
    Result r;
    RunTrace tr;
    CsvFiles c;
    CHECK(run_traced(&cfg, &r, NULL, &tr) == SCHED_OK);
    if (open_all(&c)) {
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
            CsvRunInfo x[4] = {ok, ok, ok, ok};
            x[0].run_id = bad[i];
            x[1].dag_id = bad[i];
            x[2].policy = bad[i];
            x[3].variant = bad[i];
            for (int k = 0; k < 4; k++) {
                CHECK(csv_write_run(&c, &x[k], &cfg, SCHED_OK, &r, &tr) == SCHED_ERR_ARG);
            }
        }
        CsvRunInfo no_id = ok;
        no_id.run_id = NULL;
        CHECK(csv_write_run(&c, &no_id, &cfg, SCHED_OK, &r, &tr) == SCHED_ERR_ARG);
        CHECK(csv_write_run(&c, NULL, &cfg, SCHED_OK, &r, &tr) == SCHED_ERR_ARG);
        CHECK(csv_write_run(&c, &ok, NULL, SCHED_OK, &r, &tr) == SCHED_ERR_ARG);
        CHECK(csv_write_run(&c, &ok, &cfg, SCHED_OK, NULL, &tr) == SCHED_ERR_ARG);
        CHECK(csv_write_run(&c, &ok, &cfg, SCHED_OK, &r, NULL) == SCHED_ERR_ARG);
        RunTrace none;
        memset(&none, 0, sizeof none);
        CHECK(csv_write_run(&c, &ok, &cfg, SCHED_OK, &r, &none) == SCHED_ERR_ARG);
        CHECK(csv_write_run(NULL, &ok, &cfg, SCHED_OK, &r, &tr) == SCHED_ERR_ARG);
        CHECK(csv_write_headers(NULL) == SCHED_ERR_ARG);
        CHECK(all_empty(&c)); /* a rejected call writes nothing */
    }
    close_all(&c);

    /* Write errors: a read-only stream, and a full disk where available. */
    FILE *w[2] = {fopen(SCHED_EXPECTED_DIR "/csv/runs.csv", "r"), fopen("/dev/full", "w")};
    CHECK(w[0] != NULL);
    for (int i = 0; i < 2; i++) {
        if (w[i] != NULL) {
            CsvFiles one[NF] = {{w[i], NULL, NULL, NULL},
                                {NULL, w[i], NULL, NULL},
                                {NULL, NULL, w[i], NULL},
                                {NULL, NULL, NULL, w[i]}};
            for (int k = 0; k < NF; k++) {
                clearerr(w[i]);
                CHECK(csv_write_headers(&one[k]) == SCHED_ERR_IO);
                clearerr(w[i]);
                CHECK(csv_write_run(&one[k], &ok, &cfg, SCHED_OK, &r, &tr) == SCHED_ERR_IO);
            }
            (void)fclose(w[i]);
        }
    }
    run_trace_free(&tr);
}

int main(void)
{
    test_golden();
    test_golden_idle_energy();
    test_missing_data();
    test_bad_arguments();
    if (failures != 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
