#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag.h"
#include "dag_algo.h"
#include "dag_csr.h"
#include "dag_gen.h"
#include "dag_io.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef DAG_DATA_DIR
#define DAG_DATA_DIR "data"
#endif

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define CHECK_NEAR(actual, expected, eps)                                                          \
    do {                                                                                           \
        double _a = (actual);                                                                      \
        double _e = (expected);                                                                    \
        if (fabs(_a - _e) > (eps)) {                                                               \
            (void)fprintf(stderr, "  [FAIL] %s:%d: expected %.9f, got %.9f\n", __FILE__, __LINE__, \
                          _e, _a);                                                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int verify_dag_invariants_with_pos(DAG *dag, int *pos)
{
    int n = dag->num_tasks;
    for (int i = 0; i < n; ++i) {
        pos[i] = -1;
    }
    for (int k = 0; k < n; ++k) {
        int u = dag->topo_order[k];
        CHECK(u >= 0 && u < n);
        CHECK(pos[u] == -1);
        pos[u] = k;
    }

    int total_out = 0;
    int total_in = 0;
    for (int u = 0; u < n; ++u) {
        const TaskNode *node = &dag->nodes[u];
        CHECK(node->id == u);

        int count_out = 0;
        for (const AdjEdge *e = node->succ_head; e != NULL; e = e->next) {
            int v = e->target_id;
            CHECK(v >= 0 && v < n && v != u);
            CHECK(pos[u] < pos[v]);
            CHECK(dag_has_edge(dag, u, v));

            bool found_reverse = false;
            for (const AdjEdge *pe = dag->nodes[v].pred_head; pe != NULL; pe = pe->next) {
                if (pe->target_id == u) {
                    CHECK_NEAR(pe->data_size, e->data_size, 1e-12);
                    found_reverse = true;
                    break;
                }
            }
            CHECK(found_reverse);
            count_out++;
        }
        CHECK(count_out == node->out_degree);
        total_out += count_out;

        int count_in = 0;
        for (const AdjEdge *e = node->pred_head; e != NULL; e = e->next) {
            count_in++;
        }
        CHECK(count_in == node->in_degree);
        total_in += count_in;
    }

    CHECK(total_out == dag->num_edges);
    CHECK(total_in == dag->num_edges);
    return 0;
}

static int verify_dag_invariants(DAG *dag)
{
    CHECK(dag != NULL);
    CHECK(dag->num_tasks > 0);
    CHECK(dag->num_core_types > 0);
    CHECK(dag_kahn_sort(dag) == DAG_OK);
    CHECK(dag->is_topo_valid);

    int *pos = (int *)malloc((size_t)dag->num_tasks * sizeof(int));
    CHECK(pos != NULL);
    int rc = verify_dag_invariants_with_pos(dag, pos);
    free(pos);
    return rc;
}

static int compare_dags_exact(const DAG *a, const DAG *b)
{
    CHECK(a != NULL && b != NULL);
    CHECK(a->num_tasks == b->num_tasks);
    CHECK(a->num_edges == b->num_edges);
    CHECK(a->num_core_types == b->num_core_types);
    CHECK(a->seed == b->seed);
    CHECK(strcmp(a->desc, b->desc) == 0);

    for (int i = 0; i < a->num_tasks; ++i) {
        const TaskNode *na = &a->nodes[i];
        const TaskNode *nb = &b->nodes[i];
        CHECK(na->task_class == nb->task_class);
        CHECK_NEAR(na->workload, nb->workload, 1e-9);
        CHECK_NEAR(na->deadline, nb->deadline, 1e-9);
        CHECK(na->in_degree == nb->in_degree);
        CHECK(na->out_degree == nb->out_degree);
        for (int c = 0; c < a->num_core_types; ++c) {
            CHECK_NEAR(na->exec_cost[c], nb->exec_cost[c], 1e-9);
        }

        const AdjEdge *ea = na->succ_head;
        const AdjEdge *eb = nb->succ_head;
        while (ea != NULL && eb != NULL) {
            CHECK(ea->target_id == eb->target_id);
            CHECK_NEAR(ea->data_size, eb->data_size, 1e-9);
            ea = ea->next;
            eb = eb->next;
        }
        CHECK(ea == NULL && eb == NULL);
    }
    return 0;
}

static int test_heft_golden_example(void)
{
    DAGStatus st = DAG_OK;
    DAG *dag = dag_gen_heft_example(&st);
    CHECK(st == DAG_OK && dag != NULL);
    CHECK(verify_dag_invariants(dag) == 0);
    CHECK(dag_compute_rank_u(dag, 1.0) == DAG_OK);

    /* Exact rank_u values from Topcuoglu et al., IEEE TPDS 2002 (Table 1 / Fig. 1). */
    const double expected_rank[10] = {
        108.0,       /* n1 */
        77.0,        /* n2 */
        80.0,        /* n3 */
        80.0,        /* n4 */
        69.0,        /* n5 */
        190.0 / 3.0, /* n6 = 63.333333... */
        128.0 / 3.0, /* n7 = 42.666667... */
        107.0 / 3.0, /* n8 = 35.666667... */
        133.0 / 3.0, /* n9 = 44.333333... */
        44.0 / 3.0   /* n10 = 14.666667... */
    };

    for (int i = 0; i < 10; ++i) {
        CHECK(dag->nodes[i].rank_computed);
        CHECK_NEAR(dag->nodes[i].rank_u, expected_rank[i], 1e-6);
    }
    /* n3 and n4 tie on paper; a last-bit difference would reverse their dispatch order. */
    CHECK(!(dag->nodes[2].rank_u < dag->nodes[3].rank_u));
    CHECK(!(dag->nodes[2].rank_u > dag->nodes[3].rank_u));

    DagStats stats;
    CHECK(dag_compute_stats(dag, 1.0, &stats) == DAG_OK);
    CHECK(stats.num_tasks == 10);
    CHECK(stats.num_edges == 15);
    CHECK(stats.num_roots == 1);
    CHECK(stats.num_sinks == 1);
    CHECK(stats.max_depth_layers == 4);
    CHECK_NEAR(stats.min_seq_time, 127.0, 1e-9);
    CHECK_NEAR(stats.cp_min, 41.0, 1e-9);

    const char *heft_path = DAG_DATA_DIR "/heft_paper_10nodes.dag";
    FILE *probe = fopen(heft_path, "r");
    CHECK(probe != NULL);
    (void)fclose(probe);
    DAG *from_file = dag_load_file(heft_path, &st);
    CHECK(st == DAG_OK && from_file != NULL);
    CHECK(compare_dags_exact(dag, from_file) == 0);
    CHECK(dag_compute_rank_u(from_file, 1.0) == DAG_OK);
    for (int i = 0; i < 10; ++i) {
        CHECK_NEAR(from_file->nodes[i].rank_u, expected_rank[i], 1e-6);
    }
    dag_destroy(from_file);

    dag_destroy(dag);
    return 0;
}

static int test_edge_validation_and_cycles(void)
{
    DAG *dag = dag_create(4, 2);
    CHECK(dag != NULL);

    CHECK(dag_add_edge(dag, 0, 0, 1.0) == DAG_ERR_SELF_LOOP);
    CHECK(dag_add_edge(dag, -1, 1, 1.0) == DAG_ERR_OUT_OF_RANGE);
    CHECK(dag_add_edge(dag, 0, 4, 1.0) == DAG_ERR_OUT_OF_RANGE);
    CHECK(dag_add_edge(dag, 0, 1, -5.0) == DAG_ERR_INVALID_ARG);

    CHECK(dag_add_edge(dag, 0, 1, 5.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 0, 1, 5.0) == DAG_ERR_DUPLICATE_EDGE);
    CHECK(dag_add_edge(dag, 1, 2, 5.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 2, 0, 5.0) == DAG_OK);
    CHECK(dag_kahn_sort(dag) == DAG_ERR_CYCLE);
    dag_destroy(dag);

    dag = dag_create(3, 2);
    CHECK(dag != NULL);
    CHECK(dag_add_edge(dag, 0, 1, 1.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 1, 2, 1.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 2, 0, 1.0) == DAG_OK);
    CHECK(dag_kahn_sort(dag) == DAG_ERR_CYCLE);
    CHECK(!dag->is_topo_valid);
    CHECK(dag_compute_rank_u(dag, 1.0) == DAG_ERR_CYCLE);
    dag_destroy(dag);

    /* 2-node cycle */
    dag = dag_create(2, 1);
    CHECK(dag != NULL);
    CHECK(dag_add_edge(dag, 0, 1, 1.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 1, 0, 1.0) == DAG_OK);
    CHECK(dag_kahn_sort(dag) == DAG_ERR_CYCLE);
    dag_destroy(dag);

    return 0;
}

static int test_round_trip_io(void)
{
    const char *tmp_path = "test_tmp_roundtrip.dag";
    const char *bad_path = "test_tmp_bad.dag";

    DAGStatus st = DAG_OK;
    DagRandomConfig cfg = dag_random_config_default();
    cfg.num_tasks = 50;
    cfg.num_core_types = 3;
    cfg.ccr = 1.25;
    cfg.seed = 20261116;

    DAG *orig = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && orig != NULL);
    CHECK(dag_compute_rank_u(orig, 1.0) == DAG_OK);

    CHECK(dag_save_file(orig, tmp_path) == DAG_OK);

    DAG *loaded = dag_load_file(tmp_path, &st);
    CHECK(st == DAG_OK && loaded != NULL);
    CHECK(verify_dag_invariants(loaded) == 0);
    CHECK(dag_compute_rank_u(loaded, 1.0) == DAG_OK);
    CHECK(compare_dags_exact(orig, loaded) == 0);

    for (int i = 0; i < orig->num_tasks; ++i) {
        CHECK_NEAR(orig->nodes[i].rank_u, loaded->nodes[i].rank_u, 1e-6);
    }

    dag_destroy(orig);
    dag_destroy(loaded);
    (void)remove(tmp_path);

    /* Test loading a cyclic .dag file */
    FILE *fp = fopen(bad_path, "w");
    CHECK(fp != NULL);
    (void)fprintf(fp, "DAG_FORMAT 1.0\n"
                      "TASKS 2\n"
                      "CORES 2\n"
                      "T 0 0 10 -1 10 20\n"
                      "T 1 0 10 -1 10 20\n"
                      "E 0 1 5\n"
                      "E 1 0 5\n");
    (void)fclose(fp);

    DAG *cyclic = dag_load_file(bad_path, &st);
    CHECK(cyclic == NULL);
    CHECK(st == DAG_ERR_CYCLE);
    (void)remove(bad_path);

    return 0;
}

static int test_bad_files(void)
{
    static const struct {
        const char *body;
        DAGStatus want;
    } cases[] = {
        {"", DAG_ERR_FORMAT},
        {"TASKS 1\nCORES 1\nT 0 0 1 -1 1\n", DAG_ERR_FORMAT}, /* no DAG_FORMAT */
        {"DAG_FORMAT 1.0\nTASKS 1x\nCORES 1\nT 0 0 1 -1 1\n", DAG_ERR_FORMAT},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 2\nT 0 0 1 -1 1\n", DAG_ERR_FORMAT}, /* cost missing */
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 abc\n", DAG_ERR_FORMAT},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 nan\n", DAG_ERR_FORMAT},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 1 9\n", DAG_ERR_FORMAT}, /* extra token */
        {"DAG_FORMAT 1.0\nTASKS 2\nCORES 1\nT 0 0 1 -1 1\n", DAG_ERR_FORMAT},   /* task missing */
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 1\nT 0 0 1 -1 1\n", DAG_ERR_FORMAT},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 1 0 1 -1 1\n", DAG_ERR_OUT_OF_RANGE},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 1\nE 0 0 5\n", DAG_ERR_SELF_LOOP},
        {"DAG_FORMAT 1.0\nTASKS 1\nCORES 1\nT 0 0 1 -1 1\nE 0 3 5\n", DAG_ERR_OUT_OF_RANGE},
        {"DAG_FORMAT 1.0\nTASKS 2\nCORES 1\nT 0 0 1 -1 1\nT 1 0 1 -1 1\nE 0 1 5\nE 0 1 5\n",
         DAG_ERR_DUPLICATE_EDGE},
    };
    const char *path = "test_tmp_malformed.dag";
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; ++k) {
        FILE *fp = fopen(path, "w");
        CHECK(fp != NULL);
        (void)fputs(cases[k].body, fp);
        (void)fclose(fp);
        DAGStatus st = DAG_OK;
        DAG *dag = dag_load_file(path, &st);
        (void)remove(path);
        if (dag != NULL || st != cases[k].want) {
            (void)fprintf(stderr, "  bad file case %zu: got %s\n", k, dag_status_str(st));
        }
        CHECK(dag == NULL);
        CHECK(st == cases[k].want);
    }

    DAGStatus st = DAG_OK;
    CHECK(dag_load_file("test_tmp_no_such_file.dag", &st) == NULL);
    CHECK(st == DAG_ERR_IO);
    return 0;
}

