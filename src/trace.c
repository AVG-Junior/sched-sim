/* trace.c — see trace.h. */
#include "trace.h"

#include <stdlib.h>
#include <string.h>

void run_trace_free(RunTrace *trace)
{
    if (trace == NULL) {
        return;
    }
    free(trace->tasks);
    free(trace->cores);
    free(trace->transfers);
    memset(trace, 0, sizeof *trace);
}

int run_trace_alloc(RunTrace *trace, int v, int n_cores, int e)
{
    memset(trace, 0, sizeof *trace);
    trace->tasks = calloc((size_t)v, sizeof *trace->tasks);
    trace->cores = calloc((size_t)n_cores, sizeof *trace->cores);
    /* e == 0 is a valid DAG; never ask for zero bytes. */
    trace->transfers = calloc(e > 0 ? (size_t)e : 1, sizeof *trace->transfers);
    if (trace->tasks == NULL || trace->cores == NULL || trace->transfers == NULL) {
        run_trace_free(trace);
        return SCHED_ERR_NOMEM;
    }
    trace->v = v;
    trace->n_cores = n_cores;
    trace->e = e;
    return SCHED_OK;
}
