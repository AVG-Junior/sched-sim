/*
 * sched_model.h — module B: communication, energy and bias model. Implements
 * comm_time() and energy() of scheduler.h; est_time() still comes from the
 * workload. Link `sched_b`. Formulas and open values: docs/cost_model.md.
 * Units: microseconds, bytes, watts; energies are therefore in microjoules.
 */
#ifndef SCHED_MODEL_H
#define SCHED_MODEL_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double active; /* W while computing */
    double idle;   /* W otherwise, waiting for data included */
} CorePower;

typedef struct {
    int n_p;          /* cores 0..n_p-1 are P-cores, as in Config */
    double latency;   /* L, us per cross-core message */
    double bandwidth; /* bytes per us, > 0 */
    CorePower p, e;
} ModelParams;

/* L = 0, 1 byte/us, and PLACEHOLDER powers until the team decides B5. */
ModelParams sched_model_default(int n_p);

/* Sets the model used by the functions below; call it before a run, never during
 * one. SCHED_ERR_ARG for negative or non-finite values; the old model then stays.
 * Without a call, sched_model_default(0) applies: every core is an E-core. */
int sched_model_set(const ModelParams *m);

/* Idle energy of one core: idle power * (makespan - busy). `busy` is computing
 * time only (CoreTrace.busy). Report it next to energy(), do not mix the two. */
double idle_energy(int core, double makespan, double busy);

/* Fills bias[n_types * n_cores] for RunOptions.bias, each entry uniform in
 * 1 +- amp, 0 <= amp < 1 (amp = 0 gives exactly 1). One table per seed, shared by
 * all policies. The stream differs from the noise of the same seed, and the same
 * seed gives the same pattern at every amp. SCHED_ERR_ARG on bad arguments. */
int bias_build(uint64_t seed, double amp, int n_types, int n_cores, double *bias);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_MODEL_H */
