#ifndef DAG_CSR_H
#define DAG_CSR_H

#include "dag.h"
#include "scheduler.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Compressed Sparse Row (CSR) representation aligned with sched-sim's Dag
 * interface for downstream consumers (teammate D static baselines, teammate C
 * simulation engine, and teammate B workload/cost lookup).
 */
typedef struct DagCsr {
    int v;              /**< Number of tasks (matches sched-sim Dag.v). */
    int e;              /**< Number of directed edges (matches sched-sim Dag.e). */
    int num_core_types; /**< Number of heterogeneous core types. */

    int *succ_off;     /**< [v + 1] CSR successor offsets. */
    int *succ;         /**< [e] CSR successor task IDs. */
    int *pred_off;     /**< [v + 1] CSR predecessor offsets. */
    int *pred;         /**< [e] CSR predecessor task IDs. */
    double *edge_data; /**< [e] Edge data volumes aligned with succ. */
    int *pred_edge_id; /**< [e] Maps pred slot k back to succ/edge_data index. */

    int *task_type;   /**< [v] TaskClass enum values per task. */
    double *workload; /**< [v] Baseline task workload. */
    /**
     * [v * num_core_types] Times in microseconds, exec_cost[task * num_core_types + type].
     * Columns are core types, not physical cores: 0 = P, 1 = E. The HEFT paper example has
     * three columns, one for each of its three cores.
     */
    double *exec_cost;
    double *deadline; /**< [v] Per-task deadlines (NULL if none assigned). */
    double *rank_u;   /**< [v] Precomputed upward rank (NULL if uncomputed). */

    double cp_min; /**< Minimum-core critical path length (for SLR / bounds). */
} DagCsr;

/**
 * Export a validated DAG into contiguous CSR layout in O(V + E).
 * If any task lacks a computed rank_u and populate_rank_u is true, computes
 * rank_u and cp_min using comm_bandwidth before exporting.
 * If all tasks have negative deadlines (< 0), sets out->deadline = NULL to match
 * sched-sim engine semantics (partial unset tasks map to INFINITY).
 */
DagCsr *dag_export_csr(DAG *dag, bool populate_rank_u, double comm_bandwidth,
                       DAGStatus *out_status);

/**
 * Export for a run on n_p P-cores and n_e E-cores. Use this for experiments:
 * dag_export_csr() alone averages the columns equally, which is wrong for 2P + 4E.
 *
 * Always recomputes rank_u. With two columns {P, E}, costs are weighted by n_p and n_e.
 * With any other number of columns, each is one physical core, so there must be exactly
 * n_p + n_e of them (HEFT paper example: 3). latency and bandwidth must be the values
 * the simulation uses in comm_time().
 *
 * graph_deadline > 0 also assigns proportional task deadlines from the new ranks;
 * 0 keeps the deadlines already in the DAG. Ranks and deadlines are written to dag too.
 * Export again when the core counts change. DAG_ERR_INVALID_ARG on a mismatch.
 */
DagCsr *dag_export_csr_for_cores(DAG *dag, int n_p, int n_e, double latency, double bandwidth,
                                 double graph_deadline, DAGStatus *out_status);

/**
 * Reconstruct a linked-list DAG container from a DagCsr view (useful for
 * round-trip inspection or applying DAG algorithms on an external CSR Dag).
 * DAG_ERR_FORMAT if succ_off does not rise from 0 to e without decreasing.
 */
DAG *dag_import_csr(const DagCsr *csr, DAGStatus *out_status);

/**
 * Free all arrays owned by a DagCsr instance.
 */
void dag_csr_destroy(DagCsr *csr);

/**
 * Zero-copy macro form working regardless of #include order.
 */
#define DAG_CSR_BIND_SCHED_DAG(csr_ptr, out_dag_ptr)                                               \
    do {                                                                                           \
        const DagCsr *csr_view_ = (csr_ptr);                                                       \
        (out_dag_ptr)->v = csr_view_->v;                                                           \
        (out_dag_ptr)->e = csr_view_->e;                                                           \
        (out_dag_ptr)->succ_off = csr_view_->succ_off;                                             \
        (out_dag_ptr)->succ = csr_view_->succ;                                                     \
        (out_dag_ptr)->pred_off = csr_view_->pred_off;                                             \
        (out_dag_ptr)->pred = csr_view_->pred;                                                     \
        (out_dag_ptr)->edge_data = csr_view_->edge_data;                                           \
        (out_dag_ptr)->task_type = csr_view_->task_type;                                           \
        (out_dag_ptr)->deadline = csr_view_->deadline;                                             \
        (out_dag_ptr)->rank_u = csr_view_->rank_u;                                                 \
    } while (0)

#ifdef SCHEDULER_H
/**
 * Zero-copy binding from DagCsr into sched-sim's public Dag struct.
 */
static inline void dag_csr_bind_sched_dag(const DagCsr *csr, Dag *out_dag)
{
    if (csr == NULL || out_dag == NULL) {
        return;
    }
    out_dag->v = csr->v;
    out_dag->e = csr->e;
    out_dag->succ_off = csr->succ_off;
    out_dag->succ = csr->succ;
    out_dag->pred_off = csr->pred_off;
    out_dag->pred = csr->pred;
    out_dag->edge_data = csr->edge_data;
    out_dag->task_type = csr->task_type;
    out_dag->deadline = csr->deadline;
    out_dag->rank_u = csr->rank_u;
}
#endif /* SCHEDULER_H */

#ifdef __cplusplus
}
#endif

#endif /* DAG_CSR_H */
