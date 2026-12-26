/*
 * policy_peft.c — dynamic PEFT. Priority: rank_oct (descending). Core: smallest
 * EFT + OCT, ties to the smaller id. The waiting variant follows the same rule as
 * policy_eft_wait.c: defer only if a busy core is strictly better than every idle
 * one, so a later FINISH event always re-runs the decision.
 * The engine has checked the table's size before the first callback.
 */
#include "policy_peft.h"

#include "sched_policies.h"

#include <math.h>
#include <stddef.h>

static double peft_priority(const SimState *s, int task, void *ctx)
{
    (void)s;
    const PeftOct *oct = ctx;
    return oct->rank[task];
}

static int select_core(const SimState *s, int task, const PeftOct *oct, int wait)
{
    const double *row = &oct->cost[(size_t)task * (size_t)oct->n_cores];
    int best_idle = -1;
    double idle_cost = 0.0;
    int have_busy = 0;
    double busy_cost = 0.0;
    for (int j = 0; j < oct->n_cores; j++) {
        const int busy = sim_core_busy(s, j);
        if (busy && !wait) {
            continue;
        }
        const double cost = sim_eft(s, task, j) + row[j];
        if (busy) {
            if (!have_busy || cost < busy_cost) {
                have_busy = 1;
                busy_cost = cost;
            }
        } else if (best_idle < 0 || cost < idle_cost) {
            best_idle = j;
            idle_cost = cost;
        }
    }
    if (best_idle >= 0 && have_busy && busy_cost < idle_cost) {
        return -1;
    }
    return best_idle;
}

static int peft_select(const SimState *s, int task, void *ctx)
{
    return select_core(s, task, ctx, 0);
}

static int peft_wait_select(const SimState *s, int task, void *ctx)
{
    return select_core(s, task, ctx, 1);
}

Policy sched_policy_peft(const PeftOct *oct, int wait)
{
    Policy pol = {wait ? "dynamic-peft-wait" : "dynamic-peft", peft_priority,
                  wait ? peft_wait_select : peft_select, NULL, (void *)oct};
    return pol;
}

int sched_is_peft(const Policy *p)
{
    return p != NULL && (p->priority == peft_priority || p->select_core == peft_select ||
                         p->select_core == peft_wait_select);
}

int sched_peft_check(const void *ctx, int v, int n_cores)
{
    const PeftOct *oct = ctx;
    if (oct == NULL || oct->cost == NULL || oct->rank == NULL || oct->v != v ||
        oct->n_cores != n_cores) {
        return SCHED_ERR_ARG;
    }
    const size_t n = (size_t)v * (size_t)n_cores;
    for (size_t k = 0; k < n; k++) {
        if (!isfinite(oct->cost[k]) || oct->cost[k] < 0.0) {
            return SCHED_ERR_ARG;
        }
    }
    for (int i = 0; i < v; i++) {
        if (!isfinite(oct->rank[i]) || oct->rank[i] < 0.0) {
            return SCHED_ERR_ARG;
        }
    }
    return SCHED_OK;
}
