/*
 * cost.c — the weighted cost formula. MODULE B OWNS THIS FILE: change terms and
 * normalisation here; nothing else in the engine needs to change.
 * docs/cost_model.md explains each term.
 */
#include "cost.h"

#include <math.h>

static double scaled(double x, double ref)
{
    return ref > 0.0 ? x / ref : 0.0;
}

double sched_cost_eval(const CostInput *in, const CostScales *ref, const CostParams *w)
{
    /* No deadline: lft is INFINITY, lateness -INFINITY, risk 0. */
    double late = in->eft - in->lft;
    double risk = late > 0.0 ? scaled(late, ref->time) : 0.0;
    return scaled(in->eft - in->now, ref->time) + w->beta * scaled(in->energy, ref->energy) +
           w->gamma * in->move + w->delta * risk;
}

static int weight_ok(double x)
{
    return isfinite(x) && x >= 0.0;
}

int sched_cost_check(const CostParams *p)
{
    return p != NULL && weight_ok(p->beta) && weight_ok(p->gamma) && weight_ok(p->delta)
               ? SCHED_OK
               : SCHED_ERR_ARG;
}
