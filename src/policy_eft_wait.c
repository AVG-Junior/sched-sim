/*
 * policy_eft_wait.c — dynamic EFT that may wait for a faster busy core (G6).
 * Priority: rank_u (descending). Core: the global EFT minimum over all cores;
 * if that minimum is only reached on a busy core (strictly smaller than every
 * idle core's EFT), defer (-1). Deferral only happens while some core is busy,
 * so a later FINISH event always re-runs the decision.
 */
#include "sched_policies.h"

#include <math.h>

static double eftw_priority(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    const Dag *d = sim_dag(s);
    if (d == NULL || d->rank_u == NULL) {
        return (double)NAN; /* engine reports SCHED_ERR_VALUE */
    }
    return d->rank_u[task];
}

static int eftw_select(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    int best_idle = -1;
    double idle_eft = 0.0;
    int have_busy = 0;
    double busy_eft = 0.0;
    for (int j = 0; j < sim_n_cores(s); j++) {
        double eft = sim_eft(s, task, j);
        if (sim_core_busy(s, j)) {
            if (!have_busy || eft < busy_eft) {
                have_busy = 1;
                busy_eft = eft;
            }
        } else if (best_idle < 0 || eft < idle_eft) {
            best_idle = j;
            idle_eft = eft;
        }
    }
    if (best_idle >= 0 && have_busy && busy_eft < idle_eft) {
        return -1; /* a busy core finishes this task earlier: wait for it */
    }
    return best_idle;
}

const Policy sched_policy_eft_wait = {"dynamic-eft-wait", eftw_priority, eftw_select, NULL, NULL};
