#include "dag_csr.h"
#include "dag_io.h"
#include "workload.h"

#include <stdio.h>

#ifdef SCHED_EXPERIMENT_USE_B
#include "sched_model.h"
#endif

static DagCsr *model;
#ifndef SCHED_EXPERIMENT_USE_B
static int p_cores;
static int type_columns;
static WorkloadParams reference_params;
#endif

int workload_load(const char *path, int n_p, int n_e, WorkloadParams params, Dag *dag, int *cores)
{
    if (path == NULL) {
        (void)fprintf(stderr, "Missing .dag file\n");
        return -1;
    }
    DAGStatus status;
    DAG *input = dag_load_file(path, &status);
    if (input == NULL) {
        (void)fprintf(stderr, "DAG input: %s\n", dag_status_str(status));
        return -1;
    }
    int columns = input->num_core_types;
    int total = n_e < 0 ? columns : n_p + n_e;
    if (total <= 0 || n_p > total || (columns != 2 && columns != total)) {
        (void)fprintf(stderr, "DAG has %d cost columns for the requested core counts\n", columns);
        dag_destroy(input);
        return -1;
    }
    model = dag_export_csr_for_cores(input, n_p, total - n_p, params.latency, params.bandwidth,
                                     params.graph_deadline, &status);
    dag_destroy(input);
    if (model == NULL) {
        (void)fprintf(stderr, "DAG input: %s\n", dag_status_str(status));
        return -1;
    }
#ifdef SCHED_EXPERIMENT_USE_B
    ModelParams config = sched_model_default(n_p);
    config.latency = params.latency;
    config.bandwidth = params.bandwidth;
    if (sched_model_set(&config) != SCHED_OK ||
        sched_model_set_times(model->exec_cost, model->v, columns, total) != SCHED_OK) {
        (void)fprintf(stderr, "Could not configure module B's workload model\n");
        workload_free();
        return -1;
    }
#else
    p_cores = n_p;
    type_columns = columns == 2;
    reference_params = params;
#endif
    dag_csr_bind_sched_dag(model, dag);
    *cores = total;
    return 0;
}

void workload_free(void)
{
    dag_csr_destroy(model);
    model = NULL;
}

#ifndef SCHED_EXPERIMENT_USE_B
/* Standalone reference model for builds without module B. */
double est_time(int task, int core)
{
    int column = type_columns ? core >= p_cores : core;
    return model->exec_cost[(size_t)task * (size_t)model->num_core_types + (size_t)column];
}
double comm_time(int src_core, int dst_core, double bytes)
{
    if (src_core == dst_core || (bytes >= 0.0 && bytes <= 0.0)) {
        return 0.0;
    }
    return reference_params.latency + bytes / reference_params.bandwidth;
}
double energy(int task, int core, double duration)
{
    (void)task;
    (void)core;
    return duration;
}
#endif
