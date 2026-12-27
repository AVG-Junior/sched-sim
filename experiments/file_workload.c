#include "dag_algo.h"
#include "dag_csr.h"
#include "dag_io.h"
#include "workload.h"

#include <stdio.h>

static DagCsr *model;
static int p_cores;
static int type_columns;

int workload_load(const char *path, int n_p, int n_e, Dag *dag, int *cores)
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
    int use_types = n_e >= 0 && columns == 2;
    if (total <= 0 || n_p > total || (!use_types && columns != total)) {
        (void)fprintf(stderr, "DAG has %d cost columns for the requested core counts\n", columns);
        dag_destroy(input);
        return -1;
    }
    if (use_types) {
        const int counts[] = {n_p, n_e};
        DagRankConfig cfg = dag_rank_config_default(1.0);
        cfg.core_counts = counts;
        cfg.num_physical_cores = total;
        status = dag_compute_rank_u_ex(input, &cfg);
        if (status != DAG_OK) {
            (void)fprintf(stderr, "DAG rank_u: %s\n", dag_status_str(status));
            dag_destroy(input);
            return -1;
        }
    }
    model = dag_export_csr(input, true, 1.0, &status);
    dag_destroy(input);
    if (model == NULL) {
        (void)fprintf(stderr, "DAG input: %s\n", dag_status_str(status));
        return -1;
    }
    dag_csr_bind_sched_dag(model, dag);
    p_cores = n_p;
    type_columns = use_types;
    *cores = total;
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
    int column = type_columns ? core >= p_cores : core;
    return model->exec_cost[(size_t)task * (size_t)model->num_core_types + (size_t)column];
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
