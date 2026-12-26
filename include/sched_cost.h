/*
 * sched_cost.h — weighted-cost policy (module C). The formula itself is module
 * B's and lives in src/cost.c; definitions and rationale: docs/cost_model.md.
 *
 *   cost(i, j) = (EFT - now) / mean time  +  beta  * energy / mean energy
 *              + gamma * move(i, j)       +  delta * max(0, EFT - LFT) / mean time
 */
#ifndef SCHED_COST_H
#define SCHED_COST_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The gamma term, for `task` on `core`. Must be pure and return an already
 * normalised (dimensionless) value; sim_cost_scales() has reference values. */
typedef double (*CostMoveFn)(const SimState *s, int task, int core);

typedef struct {
    double beta, gamma, delta; /* finite, >= 0; the time term has weight 1 */
    int wait;                  /* 1 = may wait for a busy core with a strictly lower cost */
    CostMoveFn move;           /* NULL = cross-core input bytes / mean input bytes per task */
} CostParams;

/* Priority Dag.rank_u (required); core = smallest cost, ties to the smaller id.
 * *p must stay alive and unchanged during the run. priority and on_finish of the
 * returned Policy may be replaced; ctx must stay *p, and a select_core that
 * wraps this one makes the run fail with SCHED_ERR_VALUE. */
Policy sched_policy_weighted(const CostParams *p);

/* Reference values computed once before the run starts, from est_time() without
 * bias, noise or EMA. All NaN unless the run uses sched_policy_weighted. */
typedef struct {
    double time;   /* mean of est_time over all tasks and cores */
    double energy; /* mean of energy(i, j, est_time(i, j)) over the same */
    double bytes;  /* total edge bytes / number of tasks */
} CostScales;
CostScales sim_cost_scales(const SimState *s);

/* The scheduler's current estimate: est_time, times the learned EMA ratio if EMA
 * is on (RunOptions). INFINITY for invalid arguments. */
double sim_est(const SimState *s, int task, int core);

/* Bytes that must move if `task` runs on `core`: sum over the predecessors on
 * other cores. INFINITY for invalid arguments or if one has no core yet. */
double sim_cross_bytes(const SimState *s, int task, int core);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_COST_H */
