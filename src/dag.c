#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void free_adj_list(AdjEdge *head)
{
    while (head != NULL) {
        AdjEdge *next = head->next;
        free(head);
        head = next;
    }
}

DAG *dag_create(int num_tasks, int num_core_types)
{
    if (num_tasks <= 0 || num_core_types <= 0) {
        return NULL;
    }

    DAG *dag = (DAG *)calloc(1, sizeof(DAG));
    if (dag == NULL) {
        return NULL;
    }

    dag->num_tasks = num_tasks;
    dag->num_core_types = num_core_types;
    dag->num_edges = 0;
    dag->seed = 0;
    dag->is_topo_valid = false;
    dag->desc[0] = '\0';

    dag->nodes = (TaskNode *)calloc((size_t)num_tasks, sizeof(TaskNode));
    dag->topo_order = (int *)malloc((size_t)num_tasks * sizeof(int));
    if (dag->nodes == NULL || dag->topo_order == NULL) {
        dag_destroy(dag);
        return NULL;
    }

    for (int i = 0; i < num_tasks; ++i) {
        dag->nodes[i].id = i;
        dag->nodes[i].task_class = TASK_GENERIC;
        dag->nodes[i].workload = 0.0;
        dag->nodes[i].deadline = -1.0;
        dag->nodes[i].exec_cost = (double *)calloc((size_t)num_core_types, sizeof(double));
        if (dag->nodes[i].exec_cost == NULL) {
            dag_destroy(dag);
            return NULL;
        }
        dag->topo_order[i] = i;
    }

    return dag;
}

void dag_destroy(DAG *dag)
{
    if (dag == NULL) {
        return;
    }

    if (dag->nodes != NULL) {
        for (int i = 0; i < dag->num_tasks; ++i) {
            free_adj_list(dag->nodes[i].succ_head);
            free_adj_list(dag->nodes[i].pred_head);
            free(dag->nodes[i].exec_cost);
        }
        free(dag->nodes);
    }

    free(dag->topo_order);
    free(dag);
}

void dag_set_desc(DAG *dag, const char *desc)
{
    if (dag == NULL) {
        return;
    }
    if (desc == NULL) {
        dag->desc[0] = '\0';
        return;
    }
    (void)snprintf(dag->desc, sizeof(dag->desc), "%s", desc);
}

/*
 * A rank depends on every descendant, so changing one task or edge can outdate the rank of
 * any ancestor. Ranks are therefore valid for all tasks or for none, and one task's flag
 * tells whether there is anything to clear (building a graph stays O(1) per edge).
 */
static void invalidate_ranks(DAG *dag, int changed_id)
{
    if (!dag->nodes[changed_id].rank_computed) {
        return;
    }
    for (int i = 0; i < dag->num_tasks; ++i) {
        dag->nodes[i].rank_computed = false;
        dag->nodes[i].rank_u = 0.0;
        dag->nodes[i].rank_avg_cost = 0.0;
    }
}

DAGStatus dag_set_task(DAG *dag, int id, TaskClass task_class, double workload, double deadline,
                       const double *exec_costs)
{
    if (dag == NULL || dag->nodes == NULL) {
        return DAG_ERR_INVALID_ARG;
    }
    if (id < 0 || id >= dag->num_tasks) {
        return DAG_ERR_OUT_OF_RANGE;
    }
    int tc = (int)task_class;
    if (tc < (int)TASK_GENERIC || tc > (int)TASK_MEMORY_BOUND) {
        return DAG_ERR_INVALID_ARG;
    }
    if (!isfinite(workload) || workload < 0.0 || !isfinite(deadline)) {
        return DAG_ERR_INVALID_ARG;
    }

    if (exec_costs != NULL) {
        for (int c = 0; c < dag->num_core_types; ++c) {
            if (!isfinite(exec_costs[c]) || exec_costs[c] < 0.0) {
                return DAG_ERR_INVALID_ARG;
            }
        }
    }

    TaskNode *node = &dag->nodes[id];
    node->task_class = task_class;
    node->workload = workload;
    node->deadline = deadline;
    invalidate_ranks(dag, id);

    if (exec_costs != NULL) {
        for (int c = 0; c < dag->num_core_types; ++c) {
            node->exec_cost[c] = exec_costs[c];
        }
    }

    return DAG_OK;
}

