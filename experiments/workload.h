#ifndef SCHED_EXPERIMENT_WORKLOAD_H
#define SCHED_EXPERIMENT_WORKLOAD_H

#include "scheduler.h"

/* A worker handles one DAG per process. n_e < 0 infers the E-core count
 * from the input columns. Explicit P/E counts also support two type columns. */
typedef struct {
    double latency, bandwidth, graph_deadline;
} WorkloadParams;

int workload_load(const char *path, int n_p, int n_e, WorkloadParams params, Dag *dag, int *cores);
void workload_free(void);

#endif
