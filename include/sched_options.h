/*
 * sched_options.h — run_with(): run_traced() plus the options that have no place
 * in Config yet: a systematic error of the estimates (bias) and the learned
 * correction of it (EMA). See docs/cost_model.md.
 */
#ifndef SCHED_OPTIONS_H
#define SCHED_OPTIONS_H

#include "sched_trace.h"
#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Smoothing factor in [0, 1]; 0 = no EMA. Works with every policy: with EMA
     * on, sim_eft() and a busy core's sim_core_free_at() use the corrected
     * estimate sim_est() instead of est_time(). Actual times never depend on it. */
    double ema_lambda;
    /* Real duration = est_time * bias * noise. [n_types * n_cores], entry
     * type * n_cores + core, finite and > 0; NULL = 1.0 everywhere.
     * A fair comparison passes the SAME table to every policy, table mode
     * included. Do not draw it from Config.seed: the noise uses that stream. */
    const double *bias;
    /* Number of task types; needed if EMA or bias is used. Every Dag.task_type
     * must lie in [0, n_types); a NULL task_type means type 0 for all. */
    int n_types;
} RunOptions;

/* opts NULL = no EMA, no bias, i.e. run_traced(). Bad options: SCHED_ERR_ARG. */
int run_with(const Config *cfg, const RunOptions *opts, Result *out, FILE *event_log,
             RunTrace *trace);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_OPTIONS_H */
