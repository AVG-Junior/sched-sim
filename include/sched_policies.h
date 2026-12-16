/*
 * sched_policies.h — built-in policies (module C). Each is a stateless
 * `Policy`: per-run state is derived from SimState, so a policy object can be
 * reused across runs without changing results.
 */
#ifndef SCHED_POLICIES_H
#define SCHED_POLICIES_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* FIFO by readiness; each task goes to the next idle core, rotating. */
extern const Policy sched_policy_rr;

/* Dynamic EFT: tasks by Dag.rank_u (descending), each to the idle core with
 * the smallest EFT (ties: smaller id). Requires Dag.rank_u (else
 * SCHED_ERR_VALUE). Only idle cores are considered. */
extern const Policy sched_policy_eft;

/* Dynamic EFT that may wait for a faster core (G6, P7): same priority as
 * sched_policy_eft, but if some busy core's EFT is strictly smaller than the
 * best idle core's EFT, the task is deferred until a core frees up. Ties go to
 * the idle core with the smaller id. Requires Dag.rank_u. */
extern const Policy sched_policy_eft_wait;

/* Table-driven execution (see StaticSchedule). Used automatically when
 * Config.table is set; do not combine with a different policy. */
extern const Policy sched_policy_table;

#ifdef __cplusplus
}
#endif

#endif /* SCHED_POLICIES_H */
