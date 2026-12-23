/* cost.h — cost formula and policy recognition (internal to C and B). */
#ifndef SCHED_COST_INTERNAL_H
#define SCHED_COST_INTERNAL_H

#include "sched_cost.h"

typedef struct {
    double now;
    double eft;    /* estimated finish of the task on this core */
    double energy; /* estimated energy of the task on this core */
    double move;   /* gamma term, already normalised */
    double lft;    /* deadline; INFINITY = none */
} CostInput;

/* Pure. A scale that is not > 0 switches its term off. */
double sched_cost_eval(const CostInput *in, const CostScales *ref, const CostParams *w);

/* 1 if `p` is (a copy of) sched_policy_weighted; its ctx is then the CostParams. */
int sched_is_weighted(const Policy *p);

/* SCHED_OK, or SCHED_ERR_ARG for NULL, negative or non-finite weights. */
int sched_cost_check(const CostParams *p);

#endif /* SCHED_COST_INTERNAL_H */