/* A NUL byte used to hide the rest of its line and swallow the next one. */
static int test_nul_byte_rejected(void)
{
#define NUL_HEAD "DAG_FORMAT 1.0\nTASKS 2\nCORES 1\nT 0 0 1 -1 1\nT 1 0 1 -1 1\n"
    static const char in_comment[] = NUL_HEAD "# note\0\nE 0 1 5\n";
    static const char line_start[] = NUL_HEAD "\0E 0 1 5\n";
    static const char after_edge[] = NUL_HEAD "E 0 1 5\0 junk\n";
    static const char at_end[] = NUL_HEAD "E 0 1 5\n\0";
#undef NUL_HEAD
    /* sizeof - 1: leave out the terminator the compiler adds, keep our own NUL. */
    const struct {
        const char *data;
        size_t len;
    } cases[] = {{in_comment, sizeof in_comment - 1},
                 {line_start, sizeof line_start - 1},
                 {after_edge, sizeof after_edge - 1},
                 {at_end, sizeof at_end - 1}};
    const char *path = "test_tmp_nul.dag";
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; ++k) {
        FILE *fp = fopen(path, "wb");
        CHECK(fp != NULL);
        size_t written = fwrite(cases[k].data, 1, cases[k].len, fp);
        (void)fclose(fp);
        CHECK(written == cases[k].len);
        DAGStatus st = DAG_OK;
        DAG *dag = dag_load_file(path, &st);
        (void)remove(path);
        bool loaded = dag != NULL;
        dag_destroy(dag);
        CHECK(!loaded);
        CHECK(st == DAG_ERR_FORMAT);
    }
    return 0;
}

