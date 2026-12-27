/*
 * sched_model.h — module B: time, communication, energy and bias model.
 * Implements est_time(), comm_time() and energy() of scheduler.h. Link
 * `sched_b`. Formulas and open values: docs/cost_model.md.
 * Units: microseconds and bytes. Energy is power * microseconds; the default
 * powers are relative, so only ratios of energies mean anything with them.
 */
#ifndef SCHED_MODEL_H
#define SCHED_MODEL_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double active; /* while computing */
    double idle;   /* otherwise, waiting for data included */
} CorePower;

typedef struct {
    int n_p;          /* cores 0..n_p-1 are P-cores, as in Config */
    double latency;   /* L, us per cross-core message */
    double bandwidth; /* bytes per us, > 0 */
    CorePower p, e;
} ModelParams;

/* L = 0, 1 byte/us, and the relative powers of ARM Juno r2 (docs/cost_model.md). */
ModelParams sched_model_default(int n_p);

/* Sets the model used by the functions below; call it before a run, never during
 * one. SCHED_ERR_ARG for negative or non-finite values; the old model then stays.
 * Without a call, sched_model_default(0) applies: every core is an E-core. */
int sched_model_set(const ModelParams *m);

/* Execution times for est_time(): module A's DagCsr.exec_cost, [v * n_types],
 * row = task, in us. With 2 columns they are core types (0 = P, 1 = E, split at
 * ModelParams.n_p); otherwise there is one column per core and n_types must equal
 * n_cores. Not copied: keep it alive until the run ends. SCHED_ERR_ARG on bad
 * arguments; the old table then stays. Without a table est_time() is NaN, which
 * the engine rejects. */
int sched_model_set_times(const double *exec_cost, int v, int n_types, int n_cores);

/* Idle energy of one core: idle power * (makespan - busy). `busy` is computing
 * time only (CoreTrace.busy). Report it next to energy(), do not mix the two. */
double idle_energy(int core, double makespan, double busy);

/* Fills bias[n_types * n_cores] for RunOptions.bias. Each (task type, P or E) pair
 * draws one value, uniform in 1 +- amp, 0 <= amp < 1 (amp = 0 gives exactly 1);
 * cores 0..n_p-1 share the P value, the others the E value. One table per seed,
 * shared by all policies. The stream differs from the noise of the same seed. The
 * same seed gives the same pattern at every amp and the same values for every
 * number of cores. SCHED_ERR_ARG on bad arguments. */
int bias_build(uint64_t seed, double amp, int n_types, int n_p, int n_cores, double *bias);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_MODEL_H */
