/* sched_heft.h — offline, insertion-based HEFT (module D). */
#ifndef SCHED_HEFT_H
#define SCHED_HEFT_H

#include "sched_static.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef StaticPlan HeftSchedule;

/* Builds a plan from Dag.rank_u (computed by module A) and the noiseless
 * est_time()/comm_time() model. n_cores must match n_p + n_e in Config.
 * Highest rank among tasks whose predecessors have been placed goes first.
 * Ties use the smaller task id or, for equal finish times, smaller core id.
 * Returns SCHED_OK or SCHED_ERR_* and leaves *out empty on failure. Pass a
 * fresh or freed output. Keep the result alive while using its table or times. */
int sched_heft_build(const Dag *dag, int n_cores, HeftSchedule *out);

/* Releases a built plan and zeroes it. NULL and an empty plan are safe. */
void sched_heft_free(HeftSchedule *plan);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_HEFT_H */
