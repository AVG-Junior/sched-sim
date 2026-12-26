#include "dag_csr.h"
#include "dag_io.h"
#include "workload.h"

#include <stdio.h>

static DagCsr *model;

int workload_load(const char *path, Dag *dag, int *cores)
{
    if (path == NULL) {
        (void)fprintf(stderr, "Missing .dag file\n");
        return -1;
    }
    DAGStatus status;
    DAG *input = dag_load_file(path, &status);
    if (input != NULL) {
        model = dag_export_csr(input, true, 1.0, &status);
        dag_destroy(input);
    }
    if (model == NULL) {
        (void)fprintf(stderr, "DAG input: %s\n", dag_status_str(status));
        return -1;
    }
    dag_csr_bind_sched_dag(model, dag);
    *cores = model->num_core_types;
    return 0;
}

void workload_free(void)
{
    dag_csr_destroy(model);
    model = NULL;
}

/* Reference model matching the paper workload. File costs are microseconds,
 * off-core bandwidth is one byte/us and dynamic power is one unit per core. */
double est_time(int task, int core)
{
    return model->exec_cost[(size_t)task * (size_t)model->num_core_types + (size_t)core];
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : bytes;
}
double energy(int task, int core, double duration)
{
    (void)task;
    (void)core;
    return duration;
}