bool dag_has_edge(const DAG *dag, int src_id, int dst_id)
{
    if (dag == NULL || dag->nodes == NULL) {
        return false;
    }
    if (src_id < 0 || src_id >= dag->num_tasks || dst_id < 0 || dst_id >= dag->num_tasks) {
        return false;
    }

    /* Walk the shorter adjacency list for faster lookup on skewed degrees. */
    const TaskNode *src = &dag->nodes[src_id];
    const TaskNode *dst = &dag->nodes[dst_id];
    if (src->out_degree <= dst->in_degree) {
        for (const AdjEdge *e = src->succ_head; e != NULL; e = e->next) {
            if (e->target_id == dst_id) {
                return true;
            }
        }
    } else {
        for (const AdjEdge *e = dst->pred_head; e != NULL; e = e->next) {
            if (e->target_id == src_id) {
                return true;
            }
        }
    }
    return false;
}

static void append_adj_edge(AdjEdge **head, AdjEdge **tail, AdjEdge *edge)
{
    edge->next = NULL;
    if (*tail == NULL) {
        *head = edge;
        *tail = edge;
    } else {
        (*tail)->next = edge;
        *tail = edge;
    }
}

DAGStatus dag_add_edge(DAG *dag, int src_id, int dst_id, double data_size)
{
    if (dag == NULL || dag->nodes == NULL) {
        return DAG_ERR_INVALID_ARG;
    }
    if (src_id < 0 || src_id >= dag->num_tasks || dst_id < 0 || dst_id >= dag->num_tasks) {
        return DAG_ERR_OUT_OF_RANGE;
    }
    if (src_id == dst_id) {
        return DAG_ERR_SELF_LOOP;
    }
    if (!isfinite(data_size) || data_size < 0.0) {
        return DAG_ERR_INVALID_ARG;
    }
    if (dag_has_edge(dag, src_id, dst_id)) {
        return DAG_ERR_DUPLICATE_EDGE;
    }

    AdjEdge *succ_edge = (AdjEdge *)malloc(sizeof(AdjEdge));
    AdjEdge *pred_edge = (AdjEdge *)malloc(sizeof(AdjEdge));
    if (succ_edge == NULL || pred_edge == NULL) {
        free(succ_edge);
        free(pred_edge);
        return DAG_ERR_ALLOC;
    }

    succ_edge->target_id = dst_id;
    succ_edge->data_size = data_size;

    pred_edge->target_id = src_id;
    pred_edge->data_size = data_size;

    TaskNode *src = &dag->nodes[src_id];
    TaskNode *dst = &dag->nodes[dst_id];

    append_adj_edge(&src->succ_head, &src->succ_tail, succ_edge);
    src->out_degree++;

    append_adj_edge(&dst->pred_head, &dst->pred_tail, pred_edge);
    dst->in_degree++;

    dag->num_edges++;
    dag->is_topo_valid = false;
    invalidate_ranks(dag, src_id);
    return DAG_OK;
}

double dag_avg_exec_cost(const DAG *dag, int task_id)
{
    if (dag == NULL || dag->nodes == NULL || task_id < 0 || task_id >= dag->num_tasks) {
        return 0.0;
    }
    if (dag->num_core_types <= 0) {
        return 0.0;
    }
    double sum = 0.0;
    const double *costs = dag->nodes[task_id].exec_cost;
    for (int c = 0; c < dag->num_core_types; ++c) {
        sum += costs[c];
    }
    return sum / (double)dag->num_core_types;
}

const char *dag_status_str(DAGStatus status)
{
    switch (status) {
    case DAG_OK:
        return "OK";
    case DAG_ERR_INVALID_ARG:
        return "Invalid argument";
    case DAG_ERR_ALLOC:
        return "Memory allocation failed";
    case DAG_ERR_OUT_OF_RANGE:
        return "Index out of range";
    case DAG_ERR_SELF_LOOP:
        return "Self-loop edge not allowed";
    case DAG_ERR_DUPLICATE_EDGE:
        return "Duplicate edge not allowed";
    case DAG_ERR_CYCLE:
        return "Cycle detected in graph";
    case DAG_ERR_IO:
        return "File I/O error";
    case DAG_ERR_FORMAT:
        return "Invalid .dag file format";
    default:
        return "Unknown status";
    }
}

const char *dag_task_class_str(TaskClass task_class)
{
    switch (task_class) {
    case TASK_GENERIC:
        return "GENERIC";
    case TASK_COMPUTE_BOUND:
        return "COMPUTE_BOUND";
    case TASK_MEMORY_BOUND:
        return "MEMORY_BOUND";
    default:
        return "UNKNOWN";
    }
}
