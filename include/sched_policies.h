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

#ifdef __cplusplus
}
#endif

#endif /* SCHED_POLICIES_H */
