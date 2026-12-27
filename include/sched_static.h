/* sched_static.h — offline scheduling plans (module D). */
#ifndef SCHED_STATIC_H
#define SCHED_STATIC_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* D1 handoff for HEFT, PEFT and CPOP: a successful build supplies table,
 * planned_start and planned_finish from the same plan. The two time arrays
 * contain finite, nonnegative double values in microseconds. Task t's times
 * are at index t, even when it appears at a different position in table.seq.
 * Treat the arrays as read-only and keep the plan alive through the run and
 * trace export. The current Config.table carries the core order, and CSV
 * export takes the time arrays separately. */
typedef struct {
    StaticSchedule table;   /* Pass its address to Config.table with Config.policy = NULL. */
    double *planned_start;  /* [table.v], indexed by task id, in microseconds */
    double *planned_finish; /* [table.v], indexed by task id, in microseconds */
    double makespan;        /* Largest planned finish, in microseconds */
    double offline_plan_us; /* Monotonic wall time of this build, excluding previously supplied
                               rank_u. */
} StaticPlan;

/* Builds an insertion-based PEFT plan using the mean Optimistic Cost Table row
 * as priority and the earliest finish plus OCT as the core selection cost.
 * The OCT uses the mean communication cost across distinct core pairs.
 * n_cores must match n_p + n_e in Config. Ties use the smaller task or core id.
 * Returns SCHED_OK or SCHED_ERR_* and leaves *out empty on failure. Pass a
 * fresh or freed output. Keep the plan alive while using its table or times. */
int sched_peft_build(const Dag *dag, int n_cores, StaticPlan *out);

/* CPOP: prioritize by upward + downward rank and map one critical path to
 * the core with the lowest cumulative execution cost. Same ownership as PEFT. */
int sched_cpop_build(const Dag *dag, int n_cores, StaticPlan *out);

/* PETS: order by DAG level, then descending ACC + DTC + predecessor rank.
 * Within equal ranks, prefer lower ACC then smaller task id. Use insertion EFT
 * for placement, with the usual smaller-core-id tie break. */
int sched_pets_build(const Dag *dag, int n_cores, StaticPlan *out);

/* Releases a built plan and zeroes it. NULL and an empty plan are safe. */
void sched_static_free(StaticPlan *plan);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_STATIC_H */
