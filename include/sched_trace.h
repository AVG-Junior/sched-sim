/*
 * sched_trace.h — full record of one run (module C), for CSV output, analysis
 * and the GUI. Times are in the unit of scheduler.h (double, microseconds);
 * task and core ids are 0-based.
 */
#ifndef SCHED_TRACE_H
#define SCHED_TRACE_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ready <= dispatch <= start <= finish. The core is reserved from dispatch on;
 * dispatch..start is waiting for data, start..finish is computing. */
typedef struct {
    double ready, dispatch, start, finish;
    double data_ready; /* latest arrival over all incoming edges; may precede dispatch */
    double est;        /* est_time(task, core): no noise */
    double energy;     /* dynamic energy of the computing part */
    double lft;        /* Dag.deadline; INFINITY = none */
    int core;
    int miss;       /* finish > lft: 1/0; -1 = no deadline */
    double est_ema; /* the scheduler's estimate at dispatch; = est without EMA */
    double bias;    /* systematic error applied; est * bias = duration without noise */
} TaskTrace;

/* busy (computing) + wait (reserved, waiting for data) + idle = makespan. */
typedef struct {
    double busy, wait, idle;
    double energy; /* dynamic, sum over the core's tasks */
    int is_perf;   /* 1 = P-core, 0 = E-core */
    int n_tasks;
    /* RunOptions.idle_power * (makespan - busy), so waiting for data counts as well;
     * NAN without an idle_power. */
    double energy_idle;
} CoreTrace;

/* One DAG edge. start = finish of src; arrive = start + comm_time, or start if
 * both tasks ran on the same core. start may precede the dispatch of dst. */
typedef struct {
    double bytes, start, arrive;
    int src, dst, src_core, dst_core;
} TransferTrace;

typedef struct {
    TaskTrace *tasks;         /* [v], by task id */
    CoreTrace *cores;         /* [n_cores], by core id */
    TransferTrace *transfers; /* [e], every DAG edge, aligned with Dag.succ */
    double transfer_volume;   /* bytes over cross-core edges */
    int v, n_cores, e;
    int task_miss;      /* tasks with miss = 1; -1 if no task has a deadline */
    int dag_miss;       /* 1 if any exit task misses, else 0; -1 if no exit task has a deadline */
    double energy_idle; /* sum over the cores; NAN without an idle_power */
} RunTrace;

/* Like run(), and fills *trace unless it is NULL. *trace is output only: it is
 * overwritten without being freed, and all zero when the run fails. Release it
 * with run_trace_free(). comm_time() must be pure: it is called again here. */
int run_traced(const Config *cfg, Result *out, FILE *event_log, RunTrace *trace);

/* Frees the arrays and zeroes *trace. NULL and an all-zero trace are fine. */
void run_trace_free(RunTrace *trace);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_TRACE_H */
