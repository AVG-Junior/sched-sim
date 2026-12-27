#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag_algo.h"

#include <math.h>
#include <stdlib.h>

#define DAG_RANK_RECURSION_SAFE_LIMIT 1024
#define DAG_RANK_KEEP_BITS 40

DagRankConfig dag_rank_config_default(double comm_bandwidth)
{
    DagRankConfig cfg;
    cfg.comm_latency = 0.0;
    cfg.comm_bandwidth = comm_bandwidth;
    cfg.core_counts = NULL;
    cfg.num_physical_cores = 0;
    cfg.include_same_core_zero = false;
    cfg.avg_comm_fn = NULL;
    cfg.comm_ctx = NULL;
    return cfg;
}

DAGStatus dag_kahn_sort(DAG *dag)
{
    if (dag == NULL || dag->nodes == NULL || dag->topo_order == NULL || dag->num_tasks <= 0) {
        return DAG_ERR_INVALID_ARG;
    }

    int n = dag->num_tasks;
    int *in_deg = (int *)malloc((size_t)n * sizeof(int));
    int *queue = (int *)malloc((size_t)n * sizeof(int));
    if (in_deg == NULL || queue == NULL) {
        free(in_deg);
        free(queue);
        dag->is_topo_valid = false;
        return DAG_ERR_ALLOC;
    }

    int head = 0;
    int tail = 0;
    for (int i = 0; i < n; ++i) {
        in_deg[i] = dag->nodes[i].in_degree;
        if (in_deg[i] == 0) {
            queue[tail++] = i;
        }
    }

    int done = 0;
    while (head < tail) {
        int u = queue[head++];
        dag->topo_order[done++] = u;

        for (const AdjEdge *e = dag->nodes[u].succ_head; e != NULL; e = e->next) {
            int v = e->target_id;
            in_deg[v]--;
            if (in_deg[v] == 0) {
                queue[tail++] = v;
            }
        }
    }

    free(in_deg);
    free(queue);

    if (done != n) {
        dag->is_topo_valid = false;
        return DAG_ERR_CYCLE;
    }

    dag->is_topo_valid = true;
    return DAG_OK;
}

static double weighted_exec_cost(const DAG *dag, int task_id, const DagRankConfig *cfg)
{
    if (cfg->core_counts == NULL) {
        return dag_avg_exec_cost(dag, task_id);
    }

    const double *costs = dag->nodes[task_id].exec_cost;
    double weighted_sum = 0.0;
    int total_cores = 0;
    for (int c = 0; c < dag->num_core_types; ++c) {
        int cnt = cfg->core_counts[c];
        if (cnt > 0) {
            weighted_sum += (double)cnt * costs[c];
            total_cores += cnt;
        }
    }
    if (total_cores <= 0) {
        return dag_avg_exec_cost(dag, task_id);
    }
    return weighted_sum / (double)total_cores;
}

static double avg_comm_cost(double data_size, const DagRankConfig *cfg)
{
    /* No data, no message: edges of virtual entry/exit tasks must not cost L. */
    if (!(data_size > 0.0)) {
        return 0.0;
    }
    if (cfg->avg_comm_fn != NULL) {
        return cfg->avg_comm_fn(data_size, cfg->comm_ctx);
    }

    double base = cfg->comm_latency + (data_size / cfg->comm_bandwidth);
    if (cfg->include_same_core_zero && cfg->num_physical_cores > 1) {
        double p = (double)cfg->num_physical_cores;
        return base * ((p - 1.0) / p);
    }
    if (cfg->include_same_core_zero && cfg->num_physical_cores == 1) {
        return 0.0;
    }
    return base;
}

static double rank_u_memo(DAG *dag, int u, const DagRankConfig *cfg)
{
    TaskNode *node = &dag->nodes[u];
    if (node->rank_computed) {
        return node->rank_u;
    }

    double w_bar = weighted_exec_cost(dag, u, cfg);
    double best_succ = 0.0;

    for (const AdjEdge *e = node->succ_head; e != NULL; e = e->next) {
        double comm = avg_comm_cost(e->data_size, cfg);
        double child_rank = rank_u_memo(dag, e->target_id, cfg);
        double cand = comm + child_rank;
        if (cand > best_succ) {
            best_succ = cand;
        }
    }

    node->rank_u = w_bar + best_succ;
    node->rank_avg_cost = w_bar;
    node->rank_computed = true;
    return node->rank_u;
}

