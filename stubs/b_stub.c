/*
 * b_stub.c — placeholder for module B's cost/time/energy functions, so the
 * engine links and runs before B delivers. Replace by B's implementation:
 * link B's library instead of `sched_b_stub`.
 */
#include "scheduler.h"

double est_time(int task, int core)
{
    (void)task;
    (void)core;
    return 10.0;
}

double actual_time(int task, int core)
{
    return est_time(task, core);
}

double energy(int task, int core, double dur)
{
    (void)task;
    (void)core;
    return dur;
}

double comm_time(int src_core, int dst_core, double bytes)
{
    (void)src_core;
    (void)dst_core;
    (void)bytes;
    return 0.0;
}

/* Never called: the weighted cost lives in src/cost.c (docs/cost_model.md).
 * Kept only because scheduler.h still declares it. */
double cost(const SimState *s, int task, int core)
{
    return sim_eft(s, task, core);
}

/* Never called: the engine keeps the EMA itself. */
void ema_update(int task, int core, double actual)
{
    (void)task;
    (void)core;
    (void)actual;
}
