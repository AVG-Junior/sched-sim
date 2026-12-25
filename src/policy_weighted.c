/*
 * policy_weighted.c — rank_u priority, core with the smallest weighted cost.
 * With CostParams.wait a task is deferred if a busy core is strictly cheaper
 * than every idle one. That needs a busy core, so a FINISH event always follows
 * and re-runs the decision.
 */
#include "cost.h"

#include <math.h>

enum { SELECT_ERROR = -2 }; /* the engine turns it into SCHED_ERR_VALUE */

static double weighted_priority(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    const Dag *d = sim_dag(s);
    if (d == NULL || d->rank_u == NULL) {
        return (double)NAN; /* engine reports SCHED_ERR_VALUE */
    }
    return d->rank_u[task];
}

static double move_term(const SimState *s, const CostParams *p, double mean_bytes, int task,
                        int core)
{
    if (!(p->gamma > 0.0)) {
        return 0.0;
    }
    if (p->move != NULL) {
        return p->move(s, task, core);
    }
    return mean_bytes > 0.0 ? sim_cross_bytes(s, task, core) / mean_bytes : 0.0;
}

static int weighted_select(const SimState *s, int task, void *ctx)
{
    const CostParams *p = ctx;
    const CostScales ref = sim_cost_scales(s);
    if (isnan(ref.time)) {
        return SELECT_ERROR; /* wrapped: the engine did not recognise the policy */
    }
    const double *deadline = sim_dag(s)->deadline;
    int best_idle = -1;
    double idle_cost = 0.0;
    int have_busy = 0;
    double busy_cost = 0.0;
    for (int j = 0; j < sim_n_cores(s); j++) {
        const int busy = sim_core_busy(s, j);
        if (busy && !p->wait) {
            continue;
        }
        const CostInput in = {
            .now = sim_now(s),
            .eft = sim_eft(s, task, j),
            .energy = energy(task, j, sim_est(s, task, j)),
            .move = move_term(s, p, ref.bytes, task, j),
            .lft = deadline != NULL ? deadline[task] : (double)INFINITY,
        };
        double c = sched_cost_eval(&in, &ref, p);
        if (!isfinite(c)) {
            return SELECT_ERROR; /* never let NaN decide */
        }
        if (busy) {
            if (!have_busy || c < busy_cost) {
                have_busy = 1;
                busy_cost = c;
            }
        } else if (best_idle < 0 || c < idle_cost) {
            best_idle = j;
            idle_cost = c;
        }
    }
    if (best_idle >= 0 && have_busy && busy_cost < idle_cost) {
        return -1;
    }
    return best_idle;
}

Policy sched_policy_weighted(const CostParams *p)
{
    Policy pol = {"weighted", weighted_priority, weighted_select, NULL, (void *)p};
    return pol;
}

int sched_is_weighted(const Policy *p)
{
    return p != NULL && p->select_core == weighted_select;
}