/*
 * Drop the last bits of every rank_u, where summation error lives. Without this the
 * HEFT example yields n3 = 79.99999999999999 and n4 = 80.0, which reverses their
 * dispatch order. Must run once after all ranks are known: rounding inside the
 * recursion would add up along a path. The step scales with the largest rank, so the
 * result does not depend on the time unit.
 */
static void round_ranks(DAG *dag)
{
    double max_rank = 0.0;
    for (int i = 0; i < dag->num_tasks; ++i) {
        max_rank = fmax(max_rank, dag->nodes[i].rank_u);
    }
    if (max_rank <= 0.0 || !isfinite(max_rank)) {
        return;
    }
    int exponent = 0;
    (void)frexp(max_rank, &exponent);
    int shift = DAG_RANK_KEEP_BITS - exponent;
    for (int i = 0; i < dag->num_tasks; ++i) {
        dag->nodes[i].rank_u = ldexp(nearbyint(ldexp(dag->nodes[i].rank_u, shift)), -shift);
    }
}

DAGStatus dag_compute_rank_u_ex(DAG *dag, const DagRankConfig *cfg)
{
    if (dag == NULL || dag->nodes == NULL || dag->num_tasks <= 0 || cfg == NULL) {
        return DAG_ERR_INVALID_ARG;
    }
    if (cfg->avg_comm_fn == NULL) {
        if (!isfinite(cfg->comm_latency) || cfg->comm_latency < 0.0 ||
            !isfinite(cfg->comm_bandwidth) || cfg->comm_bandwidth <= 0.0) {
            return DAG_ERR_INVALID_ARG;
        }
    }
    if (cfg->core_counts != NULL) {
        int total = 0;
        for (int c = 0; c < dag->num_core_types; ++c) {
            if (cfg->core_counts[c] < 0) {
                return DAG_ERR_INVALID_ARG;
            }
            total += cfg->core_counts[c];
        }
        if (total <= 0) {
            return DAG_ERR_INVALID_ARG;
        }
    }

    if (!dag->is_topo_valid) {
        DAGStatus st = dag_kahn_sort(dag);
        if (st != DAG_OK) {
            return st;
        }
    }

    int n = dag->num_tasks;
    for (int i = 0; i < n; ++i) {
        dag->nodes[i].rank_computed = false;
        dag->nodes[i].rank_u = 0.0;
    }

    /*
     * Use pure top-down DP + memoization for normal-sized graphs.
     * For very large graphs, evaluate in reverse topological order so every
     * successor is already memoized (O(1) stack depth, immune to stack overflow).
     */
    if (n <= DAG_RANK_RECURSION_SAFE_LIMIT) {
        for (int i = 0; i < n; ++i) {
            (void)rank_u_memo(dag, i, cfg);
        }
    } else {
        for (int k = n - 1; k >= 0; --k) {
            (void)rank_u_memo(dag, dag->topo_order[k], cfg);
        }
    }
    round_ranks(dag);

    return DAG_OK;
}

DAGStatus dag_compute_rank_u(DAG *dag, double comm_bandwidth)
{
    DagRankConfig cfg = dag_rank_config_default(comm_bandwidth);
    return dag_compute_rank_u_ex(dag, &cfg);
}

DAGStatus dag_assign_deadlines_proportional(DAG *dag, double graph_deadline)
{
    if (dag == NULL || dag->nodes == NULL || dag->num_tasks <= 0 || !isfinite(graph_deadline) ||
        graph_deadline <= 0.0) {
        return DAG_ERR_INVALID_ARG;
    }

    bool need_rank = false;
    for (int i = 0; i < dag->num_tasks; ++i) {
        if (!dag->nodes[i].rank_computed) {
            need_rank = true;
            break;
        }
    }
    if (need_rank) {
        DAGStatus st = dag_compute_rank_u(dag, 1.0);
        if (st != DAG_OK) {
            return st;
        }
    }

    double max_rank = 0.0;
    for (int i = 0; i < dag->num_tasks; ++i) {
        if (dag->nodes[i].rank_u > max_rank) {
            max_rank = dag->nodes[i].rank_u;
        }
    }

    for (int i = 0; i < dag->num_tasks; ++i) {
        TaskNode *node = &dag->nodes[i];
        if (max_rank <= 0.0 || node->out_degree == 0) {
            node->deadline = graph_deadline;
        } else {
            double rem_after = node->rank_u - node->rank_avg_cost;
            if (rem_after < 0.0) {
                rem_after = 0.0;
            }
            double ratio = (max_rank - rem_after) / max_rank;
            if (ratio < 0.0) {
                ratio = 0.0;
            }
            if (ratio > 1.0) {
                ratio = 1.0;
            }
            node->deadline = graph_deadline * ratio;
        }
    }

    return DAG_OK;
}

