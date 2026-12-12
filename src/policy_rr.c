/* policy_rr.c — Round-Robin policy: FIFO ready order, rotating idle core. */
#include "sched_policies.h"

static double rr_priority(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    /* Earlier ready => larger priority. */
    return -(double)sim_ready_seq(s, task);
}

static int rr_select(const SimState *s, int task, void *ctx)
{
    (void)task;
    (void)ctx;
    int n = sim_n_cores(s);
    if (n <= 0) {
        return -1;
    }
    int start = (int)(sim_n_dispatched(s) % (uint64_t)n);
    for (int k = 0; k < n; k++) {
        int j = (start + k) % n;
        if (!sim_core_busy(s, j)) {
            return j;
        }
    }
    return -1;
}

const Policy sched_policy_rr = {"round-robin", rr_priority, rr_select, NULL, NULL};
