/*
 * policy_table.c — table-driven execution. Each core runs its tasks in the
 * table's order; a task starts as soon as its core is free and its data is
 * ready (eager), or not before RunOptions.not_before, which the engine handles: such
 * a task is not offered to the policy earlier. A task that is ready before its turn is deferred.
 * Selected automatically when Config.table is set.
 */
#include "sched_policies.h"

static double table_priority(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return 0.0; /* equal: ties go to the smaller task id */
}

static int table_select(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    int core = sim_table_core(s, task);
    if (core < 0 || sim_core_busy(s, core)) {
        return -1;
    }
    if ((uint64_t)sim_table_pos(s, task) != sim_core_dispatched(s, core)) {
        return -1; /* an earlier task of this core's sequence has not run yet */
    }
    return core;
}

const Policy sched_policy_table = {"static-table", table_priority, table_select, NULL, NULL};
