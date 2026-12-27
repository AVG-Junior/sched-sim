#ifndef DAG_ALGO_H
#define DAG_ALGO_H

#include "dag.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Summary statistics describing a DAG's structure and workload profile.
 */
typedef struct DagStats {
    int num_tasks;
    int num_edges;
    int num_roots;        /**< Number of tasks with in_degree == 0. */
    int num_sinks;        /**< Number of tasks with out_degree == 0. */
    int max_depth_layers; /**< Longest path length in number of vertices (>= 1). */
    double total_avg_work;
    double total_comm;
    double ccr;
    double min_seq_time; /**< Fastest single-core sequential time across core types. */
    double cp_min;       /**< Critical-path min execution sum (ignoring comm delay). */
} DagStats;

/**
 * Callback returning average communication delay for data_size bytes under an
 * external communication model (e.g. module B's comm_time).
 */
typedef double (*DagAvgCommFn)(double data_size, void *ctx);

/**
 * Configuration for rank_u calculation supporting B6 latency + bandwidth,
 * physical core counts (e.g., 2P + 4E), and optional same-core zero weighting.
 */
typedef struct DagRankConfig {
    double comm_latency;         /**< Startup communication latency L (>= 0.0). */
    double comm_bandwidth;       /**< Communication bandwidth (> 0.0). */
    const int *core_counts;      /**< Optional [num_core_types] physical core counts (or NULL). */
    int num_physical_cores;      /**< Total physical cores P (used if include_same_core_zero). */
    bool include_same_core_zero; /**< If true, scales cross-core comm by (P - 1) / P. */
    DagAvgCommFn avg_comm_fn;    /**< Optional external comm model callback (or NULL). */
    void *comm_ctx;              /**< User context forwarded to avg_comm_fn. */
} DagRankConfig;

/**
 * Return default DagRankConfig (L = 0, bw = comm_bandwidth, equal core-type mean,
 * cross-core communication only).
 */
DagRankConfig dag_rank_config_default(double comm_bandwidth);

/**
 * Perform Kahn's topological sort in O(V + E).
 * Populates dag->topo_order and sets dag->is_topo_valid = true on success.
 * Returns DAG_ERR_CYCLE if the graph contains a directed cycle.
 */
DAGStatus dag_kahn_sort(DAG *dag);

/**
 * Compute upward rank (rank_u) with L = 0 and equal core-type arithmetic mean:
 *   rank_u(i) = avg_w(i) + max_{j in succ(i)} (data_size(i,j) / comm_bandwidth + rank_u(j))
 * Automatically runs dag_kahn_sort() if topological order is not currently valid.
 */
DAGStatus dag_compute_rank_u(DAG *dag, double comm_bandwidth);

/**
 * Compute upward rank (rank_u) with full B6 / physical-core weighting options.
 * An edge of 0 bytes costs nothing, not even the latency, as in module B's comm_time().
 * Results are rounded to about 12 significant digits of the largest rank, so ranks that
 * are equal on paper (HEFT example: n3 = n4 = 80) also compare equal as doubles.
 */
DAGStatus dag_compute_rank_u_ex(DAG *dag, const DagRankConfig *cfg);

/**
 * Assign positive monotonic per-task deadlines scaled from a graph-level deadline
 * D (> 0) using rank_u proportions:
 *   deadline(i) = D * (max_rank - (rank_u(i) - avg_w(i))) / max_rank
 * avg_w is the same mean that rank_u was computed with (core_counts included).
 * Requires valid rank_u (computes with default config bw=1.0 if missing).
 */
DAGStatus dag_assign_deadlines_proportional(DAG *dag, double graph_deadline);

/**
 * Compute the effective Communication-to-Computation Ratio (CCR) for the given bandwidth.
 */
double dag_compute_ccr(const DAG *dag, double comm_bandwidth);

/**
 * Compute structural and workload summary metrics for the DAG.
 * Automatically validates topological order via dag_kahn_sort() if needed.
 */
DAGStatus dag_compute_stats(DAG *dag, double comm_bandwidth, DagStats *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* DAG_ALGO_H */
