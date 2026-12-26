#ifndef SCHED_EXPERIMENT_WORKLOAD_H
#define SCHED_EXPERIMENT_WORKLOAD_H

#include "scheduler.h"

/* A worker handles one DAG per process. Each cost column maps to a physical core. */
int workload_load(const char *path, Dag *dag, int *cores);
void workload_free(void);

#endif