static bool same_bits(double a, double b)
{
    uint64_t x = 0;
    uint64_t y = 0;
    memcpy(&x, &a, sizeof x);
    memcpy(&y, &b, sizeof y);
    return x == y;
}

/* Saving and loading must return exactly the same numbers, not just close ones. */
static int test_save_load_exact(void)
{
    DagHeftRandomConfig cfg = dag_heft_random_config_default();
    cfg.num_tasks = 60;
    DAGStatus st = DAG_OK;
    DAG *a = dag_gen_heft_random(&cfg, &st);
    CHECK(a != NULL);
    for (int i = 0; i < a->num_tasks; ++i) {
        a->nodes[i].deadline = 100.0 / (double)(i + 3);
    }
    const char *path = "test_tmp_exact.dag";
    CHECK(dag_save_file(a, path) == DAG_OK);
    DAG *b = dag_load_file(path, &st);
    (void)remove(path);
    CHECK(b != NULL);
    CHECK(b->num_tasks == a->num_tasks && b->num_edges == a->num_edges);
    for (int i = 0; i < a->num_tasks; ++i) {
        const TaskNode *x = &a->nodes[i];
        const TaskNode *y = &b->nodes[i];
        CHECK(same_bits(x->workload, y->workload));
        CHECK(same_bits(x->deadline, y->deadline));
        for (int c = 0; c < a->num_core_types; ++c) {
            CHECK(same_bits(x->exec_cost[c], y->exec_cost[c]));
        }
        const AdjEdge *f = y->succ_head;
        for (const AdjEdge *e = x->succ_head; e != NULL; e = e->next) {
            CHECK(f != NULL && f->target_id == e->target_id);
            CHECK(same_bits(e->data_size, f->data_size));
            f = f->next;
        }
        CHECK(f == NULL);
    }
    dag_destroy(a);
    dag_destroy(b);
    return 0;
}

/* Chain 0 -> 1 -> 2 plus task 3; every task costs 1. */
static int test_rank_cleared_on_change(void)
{
    const double one = 1.0;
    const double five = 5.0;
    DAG *dag = dag_create(4, 1);
    CHECK(dag != NULL);
    for (int i = 0; i < 4; ++i) {
        CHECK(dag_set_task(dag, i, TASK_GENERIC, 1.0, -1.0, &one) == DAG_OK);
    }
    CHECK(dag_add_edge(dag, 0, 1, 1.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 1, 2, 1.0) == DAG_OK);
    CHECK(dag_compute_rank_u(dag, 1.0) == DAG_OK);
    CHECK_NEAR(dag->nodes[0].rank_u, 5.0, 1e-9);

    /* Edge 2 -> 3 also changes the rank of ancestors 0 and 1. */
    CHECK(dag_add_edge(dag, 2, 3, 1.0) == DAG_OK);
    for (int i = 0; i < 4; ++i) {
        CHECK(!dag->nodes[i].rank_computed);
    }
    DAGStatus st = DAG_OK;
    DagCsr *csr = dag_export_csr(dag, false, 1.0, &st);
    CHECK(csr != NULL && csr->rank_u == NULL); /* no rank rather than an old one */
    dag_csr_destroy(csr);
    csr = dag_export_csr(dag, true, 1.0, &st);
    CHECK(csr != NULL && csr->rank_u != NULL);
    CHECK_NEAR(csr->rank_u[0], 7.0, 1e-9);
    CHECK_NEAR(csr->rank_u[2], 3.0, 1e-9);

    /* Importing adds edges too, but must keep the ranks stored in the CSR. */
    DAG *copy = dag_import_csr(csr, &st);
    CHECK(copy != NULL && copy->nodes[0].rank_computed);
    CHECK_NEAR(copy->nodes[0].rank_u, 7.0, 1e-9);
    dag_destroy(copy);
    dag_csr_destroy(csr);

    /* A rejected edge changes nothing; a new cost clears the ranks of ancestors. */
    CHECK(dag_add_edge(dag, 2, 3, 1.0) == DAG_ERR_DUPLICATE_EDGE);
    CHECK(dag->nodes[0].rank_computed);
    CHECK(dag_set_task(dag, 3, TASK_GENERIC, 5.0, -1.0, &five) == DAG_OK);
    CHECK(!dag->nodes[0].rank_computed);
    CHECK(dag_compute_rank_u(dag, 1.0) == DAG_OK);
    CHECK_NEAR(dag->nodes[0].rank_u, 11.0, 1e-9);
    dag_destroy(dag);
    return 0;
}

