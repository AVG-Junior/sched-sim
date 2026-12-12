/*
 * scheduler.h — public interface of the sched-sim engine (module C).
 *
 * DRAFT: changes to this file need approval from A, B and D (see CODEOWNERS)
 * and the `interface-change` PR label (enforced by ci-gate).
 * Time unit: double, microseconds.
 */
#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* run() return codes */
#define SCHED_OK 0
#define SCHED_ERR_ARG (-1)
#define SCHED_ERR_UNIMPL (-2)
#define SCHED_ERR_DEADLOCK (-3)

/* Opaque to policies: read-only view of engine state, defined by engine (C). */
typedef struct SimState SimState;
/* Static schedule table produced by D (per-core task sequence). */
typedef struct StaticSchedule StaticSchedule;

/* ---- A provides ---- */
typedef struct {
    int v, e;             /* task count, edge count */
    int *succ_off, *succ; /* CSR: succ[succ_off[i]..succ_off[i+1]) */
    int *pred_off, *pred;
    double *edge_data; /* aligned with succ, bytes */
    int *task_type;    /* compute/memory-bound..., B looks up CPI */
    double *deadline;  /* may be NULL */
    double *rank_u;    /* precomputed by A with average cost */
} Dag;

/* ---- B provides ---- */
double est_time(int task, int core);    /* current estimate (incl. EMA) */
double actual_time(int task, int core); /* estimate * (1 + eps[task][core]) */
double energy(int task, int core, double dur);
double comm_time(int src_core, int dst_core, double bytes);
double cost(const SimState *s, int task, int core); /* a*EFT + b*E + g*move + d*risk */
void ema_update(int task, int core, double actual);

/* ---- C defines ---- */
typedef struct {
    const char *name;
    double (*priority)(const SimState *s, int task, void *ctx);
    int (*select_core)(const SimState *s, int task, void *ctx); /* -1 = defer */
    void (*on_finish)(const SimState *s, int task, int core, double actual, void *ctx);
    void *ctx;
} Policy;

typedef struct {
    const Dag *dag;
    int n_p, n_e;
    uint64_t seed;
    double sigma;
    const Policy *policy;
    const StaticSchedule *table; /* table-driven mode only, else NULL */
} Config;

typedef struct {
    double makespan, energy, sched_time_us;
    int migrations, deadline_miss;
} Result;

/* Runs one simulation. Returns SCHED_OK or a negative SCHED_ERR_* code. */
int run(const Config *cfg, Result *out, FILE *event_log);

#ifdef __cplusplus
}
#endif

#endif /* SCHEDULER_H */
