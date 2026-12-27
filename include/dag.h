#ifndef DAG_H
#define DAG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DAG_DESC_MAX_LEN 128

/**
 * Status codes returned by DAG module APIs.
 */
typedef enum DAGStatus {
    DAG_OK = 0,
    DAG_ERR_INVALID_ARG = -1,
    DAG_ERR_ALLOC = -2,
    DAG_ERR_OUT_OF_RANGE = -3,
    DAG_ERR_SELF_LOOP = -4,
    DAG_ERR_DUPLICATE_EDGE = -5,
    DAG_ERR_CYCLE = -6,
    DAG_ERR_IO = -7,
    DAG_ERR_FORMAT = -8
} DAGStatus;

/**
 * Task workload classification for heterogeneous P-core / E-core modeling
 * (aligns with PIE-style task-dependent speed ratios).
 */
typedef enum TaskClass {
    TASK_GENERIC = 0,
    TASK_COMPUTE_BOUND = 1,
    TASK_MEMORY_BOUND = 2
} TaskClass;

/**
 * Singly-linked adjacency list node used for both succ and pred lists.
 */
typedef struct AdjEdge {
    int target_id;
    double data_size;
    struct AdjEdge *next;
} AdjEdge;

/**
 * Task vertex storing scheduling attributes and bidirectional adjacency lists.
 */
typedef struct TaskNode {
    int id;
    TaskClass task_class;
    double workload;
    double deadline;   /**< Negative value (< 0.0) indicates no explicit deadline. */
    double *exec_cost; /**< Array of length num_core_types. */

    int in_degree;
    int out_degree;
    AdjEdge *succ_head;
    AdjEdge *succ_tail;
    AdjEdge *pred_head;
    AdjEdge *pred_tail;

    double rank_u;
    double rank_avg_cost; /**< Mean execution cost used for rank_u (set with rank_u). */
    bool rank_computed;
} TaskNode;

/**
 * Directed Acyclic Graph container shared across test generation, static
 * baselines (HEFT/PEFT), and the discrete-event simulator.
 */
typedef struct DAG {
    int num_tasks;
    int num_edges;
    int num_core_types;
    uint64_t seed;
    char desc[DAG_DESC_MAX_LEN];

    TaskNode *nodes;
    /** Valid topological order of length num_tasks when is_topo_valid is true. */
    int *topo_order;
    bool is_topo_valid;
} DAG;

/**
 * Allocate and initialize a DAG with num_tasks nodes and num_core_types core slots.
 * Returns NULL on invalid dimensions or allocation failure.
 */
DAG *dag_create(int num_tasks, int num_core_types);

/**
 * Free all memory owned by the DAG (nodes, edge lists, exec_cost arrays, topo_order).
 */
void dag_destroy(DAG *dag);

/**
 * Set a short human-readable description string for the DAG (truncated safely if needed).
 */
void dag_set_desc(DAG *dag, const char *desc);

/**
 * Configure attributes and execution costs per core type for task id.
 * If exec_costs is NULL, existing exec_cost entries are left untouched (zero-initialized).
 */
DAGStatus dag_set_task(DAG *dag, int id, TaskClass task_class, double workload, double deadline,
                       const double *exec_costs);

/**
 * Add a directed dependency edge src_id -> dst_id with data transfer volume data_size.
 * Updates both succ list of src_id and pred list of dst_id atomically.
 */
DAGStatus dag_add_edge(DAG *dag, int src_id, int dst_id, double data_size);

/**
 * Return true if directed edge src_id -> dst_id exists.
 */
bool dag_has_edge(const DAG *dag, int src_id, int dst_id);

/**
 * Return the arithmetic mean execution cost of task_id across all num_core_types.
 */
double dag_avg_exec_cost(const DAG *dag, int task_id);

/**
 * Convert a DAGStatus code to a static human-readable string.
 */
const char *dag_status_str(DAGStatus status);

/**
 * Convert a TaskClass enum to a static human-readable string.
 */
const char *dag_task_class_str(TaskClass task_class);

#ifdef __cplusplus
}
#endif

#endif /* DAG_H */
