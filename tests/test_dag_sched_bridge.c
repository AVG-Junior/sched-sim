/*
 * test_dag_sched_bridge.c — integration test verifying module A's loader,
 * generators, and CSR adapter running inside module C's discrete-event engine
 * without altering include/scheduler.h.
 */
#include "dag.h"
#include "dag_algo.h"
#include "dag_csr.h"
#include "dag_gen.h"
#include "dag_io.h"
#include "sched_policies.h"
#include "scheduler.h"

#include <math.h>
#include <stdio.h>

#ifndef DAG_DATA_DIR
#define DAG_DATA_DIR "data"
#endif

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* ---- Test double backing B's cost model via exported DagCsr ---- */
static const DagCsr *g_csr = NULL;
static int g_n_p = 0;

double est_time(int task, int core)
{
    if (g_csr == NULL || task < 0 || task >= g_csr->v || core < 0) {
        return 1.0;
    }
    int c_type = 0;
    if (g_csr->num_core_types == 2) {
        c_type = (core < g_n_p) ? 0 : 1;
    } else if (core < g_csr->num_core_types) {
        c_type = core;
    }
    return g_csr->exec_cost[(size_t)task * (size_t)g_csr->num_core_types + (size_t)c_type];
}

double actual_time(int task, int core)
{
    return est_time(task, core);
}

double energy(int task, int core, double dur)
{
    (void)task;
    double power = (core < g_n_p) ? 2.0 : 1.0;
    return dur * power;
}

double comm_time(int src_core, int dst_core, double bytes)
{
    return (src_core == dst_core) ? 0.0 : bytes;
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

static void test_heft_file_with_engine_rr(void)
{
    DAGStatus st = DAG_OK;
    DAG *dag = dag_load_file(DAG_DATA_DIR "/heft_paper_10nodes.dag", &st);
    CHECK(st == DAG_OK && dag != NULL);
    if (dag == NULL) {
        return;
    }

    DagCsr *csr = dag_export_csr(dag, true, 1.0, &st);
    CHECK(st == DAG_OK && csr != NULL);
    if (csr == NULL) {
        dag_destroy(dag);
        return;
    }

    Dag sched_dag;
    dag_csr_bind_sched_dag(csr, &sched_dag);
    g_csr = csr;
    g_n_p = 3;

    Config cfg = {&sched_dag, 3, 0, 1, 0.0, &sched_policy_rr, NULL};
    Result res = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &res, NULL) == SCHED_OK);
    CHECK(res.makespan >= csr->cp_min - 1e-9);
    CHECK(res.deadline_miss == 0);
    CHECK(res.migrations > 0);

    g_csr = NULL;
    dag_csr_destroy(csr);
    dag_destroy(dag);
}

static void test_random_heft_dag_on_heterogeneous_cores(void)
{
    DAGStatus st = DAG_OK;
    DagHeftRandomConfig hcfg = dag_heft_random_config_default();
    hcfg.num_tasks = 50;
    hcfg.num_core_types = 2;
    hcfg.ccr = 1.0;
    hcfg.seed = 2026;

    DAG *dag = dag_gen_heft_random(&hcfg, &st);
    CHECK(st == DAG_OK && dag != NULL);
    if (dag == NULL) {
        return;
    }

    int core_counts[2] = {2, 4};
    DagRankConfig rcfg = dag_rank_config_default(1.0);
    rcfg.core_counts = core_counts;
    CHECK(dag_compute_rank_u_ex(dag, &rcfg) == DAG_OK);

    DagStats stats;
    CHECK(dag_compute_stats(dag, 1.0, &stats) == DAG_OK);
    CHECK(dag_assign_deadlines_proportional(dag, 3.0 * stats.cp_min) == DAG_OK);

    DagCsr *csr = dag_export_csr(dag, false, 1.0, &st);
    CHECK(st == DAG_OK && csr != NULL);
    if (csr == NULL) {
        dag_destroy(dag);
        return;
    }

    Dag sched_dag;
    dag_csr_bind_sched_dag(csr, &sched_dag);
    g_csr = csr;
    g_n_p = 2;

    Config cfg = {&sched_dag, 2, 4, 42, 0.0, &sched_policy_rr, NULL};
    Result r1 = {0, 0, 0, 0, 0};
    Result r2 = {0, 0, 0, 0, 0};
    CHECK(run(&cfg, &r1, NULL) == SCHED_OK);
    CHECK(run(&cfg, &r2, NULL) == SCHED_OK);
    CHECK(r1.makespan >= csr->cp_min - 1e-9);
    CHECK(fabs(r1.makespan - r2.makespan) < 1e-12);
    CHECK(fabs(r1.energy - r2.energy) < 1e-12);
    CHECK(r1.migrations == r2.migrations);

    g_csr = NULL;
    dag_csr_destroy(csr);
    dag_destroy(dag);
}

/* sigma = 0: no schedule beats the critical path or perfectly shared minimum work. */
static void test_makespan_lower_bounds(void)
{
    static const double ccrs[3] = {0.1, 1.0, 5.0};
    enum { N_GRAPHS = 60, N_P = 2, N_E = 4 };
    for (int k = 0; k < N_GRAPHS; k++) {
        DAGStatus st = DAG_OK;
        DagHeftRandomConfig hcfg = dag_heft_random_config_default();
        hcfg.num_tasks = 10 + (3 * k);
        hcfg.num_core_types = 2;
        hcfg.ccr = ccrs[k % 3];
        hcfg.seed = 1000 + (uint64_t)k;
        DAG *dag = dag_gen_heft_random(&hcfg, &st);
        DagCsr *csr = (dag != NULL) ? dag_export_csr(dag, true, 1.0, &st) : NULL;
        CHECK(csr != NULL);
        if (csr == NULL) {
            dag_destroy(dag);
            return;
        }

        double min_work = 0.0;
        for (int i = 0; i < csr->v; i++) {
            const double *w = &csr->exec_cost[(size_t)i * 2];
            min_work += fmin(w[0], w[1]);
        }
        const double bound = fmax(csr->cp_min, min_work / (double)(N_P + N_E));

        Dag sched_dag;
        dag_csr_bind_sched_dag(csr, &sched_dag);
        g_csr = csr;
        g_n_p = N_P;
        Config cfg = {&sched_dag, N_P, N_E, 1, 0.0, &sched_policy_rr, NULL};
        Result res = {0, 0, 0, 0, 0};
        CHECK(run(&cfg, &res, NULL) == SCHED_OK);
        CHECK(res.makespan >= bound * (1.0 - 1e-9));

        g_csr = NULL;
        dag_csr_destroy(csr);
        dag_destroy(dag);
    }
}

int main(void)
{
    test_heft_file_with_engine_rr();
    test_random_heft_dag_on_heterogeneous_cores();
    test_makespan_lower_bounds();
    if (failures != 0) {
        (void)fprintf(stderr, "test_dag_sched_bridge: %d check(s) failed\n", failures);
        return 1;
    }
    (void)puts("test_dag_sched_bridge: all checks passed");
    return 0;
}