/* Tasks of cost 1 with latency 10: 0 -(0 bytes)-> 1 -(5 bytes)-> 2. */
static int test_rank_zero_byte_edge(void)
{
    const double one = 1.0;
    DAG *dag = dag_create(3, 1);
    CHECK(dag != NULL);
    for (int i = 0; i < 3; ++i) {
        CHECK(dag_set_task(dag, i, TASK_GENERIC, 1.0, -1.0, &one) == DAG_OK);
    }
    CHECK(dag_add_edge(dag, 0, 1, 0.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 1, 2, 5.0) == DAG_OK);
    DagRankConfig cfg = dag_rank_config_default(1.0);
    cfg.comm_latency = 10.0;
    CHECK(dag_compute_rank_u_ex(dag, &cfg) == DAG_OK);
    CHECK_NEAR(dag->nodes[1].rank_u, 17.0, 1e-9); /* 1 + (10 + 5) + 1 */
    CHECK_NEAR(dag->nodes[0].rank_u, 18.0, 1e-9); /* no latency on the empty edge */
    dag_destroy(dag);
    return 0;
}

/* Two tasks with P = 1, E = 4, joined by 5 bytes; L = 2, 1 byte/us. */
static int test_export_for_cores(void)
{
    const double costs[2] = {1.0, 4.0};
    DAG *dag = dag_create(2, 2);
    CHECK(dag != NULL);
    CHECK(dag_set_task(dag, 0, TASK_GENERIC, 1.0, -1.0, costs) == DAG_OK);
    CHECK(dag_set_task(dag, 1, TASK_GENERIC, 1.0, -1.0, costs) == DAG_OK);
    CHECK(dag_add_edge(dag, 0, 1, 5.0) == DAG_OK);
    CHECK(dag_compute_rank_u(dag, 1.0) == DAG_OK); /* equal weights: must be replaced */

    /* 2P + 4E: mean cost (2 * 1 + 4 * 4) / 6 = 3. */
    DAGStatus st = DAG_OK;
    DagCsr *csr = dag_export_csr_for_cores(dag, 2, 4, 2.0, 1.0, 26.0, &st);
    CHECK(csr != NULL && st == DAG_OK && csr->rank_u != NULL && csr->deadline != NULL);
    CHECK_NEAR(csr->rank_u[1], 3.0, 1e-9);
    CHECK_NEAR(csr->rank_u[0], 13.0, 1e-9);  /* 3 + (2 + 5) + 3 */
    CHECK_NEAR(csr->deadline[0], 6.0, 1e-9); /* 26 * (1 - (13 - 3) / 13) */
    CHECK_NEAR(csr->deadline[1], 26.0, 1e-9);
    dag_csr_destroy(csr);

    /* Other core counts give other ranks; deadline 0 keeps the previous ones. */
    csr = dag_export_csr_for_cores(dag, 1, 0, 2.0, 1.0, 0.0, &st);
    CHECK(csr != NULL && csr->rank_u != NULL && csr->deadline != NULL);
    CHECK_NEAR(csr->rank_u[0], 9.0, 1e-9); /* 1 + 7 + 1 */
    CHECK_NEAR(csr->deadline[0], 6.0, 1e-9);
    dag_csr_destroy(csr);

    CHECK(dag_export_csr_for_cores(dag, 0, 0, 0.0, 1.0, 0.0, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);
    CHECK(dag_export_csr_for_cores(dag, -1, 4, 0.0, 1.0, 0.0, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);
    CHECK(dag_export_csr_for_cores(dag, 2, 4, 0.0, 1.0, -5.0, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);
    CHECK(dag_export_csr_for_cores(dag, 2, 4, 0.0, 0.0, 0.0, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);
    dag_destroy(dag);

    /* HEFT paper example: three columns are three cores, equally weighted. */
    dag = dag_gen_heft_example(&st);
    CHECK(dag != NULL);
    csr = dag_export_csr_for_cores(dag, 1, 2, 0.0, 1.0, 0.0, &st);
    CHECK(csr != NULL && csr->rank_u != NULL);
    CHECK_NEAR(csr->rank_u[0], 108.0, 1e-6);
    CHECK_NEAR(csr->rank_u[2], 80.0, 1e-9);
    dag_csr_destroy(csr);
    CHECK(dag_export_csr_for_cores(dag, 2, 4, 0.0, 1.0, 0.0, &st) == NULL); /* 3 columns, 6 cores */
    CHECK(st == DAG_ERR_INVALID_ARG);
    dag_destroy(dag);
    return 0;
}

/* Main experiment: E is never faster than P, and the mean E/P ratio is the one requested. */
static int test_main_experiment_costs(void)
{
    static const double ratios[] = {1.0, 1.2, 1.5, 2.0, 3.0};
    for (size_t r = 0; r < sizeof ratios / sizeof ratios[0]; ++r) {
        double sum = 0.0;
        double class_sum[3] = {0.0, 0.0, 0.0};
        int class_n[3] = {0, 0, 0};
        int n = 0;
        for (uint64_t seed = 1; seed <= 50; ++seed) {
            DagHeftRandomConfig cfg = dag_main_experiment_config();
            cfg.speed_ratio = ratios[r];
            cfg.seed = seed;
            DAGStatus st = DAG_OK;
            DAG *dag = dag_gen_heft_random(&cfg, &st);
            CHECK(dag != NULL);
            CHECK_NEAR(dag_compute_ccr(dag, 1.0), cfg.ccr, 1e-9);
            for (int i = 0; i < dag->num_tasks; ++i) {
                const TaskNode *t = &dag->nodes[i];
                double q = t->exec_cost[1] / t->exec_cost[0];
                CHECK(q >= 1.0);
                CHECK(t->exec_cost[0] >= cfg.min_avg_cost && t->exec_cost[0] <= cfg.max_avg_cost);
                sum += q;
                class_sum[t->task_class] += q;
                class_n[t->task_class]++;
                n++;
            }
            dag_destroy(dag);
        }
        CHECK_NEAR(sum / n, ratios[r], 0.02 * ratios[r]);
        if (ratios[r] > 1.0) {
            double generic = class_sum[TASK_GENERIC] / class_n[TASK_GENERIC];
            CHECK(class_sum[TASK_COMPUTE_BOUND] / class_n[TASK_COMPUTE_BOUND] > generic);
            CHECK(class_sum[TASK_MEMORY_BOUND] / class_n[TASK_MEMORY_BOUND] < generic);
        }
    }
    DagHeftRandomConfig bad = dag_main_experiment_config();
    bad.speed_ratio = 0.5; /* E faster than P */
    DAGStatus st = DAG_OK;
    CHECK(dag_gen_heft_random(&bad, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);
    return 0;
}

static int test_random_determinism_and_virtual(void)
{
    DAGStatus st = DAG_OK;
    DagRandomConfig cfg = dag_random_config_default();
    cfg.num_tasks = 60;
    cfg.num_core_types = 2;
    cfg.fat = 0.6;
    cfg.density = 0.4;
    cfg.jump = 3;
    cfg.ccr = 0.75;
    cfg.seed = 777;

    DAG *a = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && a != NULL);
    DAG *b = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && b != NULL);
    CHECK(compare_dags_exact(a, b) == 0);
    CHECK_NEAR(dag_compute_ccr(a, 1.0), 0.75, 1e-6);

    cfg.seed = 778;
    DAG *c = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && c != NULL);
    CHECK(fabs(a->nodes[0].workload - c->nodes[0].workload) > 1e-12 ||
          a->num_edges != c->num_edges);

    cfg.add_virtual_entry_exit = true;
    DAG *v = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && v != NULL);
    CHECK(v->num_tasks == 62);
    CHECK(verify_dag_invariants(v) == 0);
    DagStats stats;
    CHECK(dag_compute_stats(v, 1.0, &stats) == DAG_OK);
    CHECK(stats.num_roots == 1);
    CHECK(stats.num_sinks == 1);
    CHECK_NEAR(v->nodes[0].exec_cost[0], 0.0, 1e-12);
    CHECK_NEAR(v->nodes[v->num_tasks - 1].exec_cost[0], 0.0, 1e-12);

    dag_destroy(a);
    dag_destroy(b);
    dag_destroy(c);
    dag_destroy(v);
    return 0;
}

static int test_gaussian_and_fft(void)
{
    DAGStatus st = DAG_OK;

    /* Gaussian m=2, 3, 5 */
    const int ms[3] = {2, 3, 5};
    for (int idx = 0; idx < 3; ++idx) {
        int m = ms[idx];
        DAG *g = dag_gen_gaussian(m, 2, 1.5, 2.0, 100 + (uint64_t)m, &st);
        CHECK(st == DAG_OK && g != NULL);
        CHECK(g->num_tasks == (m * m + m - 2) / 2);
        CHECK(g->num_edges == m * m - m - 1);
        CHECK(verify_dag_invariants(g) == 0);
        CHECK(dag_compute_rank_u(g, 1.0) == DAG_OK);
        CHECK_NEAR(dag_compute_ccr(g, 1.0), 1.5, 1e-6);

        DagStats stats;
        CHECK(dag_compute_stats(g, 1.0, &stats) == DAG_OK);
        CHECK(stats.num_roots == 1);
        CHECK(stats.num_sinks == 1);
        dag_destroy(g);
    }

    /* FFT N=2, 4, 8, 16 */
    const int ns[4] = {2, 4, 8, 16};
    for (int idx = 0; idx < 4; ++idx) {
        int n = ns[idx];
        int p = idx + 1;
        DAG *f = dag_gen_fft(n, 2, 0.8, 2.0, 200 + (uint64_t)n, &st);
        CHECK(st == DAG_OK && f != NULL);
        CHECK(f->num_tasks == (2 * n - 1) + n * p);
        CHECK(f->num_edges == (2 * n - 2) + 2 * n * p);
        CHECK(verify_dag_invariants(f) == 0);
        CHECK(dag_compute_rank_u(f, 1.0) == DAG_OK);
        CHECK_NEAR(dag_compute_ccr(f, 1.0), 0.8, 1e-6);

        DagStats stats;
        CHECK(dag_compute_stats(f, 1.0, &stats) == DAG_OK);
        CHECK(stats.num_roots == 1);
        CHECK(stats.num_sinks == n);
        dag_destroy(f);
    }

    /* Non-power-of-two FFT should fail cleanly */
    DAG *bad_fft = dag_gen_fft(6, 2, 1.0, 2.0, 1, &st);
    CHECK(bad_fft == NULL && st == DAG_ERR_INVALID_ARG);

    return 0;
}

static int test_large_scale_10k(void)
{
    DAGStatus st = DAG_OK;
    DagRandomConfig cfg = dag_random_config_default();
    cfg.num_tasks = 10000;
    cfg.num_core_types = 2;
    cfg.fat = 0.5;
    cfg.density = 0.1;
    cfg.jump = 2;
    cfg.ccr = 1.0;
    cfg.seed = 9999;

    clock_t t0 = clock();
    DAG *big = dag_gen_random(&cfg, &st);
    CHECK(st == DAG_OK && big != NULL);
    CHECK(verify_dag_invariants(big) == 0);
    CHECK(dag_compute_rank_u(big, 1.0) == DAG_OK);
    clock_t t1 = clock();

    double ms = 1000.0 * (double)(t1 - t0) / (double)CLOCKS_PER_SEC;
    (void)printf("    [info] 10k random DAG (%d edges) gen+verify+rank_u: %.2f ms\n",
                 big->num_edges, ms);
    dag_destroy(big);

    /* 10k deep linear chain to prove stack-overflow safety in rank_u */
    DAG *chain = dag_create(10000, 2);
    CHECK(chain != NULL);
    double costs[2] = {1.0, 2.0};
    for (int i = 0; i < 10000; ++i) {
        CHECK(dag_set_task(chain, i, TASK_GENERIC, 1.0, -1.0, costs) == DAG_OK);
        if (i > 0) {
            CHECK(dag_add_edge(chain, i - 1, i, 0.5) == DAG_OK);
        }
    }
    CHECK(dag_kahn_sort(chain) == DAG_OK);
    CHECK(dag_compute_rank_u(chain, 1.0) == DAG_OK);
    /*
     * Each node adds avg_cost = 1.5 and edge = 0.5 => step = 2.0 per hop;
     * node 9999 = 1.5, and CP_MIN = 10000 * 1.0 = 10000.0.
     */
    CHECK_NEAR(chain->nodes[9999].rank_u, 1.5, 1e-9);
    CHECK_NEAR(chain->nodes[0].rank_u, 1.5 + 9999.0 * 2.0, 1e-6);
    DagStats chain_stats;
    CHECK(dag_compute_stats(chain, 1.0, &chain_stats) == DAG_OK);
    CHECK_NEAR(chain_stats.cp_min, 10000.0, 1e-9);
    dag_destroy(chain);

    return 0;
}

typedef struct TestCommModel {
    double latency;
    double bandwidth;
} TestCommModel;

static double test_b6_comm_cb(double data_size, void *ctx)
{
    const TestCommModel *m = (const TestCommModel *)ctx;
    return m->latency + (data_size / m->bandwidth);
}

static int test_csr_adapter_and_sched_sim_compat(void)
{
    DAGStatus st = DAG_OK;
    DAG *heft = dag_gen_heft_example(&st);
    CHECK(st == DAG_OK && heft != NULL);

    DagCsr *csr = dag_export_csr(heft, true, 1.0, &st);
    CHECK(st == DAG_OK && csr != NULL);
    CHECK(csr->v == 10 && csr->e == 15 && csr->num_core_types == 3);
    CHECK(csr->deadline == NULL);
    CHECK(csr->rank_u != NULL && csr->workload != NULL && csr->exec_cost != NULL);
    CHECK_NEAR(csr->cp_min, 41.0, 1e-9);

    /* Exact CSR arrays from AVG-Junior/sched-sim PR #5 test_heft_example.c. */
    static const int exp_succ_off[11] = {0, 5, 7, 8, 10, 11, 12, 13, 14, 15, 15};
    static const int exp_succ[15] = {1, 2, 3, 4, 5, 7, 8, 6, 7, 8, 8, 7, 9, 9, 9};
    static const int exp_pred_off[11] = {0, 0, 1, 2, 3, 4, 5, 6, 9, 12, 15};
    static const int exp_pred[15] = {0, 0, 0, 0, 0, 2, 1, 3, 5, 1, 3, 4, 6, 7, 8};
    static const double exp_data[15] = {18, 12, 9, 11, 14, 19, 16, 23, 27, 23, 13, 15, 17, 11, 13};

    for (int i = 0; i <= 10; ++i) {
        CHECK(csr->succ_off[i] == exp_succ_off[i]);
        CHECK(csr->pred_off[i] == exp_pred_off[i]);
    }
    for (int k = 0; k < 15; ++k) {
        CHECK(csr->succ[k] == exp_succ[k]);
        CHECK(csr->pred[k] == exp_pred[k]);
        CHECK_NEAR(csr->edge_data[k], exp_data[k], 1e-9);
    }

    for (int dst = 0; dst < csr->v; ++dst) {
        for (int pk = csr->pred_off[dst]; pk < csr->pred_off[dst + 1]; ++pk) {
            int src = csr->pred[pk];
            int eid = csr->pred_edge_id[pk];
            CHECK(eid >= csr->succ_off[src] && eid < csr->succ_off[src + 1]);
            CHECK(csr->succ[eid] == dst);
        }
    }

    DAG *rebuilt = dag_import_csr(csr, &st);
    CHECK(st == DAG_OK && rebuilt != NULL);
    dag_set_desc(rebuilt, heft->desc);
    CHECK(compare_dags_exact(heft, rebuilt) == 0);

    dag_destroy(rebuilt);
    dag_csr_destroy(csr);
    dag_destroy(heft);

    /* Zero-edge single-task DAG export (matches sched-sim single-task contract). */
    DAG *single = dag_create(1, 2);
    CHECK(single != NULL);
    double single_costs[2] = {4.0, 8.0};
    CHECK(dag_set_task(single, 0, TASK_COMPUTE_BOUND, 4.0, -1.0, single_costs) == DAG_OK);
    DagCsr *scsr = dag_export_csr(single, false, 1.0, &st);
    CHECK(st == DAG_OK && scsr != NULL);
    CHECK(scsr->v == 1 && scsr->e == 0);
    CHECK(scsr->succ == NULL && scsr->pred == NULL && scsr->edge_data == NULL);
    CHECK(scsr->pred_edge_id == NULL && scsr->rank_u == NULL && scsr->deadline == NULL);
    CHECK(scsr->succ_off[0] == 0 && scsr->succ_off[1] == 0);
    CHECK(scsr->pred_off[0] == 0 && scsr->pred_off[1] == 0);
    CHECK_NEAR(scsr->cp_min, 4.0, 1e-9);

    dag_csr_destroy(scsr);
    dag_destroy(single);
    return 0;
}

static int test_heft_random_and_comm_extensions(void)
{
    DAGStatus st = DAG_OK;
    DagHeftRandomConfig hcfg = dag_heft_random_config_default();
    hcfg.num_tasks = 40;
    hcfg.num_core_types = 2;
    hcfg.alpha = 1.0;
    hcfg.max_out_degree = 3;
    hcfg.ccr = 1.5;
    hcfg.beta = 0.5;
    hcfg.comm_latency = 2.0;
    hcfg.comm_bandwidth = 4.0;
    hcfg.seed = 1234;

    DAG *g1 = dag_gen_heft_random(&hcfg, &st);
    CHECK(st == DAG_OK && g1 != NULL);
    DAG *g2 = dag_gen_heft_random(&hcfg, &st);
    CHECK(st == DAG_OK && g2 != NULL);
    CHECK(verify_dag_invariants(g1) == 0);
    CHECK(compare_dags_exact(g1, g2) == 0);
    dag_destroy(g2);

    /* Verify CCR matches the B6 (L + bytes/bw) communication model. */
    double total_work = 0.0;
    double total_b6_comm = 0.0;
    for (int i = 0; i < g1->num_tasks; ++i) {
        total_work += dag_avg_exec_cost(g1, i);
        for (const AdjEdge *e = g1->nodes[i].succ_head; e != NULL; e = e->next) {
            total_b6_comm += hcfg.comm_latency + (e->data_size / hcfg.comm_bandwidth);
        }
    }
    CHECK_NEAR(total_b6_comm / total_work, hcfg.ccr, 1e-6);

    /* Compare callback vs explicit (L, bw) and physical core counts (2P + 4E). */
    int core_counts[2] = {2, 4};
    DagRankConfig rcfg = dag_rank_config_default(hcfg.comm_bandwidth);
    rcfg.comm_latency = hcfg.comm_latency;
    rcfg.core_counts = core_counts;
    CHECK(dag_compute_rank_u_ex(g1, &rcfg) == DAG_OK);

    double expected_rank0 = g1->nodes[0].rank_u;
    TestCommModel model = {hcfg.comm_latency, hcfg.comm_bandwidth};
    DagRankConfig cb_cfg = dag_rank_config_default(1.0);
    cb_cfg.core_counts = core_counts;
    cb_cfg.avg_comm_fn = test_b6_comm_cb;
    cb_cfg.comm_ctx = &model;
    CHECK(dag_compute_rank_u_ex(g1, &cb_cfg) == DAG_OK);
    CHECK_NEAR(g1->nodes[0].rank_u, expected_rank0, 1e-9);

    /* Verify proportional per-task deadlines stay strictly positive and <= D. */
    DagStats stats;
    CHECK(dag_compute_stats(g1, hcfg.comm_bandwidth, &stats) == DAG_OK);
    double graph_d = 1.5 * stats.cp_min;
    CHECK(dag_assign_deadlines_proportional(g1, graph_d) == DAG_OK);
    double max_rank = 0.0;
    for (int i = 0; i < g1->num_tasks; ++i) {
        max_rank = fmax(max_rank, g1->nodes[i].rank_u);
    }
    for (int i = 0; i < g1->num_tasks; ++i) {
        CHECK(g1->nodes[i].deadline > 0.0 && g1->nodes[i].deadline <= graph_d + 1e-9);
        /* LFT(i) = D * (1 - (rank_u(i) - w(i)) / max rank), w weighted by 2P + 4E like rank_u. */
        const double *w = g1->nodes[i].exec_cost;
        double w_bar = (2.0 * w[0] + 4.0 * w[1]) / 6.0;
        CHECK_NEAR(g1->nodes[i].deadline,
                   graph_d * (1.0 - (g1->nodes[i].rank_u - w_bar) / max_rank), 1e-6);
    }

    DagCsr *csr = dag_export_csr(g1, false, hcfg.comm_bandwidth, &st);
    CHECK(st == DAG_OK && csr != NULL && csr->deadline != NULL);
    for (int i = 0; i < csr->v; ++i) {
        CHECK_NEAR(csr->deadline[i], g1->nodes[i].deadline, 1e-9);
    }

    dag_csr_destroy(csr);
    dag_destroy(g1);
    return 0;
}

/* Latency alone above the target: an error, not a graph whose real CCR is 0. */
static int test_ccr_below_latency(void)
{
    DagHeftRandomConfig cfg = dag_heft_random_config_default();
    cfg.ccr = 0.5;
    cfg.comm_latency = 10.0;
    DAGStatus st = DAG_OK;
    CHECK(dag_gen_heft_random(&cfg, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);

    /* The same graph without latency gives the limit: L * edges < ccr * work. */
    cfg.comm_latency = 0.0;
    DAG *dag = dag_gen_heft_random(&cfg, &st);
    CHECK(dag != NULL && st == DAG_OK);
    double work = 0.0;
    for (int i = 0; i < dag->num_tasks; ++i) {
        work += dag_avg_exec_cost(dag, i);
    }
    double limit = cfg.ccr * work / dag->num_edges;
    dag_destroy(dag);

    cfg.comm_latency = limit * 1.001;
    CHECK(dag_gen_heft_random(&cfg, &st) == NULL);
    CHECK(st == DAG_ERR_INVALID_ARG);

    cfg.comm_latency = limit * 0.999;
    dag = dag_gen_heft_random(&cfg, &st);
    CHECK(dag != NULL && st == DAG_OK);
    double comm = 0.0;
    for (int i = 0; i < dag->num_tasks; ++i) {
        for (const AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
            CHECK(e->data_size > 0.0);
            comm += cfg.comm_latency + e->data_size / cfg.comm_bandwidth;
        }
    }
    CHECK_NEAR(comm / work, cfg.ccr, 1e-9);
    dag_destroy(dag);

    /* CCR 0 needs no latency: every edge is empty. */
    cfg.ccr = 0.0;
    cfg.comm_latency = 10.0;
    dag = dag_gen_heft_random(&cfg, &st);
    CHECK(dag != NULL && st == DAG_OK && dag->num_edges > 0);
    for (int i = 0; i < dag->num_tasks; ++i) {
        for (const AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
            CHECK(e->data_size <= 0.0);
        }
    }
    dag_destroy(dag);

    /* One task has no edges, so there is nothing to calibrate. */
    cfg.num_tasks = 1;
    cfg.ccr = 0.5;
    dag = dag_gen_heft_random(&cfg, &st);
    CHECK(dag != NULL && st == DAG_OK);
    dag_destroy(dag);
    return 0;
}

/* Sizes near INT_MAX are refused before allocating; any jump past the last layer is equal. */
static int test_generator_int_limits(void)
{
    static const int sizes[] = {INT_MAX - 1, INT_MAX};
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; ++k) {
        for (int virt = 0; virt < 2; ++virt) {
            DAGStatus st = DAG_OK;
            DagRandomConfig r = dag_random_config_default();
            r.num_tasks = sizes[k];
            r.add_virtual_entry_exit = (virt == 1);
            CHECK(dag_gen_random(&r, &st) == NULL);
            CHECK(st == DAG_ERR_INVALID_ARG);

            st = DAG_OK;
            DagHeftRandomConfig h = dag_heft_random_config_default();
            h.num_tasks = sizes[k];
            h.add_virtual_entry_exit = (virt == 1);
            CHECK(dag_gen_heft_random(&h, &st) == NULL);
            CHECK(st == DAG_ERR_INVALID_ARG);
        }
    }

    DAGStatus st = DAG_OK;
    DagRandomConfig cfg = dag_random_config_default();
    cfg.num_tasks = 60;
    cfg.density = 0.0; /* leaves dead ends, which the jump-limited repair then connects */
    cfg.jump = cfg.num_tasks;
    DAG *a = dag_gen_random(&cfg, &st);
    CHECK(a != NULL && st == DAG_OK);
    cfg.jump = INT_MAX;
    DAG *b = dag_gen_random(&cfg, &st);
    CHECK(b != NULL && st == DAG_OK);
    dag_set_desc(b, a->desc); /* the description names the jump */
    CHECK(compare_dags_exact(a, b) == 0);
    dag_destroy(a);
    dag_destroy(b);
    return 0;
}

/* 3 tasks, 2 edges: offsets outside succ must be refused before succ is read. */
static int test_import_csr_bad_offsets(void)
{
    static const int bad[][4] = {
        {0, 1000000, 2, 2}, /* above e, then back down */
        {0, 3, 2, 2},       /* one above e */
        {0, -1, 2, 2},      /* negative */
        {0, 2, 1, 2},       /* inside 0..e, but decreasing */
        {1, 1, 2, 2},       /* does not start at 0 */
        {0, 1, 2, 3},       /* does not end at e */
    };
    DAG *dag = dag_create(3, 1);
    CHECK(dag != NULL);
    CHECK(dag_add_edge(dag, 0, 1, 1.0) == DAG_OK);
    CHECK(dag_add_edge(dag, 1, 2, 1.0) == DAG_OK);
    DAGStatus st = DAG_OK;
    DagCsr *csr = dag_export_csr(dag, false, 1.0, &st);
    CHECK(csr != NULL && csr->v == 3 && csr->e == 2);
    dag_destroy(dag);

    for (size_t k = 0; k < sizeof bad / sizeof bad[0]; ++k) {
        for (int i = 0; i < 4; ++i) {
            csr->succ_off[i] = bad[k][i];
        }
        st = DAG_OK;
        CHECK(dag_import_csr(csr, &st) == NULL);
        CHECK(st == DAG_ERR_FORMAT);
    }
    dag_csr_destroy(csr);
    return 0;
}

typedef int (*TestFn)(void);

static void run_test(const char *name, TestFn fn)
{
    g_tests_run++;
    (void)printf("[RUN ] %s\n", name);
    if (fn() == 0) {
        (void)printf("[PASS] %s\n", name);
    } else {
        (void)printf("[FAIL] %s\n", name);
        g_tests_failed++;
    }
}

int main(void)
{
    run_test("test_heft_golden_example", test_heft_golden_example);
    run_test("test_edge_validation_and_cycles", test_edge_validation_and_cycles);
    run_test("test_round_trip_io", test_round_trip_io);
    run_test("test_bad_files", test_bad_files);
    run_test("test_nul_byte_rejected", test_nul_byte_rejected);
    run_test("test_save_load_exact", test_save_load_exact);
    run_test("test_rank_cleared_on_change", test_rank_cleared_on_change);
    run_test("test_rank_zero_byte_edge", test_rank_zero_byte_edge);
    run_test("test_export_for_cores", test_export_for_cores);
    run_test("test_main_experiment_costs", test_main_experiment_costs);
    run_test("test_random_determinism_and_virtual", test_random_determinism_and_virtual);
    run_test("test_gaussian_and_fft", test_gaussian_and_fft);
    run_test("test_large_scale_10k", test_large_scale_10k);
    run_test("test_csr_adapter_and_sched_sim_compat", test_csr_adapter_and_sched_sim_compat);
    run_test("test_heft_random_and_comm_extensions", test_heft_random_and_comm_extensions);
    run_test("test_ccr_below_latency", test_ccr_below_latency);
    run_test("test_generator_int_limits", test_generator_int_limits);
    run_test("test_import_csr_bad_offsets", test_import_csr_bad_offsets);

    (void)printf("\nSummary: %d/%d tests passed.\n", g_tests_run - g_tests_failed, g_tests_run);
    return (g_tests_failed == 0) ? 0 : 1;
}
