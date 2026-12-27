/* trace.h — RunTrace allocation (internal to C); filled in by engine.c. */
#ifndef SCHED_TRACE_INTERNAL_H
#define SCHED_TRACE_INTERNAL_H

#include "sched_trace.h"

/* Allocates zeroed arrays for v > 0 tasks, n_cores > 0 cores and e >= 0 edges.
 * Returns SCHED_OK, or SCHED_ERR_NOMEM with *trace all zero. */
int run_trace_alloc(RunTrace *trace, int v, int n_cores, int e);

#endif /* SCHED_TRACE_INTERNAL_H */