double dag_compute_ccr(const DAG *dag, double comm_bandwidth)
{
    if (dag == NULL || dag->nodes == NULL || !isfinite(comm_bandwidth) || comm_bandwidth <= 0.0) {
        return 0.0;
    }

    double total_work = 0.0;
    double total_comm = 0.0;

    for (int i = 0; i < dag->num_tasks; ++i) {
        total_work += dag_avg_exec_cost(dag, i);
        for (const AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
            total_comm += (e->data_size / comm_bandwidth);
        }
    }

    if (total_work <= 0.0) {
        return 0.0;
    }
    return total_comm / total_work;
}

DAGStatus dag_compute_stats(DAG *dag, double comm_bandwidth, DagStats *out_stats)
{
    if (dag == NULL || out_stats == NULL || !isfinite(comm_bandwidth) || comm_bandwidth <= 0.0) {
        return DAG_ERR_INVALID_ARG;
    }

    if (!dag->is_topo_valid) {
        DAGStatus st = dag_kahn_sort(dag);
        if (st != DAG_OK) {
            return st;
        }
    }

    int n = dag->num_tasks;
    int *depth = (int *)malloc((size_t)n * sizeof(int));
    double *min_w = (double *)malloc((size_t)n * sizeof(double));
    double *cp_end = (double *)malloc((size_t)n * sizeof(double));
    double *core_sums = (double *)calloc((size_t)dag->num_core_types, sizeof(double));
    if (depth == NULL || min_w == NULL || cp_end == NULL || core_sums == NULL) {
        free(depth);
        free(min_w);
        free(cp_end);
        free(core_sums);
        return DAG_ERR_ALLOC;
    }

    int roots = 0;
    int sinks = 0;
    double total_work = 0.0;
    double total_comm = 0.0;

    for (int i = 0; i < n; ++i) {
        const TaskNode *node = &dag->nodes[i];
        depth[i] = 1;
        if (node->in_degree == 0) {
            roots++;
        }
        if (node->out_degree == 0) {
            sinks++;
        }
        total_work += dag_avg_exec_cost(dag, i);

        double best_w = node->exec_cost[0];
        for (int c = 0; c < dag->num_core_types; ++c) {
            core_sums[c] += node->exec_cost[c];
            if (node->exec_cost[c] < best_w) {
                best_w = node->exec_cost[c];
            }
        }
        min_w[i] = best_w;
        cp_end[i] = best_w;

        for (const AdjEdge *e = node->succ_head; e != NULL; e = e->next) {
            total_comm += (e->data_size / comm_bandwidth);
        }
    }

    int max_depth = 1;
    double cp_min = 0.0;
    for (int k = 0; k < n; ++k) {
        int u = dag->topo_order[k];
        if (depth[u] > max_depth) {
            max_depth = depth[u];
        }
        if (cp_end[u] > cp_min) {
            cp_min = cp_end[u];
        }
        for (const AdjEdge *e = dag->nodes[u].succ_head; e != NULL; e = e->next) {
            int v = e->target_id;
            if (depth[u] + 1 > depth[v]) {
                depth[v] = depth[u] + 1;
            }
            double cand = cp_end[u] + min_w[v];
            if (cand > cp_end[v]) {
                cp_end[v] = cand;
            }
        }
    }

    double min_seq = core_sums[0];
    for (int c = 1; c < dag->num_core_types; ++c) {
        if (core_sums[c] < min_seq) {
            min_seq = core_sums[c];
        }
    }

    free(depth);
    free(min_w);
    free(cp_end);
    free(core_sums);

    out_stats->num_tasks = dag->num_tasks;
    out_stats->num_edges = dag->num_edges;
    out_stats->num_roots = roots;
    out_stats->num_sinks = sinks;
    out_stats->max_depth_layers = max_depth;
    out_stats->total_avg_work = total_work;
    out_stats->total_comm = total_comm;
    out_stats->ccr = (total_work > 0.0) ? (total_comm / total_work) : 0.0;
    out_stats->min_seq_time = min_seq;
    out_stats->cp_min = cp_min;

    return DAG_OK;
}
