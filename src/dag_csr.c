#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag_csr.h"

#include "dag_algo.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

static void set_csr_status(DAGStatus *out, DAGStatus st)
{
    if (out != NULL) {
        *out = st;
    }
}

void dag_csr_destroy(DagCsr *csr)
{
    if (csr == NULL) {
        return;
    }
    free(csr->succ_off);
    free(csr->succ);
    free(csr->pred_off);
    free(csr->pred);
    free(csr->edge_data);
    free(csr->pred_edge_id);
    free(csr->task_type);
    free(csr->workload);
    free(csr->exec_cost);
    free(csr->deadline);
    free(csr->rank_u);
    free(csr);
}

DagCsr *dag_export_csr(DAG *dag, bool populate_rank_u, double comm_bandwidth, DAGStatus *out_status)
{
    if (dag == NULL || dag->nodes == NULL || dag->num_tasks <= 0 || dag->num_edges < 0 ||
        dag->num_core_types <= 0 || dag->num_tasks >= INT_MAX) {
        set_csr_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }
    if (dag->num_core_types > INT_MAX / dag->num_tasks) {
        set_csr_status(out_status, DAG_ERR_OUT_OF_RANGE);
        return NULL;
    }

    int v = dag->num_tasks;
    int e = dag->num_edges;
    int c_types = dag->num_core_types;

    if (!dag->is_topo_valid) {
        DAGStatus st = dag_kahn_sort(dag);
        if (st != DAG_OK) {
            set_csr_status(out_status, st);
            return NULL;
        }
    }

    bool has_all_ranks = true;
    bool has_any_deadline = false;
    for (int i = 0; i < v; ++i) {
        if (!dag->nodes[i].rank_computed) {
            has_all_ranks = false;
        }
        if (dag->nodes[i].deadline >= 0.0) {
            has_any_deadline = true;
        }
    }

    if (populate_rank_u && !has_all_ranks) {
        DAGStatus st = dag_compute_rank_u(dag, comm_bandwidth);
        if (st != DAG_OK) {
            set_csr_status(out_status, st);
            return NULL;
        }
        has_all_ranks = true;
    }

    DagStats stats;
    double bw_for_stats = (isfinite(comm_bandwidth) && comm_bandwidth > 0.0) ? comm_bandwidth : 1.0;
    DAGStatus stats_st = dag_compute_stats(dag, bw_for_stats, &stats);
    if (stats_st != DAG_OK) {
        set_csr_status(out_status, stats_st);
        return NULL;
    }

    DagCsr *csr = (DagCsr *)calloc(1, sizeof(DagCsr));
    int *pred_cursor = (int *)malloc((size_t)v * sizeof(int));
    if (csr == NULL || pred_cursor == NULL) {
        free(pred_cursor);
        dag_csr_destroy(csr);
        set_csr_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }

    csr->v = v;
    csr->e = e;
    csr->num_core_types = c_types;
    csr->cp_min = stats.cp_min;

    size_t v_sz = (size_t)v;
    size_t vp1_sz = v_sz + 1;
    size_t cost_count = v_sz * (size_t)c_types;

    csr->succ_off = (int *)calloc(vp1_sz, sizeof(int));
    csr->pred_off = (int *)calloc(vp1_sz, sizeof(int));
    csr->task_type = (int *)malloc(v_sz * sizeof(int));
    csr->workload = (double *)malloc(v_sz * sizeof(double));
    csr->exec_cost = (double *)malloc(cost_count * sizeof(double));
    if (has_any_deadline) {
        csr->deadline = (double *)malloc(v_sz * sizeof(double));
    }
    if (has_all_ranks) {
        csr->rank_u = (double *)malloc(v_sz * sizeof(double));
    }

    bool alloc_ok =
        (csr->succ_off != NULL && csr->pred_off != NULL && csr->task_type != NULL &&
         csr->workload != NULL && csr->exec_cost != NULL &&
         (!has_any_deadline || csr->deadline != NULL) && (!has_all_ranks || csr->rank_u != NULL));

    if (alloc_ok && e > 0) {
        size_t e_sz = (size_t)e;
        csr->succ = (int *)malloc(e_sz * sizeof(int));
        csr->pred = (int *)malloc(e_sz * sizeof(int));
        csr->edge_data = (double *)malloc(e_sz * sizeof(double));
        csr->pred_edge_id = (int *)malloc(e_sz * sizeof(int));
        alloc_ok = (csr->succ != NULL && csr->pred != NULL && csr->edge_data != NULL &&
                    csr->pred_edge_id != NULL);
    }

    if (!alloc_ok) {
        free(pred_cursor);
        dag_csr_destroy(csr);
        set_csr_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }

    for (int i = 0; i < v; ++i) {
        const TaskNode *node = &dag->nodes[i];
        csr->succ_off[i + 1] = csr->succ_off[i] + node->out_degree;
        csr->pred_off[i + 1] = csr->pred_off[i] + node->in_degree;
        csr->task_type[i] = (int)node->task_class;
        csr->workload[i] = node->workload;
        for (int c = 0; c < c_types; ++c) {
            csr->exec_cost[(size_t)i * (size_t)c_types + (size_t)c] = node->exec_cost[c];
        }
        if (has_any_deadline) {
            csr->deadline[i] = (node->deadline >= 0.0) ? node->deadline : (double)INFINITY;
        }
        if (has_all_ranks) {
            csr->rank_u[i] = node->rank_u;
        }
        pred_cursor[i] = csr->pred_off[i];
    }

    if (csr->succ_off[v] != e || csr->pred_off[v] != e) {
        free(pred_cursor);
        dag_csr_destroy(csr);
        set_csr_status(out_status, DAG_ERR_FORMAT);
        return NULL;
    }

    int edge_idx = 0;
    for (int u = 0; u < v; ++u) {
        for (const AdjEdge *edge = dag->nodes[u].succ_head; edge != NULL; edge = edge->next) {
            int dst = edge->target_id;
            if (edge_idx >= e || dst < 0 || dst >= v) {
                free(pred_cursor);
                dag_csr_destroy(csr);
                set_csr_status(out_status, DAG_ERR_FORMAT);
                return NULL;
            }
            csr->succ[edge_idx] = dst;
            csr->edge_data[edge_idx] = edge->data_size;

            int p_slot = pred_cursor[dst]++;
            if (p_slot >= csr->pred_off[dst + 1]) {
                free(pred_cursor);
                dag_csr_destroy(csr);
                set_csr_status(out_status, DAG_ERR_FORMAT);
                return NULL;
            }
            csr->pred[p_slot] = u;
            csr->pred_edge_id[p_slot] = edge_idx;
            edge_idx++;
        }
    }

    free(pred_cursor);
    set_csr_status(out_status, DAG_OK);
    return csr;
}

