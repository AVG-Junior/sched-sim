/* policy_eft.c — dynamic EFT: rank_u priority, earliest-finish idle core. */
#include "sched_policies.h"

#include <math.h>

static double eft_priority(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    const Dag *d = sim_dag(s);
    if (d == NULL || d->rank_u == NULL) {
        return (double)NAN; /* engine reports SCHED_ERR_VALUE */
    }
    return d->rank_u[task];
}

/* argmin over idle cores of EFT(task, core); ties go to the smaller core id. */
static int eft_select(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    int best = -1;
    double best_eft = 0.0;
    for (int j = 0; j < sim_n_cores(s); j++) {
        if (sim_core_busy(s, j)) {
            continue;
        }
        double eft = sim_eft(s, task, j);
        if (best < 0 || eft < best_eft) {
            best = j;
            best_eft = eft;
        }
    }
    return best;
}

const Policy sched_policy_eft = {"dynamic-eft", eft_priority, eft_select, NULL, NULL};
