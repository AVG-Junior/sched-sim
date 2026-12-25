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
#define SCHED_ERR_DEADLOCK (-3) /* no runnable task and no event left (e.g. cyclic DAG) */
#define SCHED_ERR_NOMEM (-4)
#define SCHED_ERR_VALUE (-5) /* NaN/negative time, out-of-range core from B or a policy */
#define SCHED_ERR_IO (-6)    /* writing the event log failed */

/* Opaque to policies: read-only view of engine state, defined by engine (C). */
typedef struct SimState SimState;
/* Static schedule table produced by D: for every core, the order in which it
 * runs its tasks (sorted by planned start time, so insertion-based HEFT output
 * works unchanged). CSR layout: core c runs seq[core_off[c] .. core_off[c+1]).
 * Every task must appear exactly once. Read-only for C; owned by the caller. */
typedef struct StaticSchedule {
    int v;               /* task count, must equal dag->v */
    int n_cores;         /* must equal n_p + n_e */
    const int *core_off; /* [n_cores + 1], core_off[0] = 0, core_off[n_cores] = v */
    const int *seq;      /* [v] task ids */
} StaticSchedule;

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
/* Base estimate: a pure function, WITHOUT EMA correction and without noise. The
 * engine derives the simulated actual time from it, so a learned correction in
 * here would change the ground truth. */
double est_time(int task, int core);
/* To be removed, do not implement: the engine is taking over the noise. */
double actual_time(int task, int core);
double energy(int task, int core, double dur);
double comm_time(int src_core, int dst_core, double bytes);
/* To be removed, do not implement: the engine never calls cost() or ema_update().
 * The cost formula is in src/cost.c, EMA in the engine; see docs/cost_model.md. */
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
    /* Table-driven mode: when non-NULL, `policy` must be NULL (or
     * &sched_policy_table); tasks run in each core's table order, as early as
     * data allows (eager). Otherwise NULL. */
    const StaticSchedule *table;
} Config;

typedef struct {
    double makespan, energy, sched_time_us;
    int migrations, deadline_miss;
} Result;

/* ---- C provides: read-only view of SimState for policies and B's cost() ----
 * Cores 0..n_p-1 are P-cores, n_p..n_p+n_e-1 are E-cores. Out-of-range
 * arguments return the "unavailable" value noted on each function.
 * A core is busy from dispatch (reservation) until its task finishes;
 * communication only delays the start time, it never occupies a core. */
double sim_now(const SimState *s);
const Dag *sim_dag(const SimState *s);
int sim_n_cores(const SimState *s);
int sim_core_is_perf(const SimState *s, int core); /* 1 = P-core, 0 = E-core/invalid */
int sim_core_busy(const SimState *s, int core);    /* invalid core => 1 (busy) */
/* Busy core: its ESTIMATED finish, which may be earlier than sim_now() when the task
 * runs longer than estimated. Invalid core => INFINITY. */
double sim_core_free_at(const SimState *s, int core);
int sim_task_core(const SimState *s, int task);            /* -1 until dispatched */
double sim_task_finish(const SimState *s, int task);       /* AFT; INFINITY until DONE */
uint64_t sim_ready_seq(const SimState *s, int task);       /* order in which tasks became ready */
uint64_t sim_n_dispatched(const SimState *s);              /* tasks dispatched so far */
uint64_t sim_core_dispatched(const SimState *s, int core); /* tasks dispatched on core so far */
/* Table mode only (else -1): core and 0-based position in that core's sequence. */
int sim_table_core(const SimState *s, int task);
int sim_table_pos(const SimState *s, int task);
/* DAT(i,j) = max over preds p of AFT(p) + comm_time(core(p), j, bytes)*[core(p)!=j];
 * 0 for entry tasks; INFINITY if some predecessor is not DONE. */
double sim_data_ready(const SimState *s, int task, int core);
/* EFT(i,j) = max(now, free_at_j, DAT(i,j)) + est_time(i,j), with the corrected
 * estimate sim_est() (sched_cost.h) when EMA is on. Equals the HEFT
 * paper's formula for busy cores; for idle cores `now` replaces a stale free_at. */
double sim_eft(const SimState *s, int task, int core);

/* Runs one simulation. Returns SCHED_OK or a negative SCHED_ERR_* code. */
int run(const Config *cfg, Result *out, FILE *event_log);

#ifdef __cplusplus
}
#endif

#endif /* SCHEDULER_H */