DagCsr *dag_export_csr_for_cores(DAG *dag, int n_p, int n_e, double latency, double bandwidth,
                                 double graph_deadline, DAGStatus *out_status)
{
    if (dag == NULL || n_p < 0 || n_e < 0 || n_p > INT_MAX - n_e || n_p + n_e == 0 ||
        !isfinite(graph_deadline) || graph_deadline < 0.0) {
        set_csr_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    const int core_counts[2] = {n_p, n_e};
    DagRankConfig cfg = dag_rank_config_default(bandwidth);
    cfg.comm_latency = latency;
    if (dag->num_core_types == 2) {
        cfg.core_counts = core_counts;
    } else if (dag->num_core_types != n_p + n_e) {
        set_csr_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    DAGStatus st = dag_compute_rank_u_ex(dag, &cfg);
    if (st == DAG_OK && graph_deadline > 0.0) {
        st = dag_assign_deadlines_proportional(dag, graph_deadline);
    }
    if (st != DAG_OK) {
        set_csr_status(out_status, st);
        return NULL;
    }
    return dag_export_csr(dag, true, bandwidth, out_status);
}

DAG *dag_import_csr(const DagCsr *csr, DAGStatus *out_status)
{
    if (csr == NULL || csr->v <= 0 || csr->e < 0 || csr->succ_off == NULL ||
        (csr->e > 0 && (csr->succ == NULL || csr->edge_data == NULL))) {
        set_csr_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }
    if (csr->succ_off[0] != 0 || csr->succ_off[csr->v] != csr->e) {
        set_csr_status(out_status, DAG_ERR_FORMAT);
        return NULL;
    }
    /* Never decreasing from 0 to e also keeps every offset inside succ and edge_data. */
    for (int u = 0; u < csr->v; ++u) {
        if (csr->succ_off[u] > csr->succ_off[u + 1]) {
            set_csr_status(out_status, DAG_ERR_FORMAT);
            return NULL;
        }
    }

    int c_types = (csr->num_core_types > 0) ? csr->num_core_types : 1;
    DAG *dag = dag_create(csr->v, c_types);
    if (dag == NULL) {
        set_csr_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }

    for (int i = 0; i < csr->v; ++i) {
        TaskClass tc = TASK_GENERIC;
        if (csr->task_type != NULL) {
            int raw_tc = csr->task_type[i];
            if (raw_tc < (int)TASK_GENERIC || raw_tc > (int)TASK_MEMORY_BOUND) {
                dag_destroy(dag);
                set_csr_status(out_status, DAG_ERR_INVALID_ARG);
                return NULL;
            }
            tc = (TaskClass)raw_tc;
        }
        double wl = (csr->workload != NULL) ? csr->workload[i] : 0.0;
        double dl = -1.0;
        if (csr->deadline != NULL && isfinite(csr->deadline[i])) {
            dl = csr->deadline[i];
        }
        const double *costs =
            (csr->exec_cost != NULL) ? &csr->exec_cost[(size_t)i * (size_t)c_types] : NULL;

        DAGStatus st = dag_set_task(dag, i, tc, wl, dl, costs);
        if (st != DAG_OK) {
            dag_destroy(dag);
            set_csr_status(out_status, st);
            return NULL;
        }
    }

    for (int u = 0; u < csr->v; ++u) {
        for (int k = csr->succ_off[u]; k < csr->succ_off[u + 1]; ++k) {
            DAGStatus st = dag_add_edge(dag, u, csr->succ[k], csr->edge_data[k]);
            if (st != DAG_OK) {
                dag_destroy(dag);
                set_csr_status(out_status, st);
                return NULL;
            }
        }
    }

    /* After the edges: dag_add_edge() clears ranks. */
    if (csr->rank_u != NULL) {
        for (int i = 0; i < csr->v; ++i) {
            dag->nodes[i].rank_u = csr->rank_u[i];
            /* CSR does not carry the rank weights; assume equal core-type weights. */
            dag->nodes[i].rank_avg_cost = dag_avg_exec_cost(dag, i);
            dag->nodes[i].rank_computed = true;
        }
    }

    DAGStatus st = dag_kahn_sort(dag);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_csr_status(out_status, st);
        return NULL;
    }

    set_csr_status(out_status, DAG_OK);
    return dag;
}
