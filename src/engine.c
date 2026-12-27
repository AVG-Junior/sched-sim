/*
 * engine.c — discrete-event scheduling engine (module C).
 *
 * Loop: pop the earliest event (almost always a TASK_FINISH), update state, then
 * run the decision loop (policy picks ready tasks and cores). All storage is
 * allocated before the main loop; the loop itself never allocates.
 *
 * Built with _POSIX_C_SOURCE=200809L (CMakeLists.txt) for clock_gettime.
 *
 * Semantics (assumptions pending team decisions):
 *  - A dispatch reserves the core from the decision time until the task ends.
 *    Communication only delays the start (start = max(now, DAT)); it does not
 *    occupy a core.
 *  - `migrations` counts DAG edges whose endpoints ran on different cores.
 *  - All events with the same timestamp are handled first, then the decision
 *    loop runs once (G4). Timestamps must be exactly equal: 0.1 + 0.2 and 0.3
 *    are two events.
 *  - Actual time = est_time(task, core) * bias * noise[task]; noise is a
 *    lognormal multiplier drawn per seed before the loop (src/noise.c), bias
 *    comes from RunOptions (1.0 without one). B's actual_time(), cost() and
 *    ema_update() are not called.
 *  - EMA (RunOptions.ema_lambda): one ratio actual / est_time per (task type,
 *    P or E), starting at 1.0 every run, updated with computing time only. It
 *    corrects what policies see (sim_est), never the actual time.
 *  - Policies see a busy core's estimated finish (start + sim_est), never the
 *    true one. A task running past its estimate counts as finishing "now".
 *  - Waiting (dispatch -> start) and computing (start -> finish) are recorded
 *    separately (G5); busy_time counts computing only.
 *  - Table mode keeps each core's order and starts tasks as early as data
 *    allows (eager). It never force-dispatches: an order that contradicts the
 *    DAG ends in SCHED_ERR_DEADLOCK. RunOptions.not_before holds a ready task back
 *    until its time, without reserving the core.
 */
#include "cost.h"
#include "heap.h"
#include "noise.h"
#include "policy_peft.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "scheduler.h"
#include "trace.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef SCHED_CHECKS
/* Active in every build type (independent of NDEBUG). */
#define SCHED_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "sched: invariant violated: %s (%s:%d)\n", #cond, __FILE__,      \
                          __LINE__);                                                               \
            abort();                                                                               \
        }                                                                                          \
    } while (0)
#else
#define SCHED_CHECK(cond) ((void)0)
#endif

/* Event-log time format; SCHED_LOG_HEX prints exact bits (determinism test). */
#ifdef SCHED_LOG_HEX
#define SCHED_TFMT "%a"
#else
#define SCHED_TFMT "%.3f"
#endif

enum { TS_WAITING, TS_READY, TS_RUNNING, TS_DONE };
/* EV_RELEASE: a ready task reaches its RunOptions.not_before. */
typedef enum { EV_TASK_FINISH = 0, EV_RELEASE = 1 } EventType;

typedef struct {
    double time;
    int type;
    int task;
    uint64_t seq;
} Event;

typedef struct {
    double prio; /* stored when the task becomes ready */
    int task;
} ReadyItem;

typedef struct {
    int busy;
    int running;      /* task id or -1 */
    double free_at;   /* busy: ESTIMATED finish (policies read it); idle: last finish */
    double busy_time; /* computing only */
    double wait_time; /* reserved but waiting for data */
    double energy;    /* dynamic */
} Core;

typedef struct {
    int state;
    int remaining; /* unfinished predecessors */
    int core;      /* -1 until dispatched */
    uint64_t ready_seq;
    double t_ready, t_dispatch, t_data_ready;
    double act_start, act_finish;
    double est, est_ema; /* est_time; the same corrected by EMA at dispatch */
    double bias, dur;    /* dur = est * bias * noise */
    double energy;
} TaskState;

struct SimState {
    const Config *cfg;
    const Policy *pol; /* cfg->policy, or the built-in table policy */
    const Dag *dag;
    int n_cores;
    int n_idle;
    int n_done;
    double now;
    uint64_t n_dispatched, next_ready_seq, next_event_seq;
    Core *cores;
    TaskState *ts;
    double *pred_bytes;  /* aligned with dag->pred */
    ReadyItem *deferred; /* scratch for deferred tasks, capacity V */
    int *batch;          /* tasks dispatched in the current decision, capacity n_cores */
    int n_batch;
    uint64_t *core_dispatched; /* per core */
    int *tbl_core, *tbl_pos;   /* table mode: per task, else NULL */
    double *noise;             /* per-task lognormal multiplier, from cfg->seed */
    const double *bias;        /* [n_types * n_cores] from RunOptions, or NULL */
    const double *not_before;  /* [v] from RunOptions, or NULL */
    const double *idle_power;  /* [n_cores] from RunOptions, or NULL */
    double ema_lambda;
    double *ema;       /* [n_types * 2] learned ratios, P then E; NULL = EMA off */
    CostScales scales; /* NaN unless the policy is sched_policy_weighted */
    Heap events, ready;
    /* accumulated outputs */
    double energy;
    int migrations;
};

/* ---------- ordering ---------- */

/* Earlier time first; then type, task id, sequence (total order => reproducible). */
static int event_less(const void *pa, const void *pb)
{
    const Event *a = pa;
    const Event *b = pb;
    if (a->time < b->time) {
        return 1;
    }
    if (b->time < a->time) {
        return 0;
    }
    if (a->type != b->type) {
        return a->type < b->type;
    }
    if (a->task != b->task) {
        return a->task < b->task;
    }
    return a->seq < b->seq;
}

/* Higher priority first; equal priority => smaller task id. */
static int ready_less(const void *pa, const void *pb)
{
    const ReadyItem *a = pa;
    const ReadyItem *b = pb;
    if (b->prio < a->prio) {
        return 1;
    }
    if (a->prio < b->prio) {
        return 0;
    }
    return a->task < b->task;
}

/* ---------- read-only accessors (public API) ---------- */

static int core_ok(const SimState *s, int core)
{
    return s != NULL && core >= 0 && core < s->n_cores;
}

static int task_ok(const SimState *s, int task)
{
    return s != NULL && task >= 0 && task < s->dag->v;
}

double sim_now(const SimState *s)
{
    return s == NULL ? 0.0 : s->now;
}

const Dag *sim_dag(const SimState *s)
{
    return s == NULL ? NULL : s->dag;
}

int sim_n_cores(const SimState *s)
{
    return s == NULL ? 0 : s->n_cores;
}

int sim_core_is_perf(const SimState *s, int core)
{
    return core_ok(s, core) && core < s->cfg->n_p;
}

int sim_core_busy(const SimState *s, int core)
{
    return core_ok(s, core) ? s->cores[core].busy : 1;
}

double sim_core_free_at(const SimState *s, int core)
{
    return core_ok(s, core) ? s->cores[core].free_at : (double)INFINITY;
}

int sim_task_core(const SimState *s, int task)
{
    return task_ok(s, task) ? s->ts[task].core : -1;
}

double sim_task_finish(const SimState *s, int task)
{
    if (!task_ok(s, task) || s->ts[task].state != TS_DONE) {
        return (double)INFINITY;
    }
    return s->ts[task].act_finish;
}

uint64_t sim_ready_seq(const SimState *s, int task)
{
    return task_ok(s, task) ? s->ts[task].ready_seq : 0;
}

uint64_t sim_n_dispatched(const SimState *s)
{
    return s == NULL ? 0 : s->n_dispatched;
}

uint64_t sim_core_dispatched(const SimState *s, int core)
{
    return core_ok(s, core) ? s->core_dispatched[core] : 0;
}

int sim_table_core(const SimState *s, int task)
{
    return task_ok(s, task) && s->tbl_core != NULL ? s->tbl_core[task] : -1;
}

int sim_table_pos(const SimState *s, int task)
{
    return task_ok(s, task) && s->tbl_pos != NULL ? s->tbl_pos[task] : -1;
}

double sim_data_ready(const SimState *s, int task, int core)
{
    if (!task_ok(s, task) || !core_ok(s, core)) {
        return (double)INFINITY;
    }
    const Dag *d = s->dag;
    double dat = 0.0;
    for (int k = d->pred_off[task]; k < d->pred_off[task + 1]; k++) {
        const TaskState *p = &s->ts[d->pred[k]];
        if (p->state != TS_DONE) {
            return (double)INFINITY;
        }
        double t = p->act_finish;
        if (p->core != core) {
            t += comm_time(p->core, core, s->pred_bytes[k]);
        }
        if (dat < t) {
            dat = t;
        }
    }
    return dat;
}

double sim_eft(const SimState *s, int task, int core)
{
    if (!task_ok(s, task) || !core_ok(s, core)) {
        return (double)INFINITY;
    }
    double start = s->now;
    if (start < s->cores[core].free_at) {
        start = s->cores[core].free_at;
    }
    double dat = sim_data_ready(s, task, core);
    if (start < dat) {
        start = dat;
    }
    return start + sim_est(s, task, core);
}

/* Index into bias; only used when it is set (types checked). */
static size_t type_core(const SimState *s, int task, int core)
{
    size_t type = s->dag->task_type != NULL ? (size_t)s->dag->task_type[task] : 0;
    return type * (size_t)s->n_cores + (size_t)core;
}

/* Index into ema, likewise. Cores of one kind share a ratio: they also share the
 * systematic error, and each ratio learns from several times as many tasks. */
static size_t type_kind(const SimState *s, int task, int core)
{
    size_t type = s->dag->task_type != NULL ? (size_t)s->dag->task_type[task] : 0;
    return type * 2 + (core < s->cfg->n_p ? 0 : 1);
}

double sim_est(const SimState *s, int task, int core)
{
    if (!task_ok(s, task) || !core_ok(s, core)) {
        return (double)INFINITY;
    }
    double est = est_time(task, core);
    return s->ema != NULL ? est * s->ema[type_kind(s, task, core)] : est;
}

double sim_cross_bytes(const SimState *s, int task, int core)
{
    if (!task_ok(s, task) || !core_ok(s, core)) {
        return (double)INFINITY;
    }
    const Dag *d = s->dag;
    double bytes = 0.0;
    for (int k = d->pred_off[task]; k < d->pred_off[task + 1]; k++) {
        int from = s->ts[d->pred[k]].core;
        if (from < 0) {
            return (double)INFINITY;
        }
        if (from != core) {
            bytes += s->pred_bytes[k];
        }
    }
    return bytes;
}

CostScales sim_cost_scales(const SimState *s)
{
    const CostScales none = {(double)NAN, (double)NAN, (double)NAN};
    return s != NULL ? s->scales : none;
}

/* ---------- setup ---------- */

/* Shape checks on the table; duplicates/missing tasks are caught in build_table. */
static int validate_table(const Config *cfg)
{
    const StaticSchedule *t = cfg->table;
    if (cfg->policy != NULL && cfg->policy != &sched_policy_table) {
        return SCHED_ERR_ARG;
    }
    if (t->v != cfg->dag->v || t->n_cores != cfg->n_p + cfg->n_e || t->core_off == NULL ||
        t->seq == NULL || t->core_off[0] != 0 || t->core_off[t->n_cores] != t->v) {
        return SCHED_ERR_ARG;
    }
    for (int c = 0; c < t->n_cores; c++) {
        if (t->core_off[c] > t->core_off[c + 1]) {
            return SCHED_ERR_ARG;
        }
    }
    return SCHED_OK;
}

static int validate(const Config *cfg)
{
    const Dag *d = cfg->dag;
    if (d->v <= 0 || d->e < 0 || cfg->n_p < 0 || cfg->n_e < 0 || cfg->n_p > INT_MAX - cfg->n_e ||
        cfg->n_p + cfg->n_e == 0) {
        return SCHED_ERR_ARG;
    }
    if (d->succ_off == NULL || d->pred_off == NULL ||
        (d->e > 0 && (d->succ == NULL || d->pred == NULL))) {
        return SCHED_ERR_ARG;
    }
    if (d->succ_off[0] != 0 || d->pred_off[0] != 0 || d->succ_off[d->v] != d->e ||
        d->pred_off[d->v] != d->e) {
        return SCHED_ERR_ARG;
    }
    for (int i = 0; i < d->v; i++) {
        if (d->succ_off[i] > d->succ_off[i + 1] || d->pred_off[i] > d->pred_off[i + 1]) {
            return SCHED_ERR_ARG;
        }
    }
    for (int k = 0; k < d->e; k++) {
        if (d->succ[k] < 0 || d->succ[k] >= d->v || d->pred[k] < 0 || d->pred[k] >= d->v) {
            return SCHED_ERR_ARG;
        }
    }
    if (!(cfg->sigma >= 0.0) || !isfinite(cfg->sigma)) {
        return SCHED_ERR_ARG;
    }
    for (int i = 0; d->deadline != NULL && i < d->v; i++) {
        if (isnan(d->deadline[i]) || d->deadline[i] <= -(double)INFINITY) {
            return SCHED_ERR_ARG; /* +INFINITY = this task has no deadline */
        }
    }
    if (cfg->table != NULL) {
        return validate_table(cfg);
    }
    if (cfg->policy == NULL || cfg->policy->priority == NULL || cfg->policy->select_core == NULL) {
        return SCHED_ERR_ARG;
    }
    if (cfg->policy->select_core == sched_policy_table.select_core) {
        return SCHED_ERR_ARG; /* forgotten table: would run one task at a time */
    }
    if (sched_is_peft(cfg->policy)) {
        return sched_peft_check(cfg->policy->ctx, d->v, cfg->n_p + cfg->n_e);
    }
    return sched_is_weighted(cfg->policy) ? sched_cost_check(cfg->policy->ctx) : SCHED_OK;
}

/* Needs a validated cfg. */
static int validate_options(const Config *cfg, const RunOptions *o)
{
    const Dag *d = cfg->dag;
    if (o->not_before != NULL && cfg->table == NULL) {
        return SCHED_ERR_ARG;
    }
    for (int i = 0; o->not_before != NULL && i < d->v; i++) {
        if (!isfinite(o->not_before[i]) || o->not_before[i] < 0.0) {
            return SCHED_ERR_ARG;
        }
    }
    for (int j = 0; o->idle_power != NULL && j < cfg->n_p + cfg->n_e; j++) {
        if (!isfinite(o->idle_power[j]) || o->idle_power[j] < 0.0) {
            return SCHED_ERR_ARG;
        }
    }
    if (!(o->ema_lambda >= 0.0) || o->ema_lambda > 1.0) {
        return SCHED_ERR_ARG;
    }
    if (o->bias == NULL && !(o->ema_lambda > 0.0)) {
        return SCHED_OK; /* types are not used */
    }
    if (o->n_types <= 0) {
        return SCHED_ERR_ARG;
    }
    for (int i = 0; d->task_type != NULL && i < d->v; i++) {
        if (d->task_type[i] < 0 || d->task_type[i] >= o->n_types) {
            return SCHED_ERR_ARG;
        }
    }
    size_t n = (size_t)o->n_types * (size_t)(cfg->n_p + cfg->n_e);
    for (size_t k = 0; o->bias != NULL && k < n; k++) {
        if (!isfinite(o->bias[k]) || !(o->bias[k] > 0.0)) {
            return SCHED_ERR_ARG;
        }
    }
    return SCHED_OK;
}

static void *alloc_array(size_t n, size_t size)
{
    if (n == 0 || size == 0 || n > SIZE_MAX / size) {
        return NULL;
    }
    return calloc(n, size);
}

/* Fills pred_bytes[k] = bytes of edge pred[k] -> task, from the succ-side data. The
 * total must be finite, so that no sum over edges (transfer volume) can overflow. */
static int build_pred_bytes(SimState *s)
{
    const Dag *d = s->dag;
    for (int k = 0; k < d->e; k++) {
        s->pred_bytes[k] = -1.0;
    }
    double total = 0.0;
    for (int u = 0; u < d->v; u++) {
        for (int k = d->succ_off[u]; k < d->succ_off[u + 1]; k++) {
            int v = d->succ[k];
            double bytes = d->edge_data != NULL ? d->edge_data[k] : 0.0;
            if (!(bytes >= 0.0) || !isfinite(bytes)) {
                return SCHED_ERR_ARG;
            }
            int slot = -1;
            for (int m = d->pred_off[v]; m < d->pred_off[v + 1]; m++) {
                if (d->pred[m] == u && s->pred_bytes[m] < 0.0) {
                    slot = m;
                    break;
                }
            }
            if (slot < 0) {
                return SCHED_ERR_ARG; /* succ and pred lists disagree */
            }
            s->pred_bytes[slot] = bytes;
            total += bytes;
        }
    }
    return isfinite(total) ? SCHED_OK : SCHED_ERR_VALUE;
}

/* tbl_core/tbl_pos from the CSR table; every task must appear exactly once. */
static int build_table(SimState *s)
{
    const StaticSchedule *t = s->cfg->table;
    for (int i = 0; i < t->v; i++) {
        s->tbl_core[i] = -1;
        s->tbl_pos[i] = -1;
    }
    for (int c = 0; c < t->n_cores; c++) {
        for (int k = t->core_off[c]; k < t->core_off[c + 1]; k++) {
            int task = t->seq[k];
            if (task < 0 || task >= t->v || s->tbl_core[task] >= 0) {
                return SCHED_ERR_ARG; /* out of range or listed twice */
            }
            s->tbl_core[task] = c;
            s->tbl_pos[task] = k - t->core_off[c];
        }
    }
    return SCHED_OK; /* core_off[n_cores] == v and no duplicates => all present */
}

/* Reference scales for the weighted cost, from base estimates only. */
static int build_scales(SimState *s)
{
    const Dag *d = s->dag;
    const double pairs = (double)d->v * (double)s->n_cores;
    CostScales sum = {0.0, 0.0, 0.0};
    for (int i = 0; i < d->v; i++) {
        for (int j = 0; j < s->n_cores; j++) {
            double est = est_time(i, j);
            double en = energy(i, j, est);
            if (!(est >= 0.0) || !(en >= 0.0)) {
                return SCHED_ERR_VALUE;
            }
            sum.time += est;
            sum.energy += en;
        }
    }
    for (int k = 0; k < d->e; k++) {
        sum.bytes += s->pred_bytes[k];
    }
    if (!isfinite(sum.time) || !isfinite(sum.energy) || !isfinite(sum.bytes)) {
        return SCHED_ERR_VALUE;
    }
    s->scales = (CostScales){sum.time / pairs, sum.energy / pairs, sum.bytes / (double)d->v};
    return SCHED_OK;
}

static int init_options(SimState *s, const RunOptions *o)
{
    s->bias = o->bias;
    s->not_before = o->not_before;
    s->idle_power = o->idle_power;
    s->ema_lambda = o->ema_lambda;
    if (o->ema_lambda > 0.0) {
        size_t n = (size_t)o->n_types * 2;
        s->ema = alloc_array(n, sizeof *s->ema);
        if (s->ema == NULL) {
            return SCHED_ERR_NOMEM;
        }
        for (size_t k = 0; k < n; k++) {
            s->ema[k] = 1.0;
        }
    }
    return SCHED_OK;
}

static void sim_destroy(SimState *s)
{
    if (s == NULL) {
        return;
    }
    heap_free(&s->events);
    heap_free(&s->ready);
    free(s->cores);
    free(s->ts);
    free(s->pred_bytes);
    free(s->deferred);
    free(s->batch);
    free(s->core_dispatched);
    free(s->tbl_core);
    free(s->tbl_pos);
    free(s->noise);
    free(s->ema);
    free(s);
}

static int sim_create(const Config *cfg, const RunOptions *opts, SimState **out)
{
    int rc = SCHED_ERR_NOMEM;
    SimState *s = calloc(1, sizeof *s);
    *out = NULL;
    if (s == NULL) {
        return SCHED_ERR_NOMEM;
    }
    s->cfg = cfg;
    s->pol = cfg->table != NULL ? &sched_policy_table : cfg->policy;
    s->dag = cfg->dag;
    s->n_cores = cfg->n_p + cfg->n_e;
    s->n_idle = s->n_cores;
    s->scales = sim_cost_scales(NULL);
    size_t v = (size_t)cfg->dag->v;
    size_t e = (size_t)cfg->dag->e;
    s->cores = alloc_array((size_t)s->n_cores, sizeof *s->cores);
    s->ts = alloc_array(v, sizeof *s->ts);
    s->pred_bytes = alloc_array(e > 0 ? e : 1, sizeof *s->pred_bytes);
    s->deferred = alloc_array(v, sizeof *s->deferred);
    s->batch = alloc_array((size_t)s->n_cores, sizeof *s->batch);
    s->core_dispatched = alloc_array((size_t)s->n_cores, sizeof *s->core_dispatched);
    s->noise = alloc_array(v, sizeof *s->noise);
    if (cfg->table != NULL) {
        s->tbl_core = alloc_array(v, sizeof *s->tbl_core);
        s->tbl_pos = alloc_array(v, sizeof *s->tbl_pos);
    }
    if (s->cores == NULL || s->ts == NULL || s->pred_bytes == NULL || s->deferred == NULL ||
        s->batch == NULL || s->core_dispatched == NULL || s->noise == NULL ||
        (cfg->table != NULL && (s->tbl_core == NULL || s->tbl_pos == NULL))) {
        goto fail;
    }
    if (heap_init(&s->events, sizeof(Event), v, event_less) != HEAP_OK ||
        heap_init(&s->ready, sizeof(ReadyItem), v, ready_less) != HEAP_OK) {
        goto fail;
    }
    if (noise_build(cfg->seed, cfg->sigma, v, s->noise) != NOISE_OK) {
        rc = SCHED_ERR_ARG;
        goto fail;
    }
#ifdef SCHED_CHECKS
    for (size_t i = 0; i < v && !(cfg->sigma > 0.0); i++) {
        SCHED_CHECK(!(s->noise[i] < 1.0) && !(s->noise[i] > 1.0)); /* sigma = 0 => exactly 1 */
    }
#endif
    rc = build_pred_bytes(s);
    if (rc == SCHED_OK && cfg->table != NULL) {
        rc = build_table(s);
    }
    if (rc == SCHED_OK && opts != NULL) {
        rc = init_options(s, opts);
    }
    if (rc == SCHED_OK && sched_is_weighted(s->pol)) {
        rc = build_scales(s);
    }
    if (rc != SCHED_OK) {
        goto fail;
    }
    for (int i = 0; i < s->n_cores; i++) {
        s->cores[i].running = -1;
    }
    for (int i = 0; i < cfg->dag->v; i++) {
        s->ts[i].state = TS_WAITING;
        s->ts[i].core = -1;
        s->ts[i].remaining = cfg->dag->pred_off[i + 1] - cfg->dag->pred_off[i];
    }
    *out = s;
    return SCHED_OK;

fail:
    sim_destroy(s);
    return rc;
}

/* ---------- main-loop pieces (no dynamic allocation) ---------- */

/* Hands a ready task to the policy. */
static int release_task(SimState *s, int task)
{
    double prio = s->pol->priority(s, task, s->pol->ctx);
    if (isnan(prio)) {
        return SCHED_ERR_VALUE;
    }
    ReadyItem it = {prio, task};
    return heap_push(&s->ready, &it) == HEAP_OK ? SCHED_OK : SCHED_ERR_NOMEM;
}

/* All predecessors are done. A task that must not start yet stays in the event heap
 * until then. It has no FINISH event in there, so V entries are still enough. */
static int make_ready(SimState *s, int task)
{
    TaskState *t = &s->ts[task];
    t->state = TS_READY;
    t->t_ready = s->now;
    t->ready_seq = s->next_ready_seq++;
    if (s->not_before != NULL && s->now < s->not_before[task]) {
        Event ev = {s->not_before[task], EV_RELEASE, task, s->next_event_seq++};
        return heap_push(&s->events, &ev) == HEAP_OK ? SCHED_OK : SCHED_ERR_NOMEM;
    }
    return release_task(s, task);
}

/* Systematic error of est_time (B3), per task type and core. */
static double bias_factor(const SimState *s, int task, int core)
{
    return s->bias != NULL ? s->bias[type_core(s, task, core)] : 1.0;
}

/* NaN would drop out of sim_data_ready()'s maximum and count as no delay. */
static int comm_ok(const SimState *s, int task, int core)
{
    const Dag *d = s->dag;
    for (int k = d->pred_off[task]; k < d->pred_off[task + 1]; k++) {
        int from = s->ts[d->pred[k]].core;
        if (from != core) {
            double c = comm_time(from, core, s->pred_bytes[k]);
            if (!isfinite(c) || c < 0.0) {
                return 0;
            }
        }
    }
    return 1;
}

static int dispatch(SimState *s, int task, int core)
{
    TaskState *t = &s->ts[task];
    SCHED_CHECK(t->state == TS_READY);
    SCHED_CHECK(!s->cores[core].busy);
    SCHED_CHECK(s->not_before == NULL || !(s->now < s->not_before[task]));

    double dat = sim_data_ready(s, task, core);
    double est = est_time(task, core);
    double est_ema = sim_est(s, task, core);
    double bias = bias_factor(s, task, core);
    double dur = est * bias * s->noise[task];
    if (!isfinite(dat) || !comm_ok(s, task, core) || !isfinite(dur) || dur < 0.0 ||
        !isfinite(est_ema)) {
        return SCHED_ERR_VALUE;
    }
    double en = energy(task, core, dur);
    if (!isfinite(en) || en < 0.0 || !isfinite(s->energy + en)) {
        return SCHED_ERR_VALUE;
    }
    double start = s->now < dat ? dat : s->now;
    if (!isfinite(start + dur) || !isfinite(start + est_ema)) {
        return SCHED_ERR_VALUE; /* finite terms, but the sum overflows */
    }
    SCHED_CHECK(!(start < s->now));
    Event ev = {start + dur, EV_TASK_FINISH, task, s->next_event_seq};
    if (heap_push(&s->events, &ev) != HEAP_OK) {
        return SCHED_ERR_NOMEM;
    }
    s->next_event_seq++;

    const Dag *d = s->dag;
    for (int k = d->pred_off[task]; k < d->pred_off[task + 1]; k++) {
        if (s->ts[d->pred[k]].core != core) {
            s->migrations++;
        }
    }
    t->state = TS_RUNNING;
    t->core = core;
    t->t_dispatch = s->now;
    t->t_data_ready = dat;
    t->act_start = start;
    t->act_finish = ev.time;
    t->est = est;
    t->est_ema = est_ema;
    t->bias = bias;
    t->dur = dur;
    t->energy = en;
    Core *c = &s->cores[core];
    c->busy = 1;
    c->running = task;
    c->free_at = start + est_ema; /* not ev.time: that would leak the noise to policies */
    c->busy_time += dur;
    c->wait_time += start - s->now;
    c->energy += en;
    s->n_idle--;
    s->energy += en;
    s->n_dispatched++;
    s->core_dispatched[core]++;
    s->batch[s->n_batch++] = task;
    return SCHED_OK;
}

/* Plan steps 1-5: pop by priority, ask the policy, dispatch or defer. */
static int dispatch_by_policy(SimState *s)
{
    const Policy *pol = s->pol;
    size_t n_def = 0;
    int rc = SCHED_OK;
    while (rc == SCHED_OK && s->n_idle > 0 && heap_len(&s->ready) > 0) {
        ReadyItem it;
        if (heap_pop(&s->ready, &it) != HEAP_OK) {
            return SCHED_ERR_VALUE;
        }
        int j = pol->select_core(s, it.task, pol->ctx);
        if (j < -1 || j >= s->n_cores) {
            rc = SCHED_ERR_VALUE;
        } else if (j >= 0 && !s->cores[j].busy) {
            rc = dispatch(s, it.task, j);
        } else {
            s->deferred[n_def++] = it;
        }
    }
    for (size_t k = 0; k < n_def; k++) {
        if (heap_push(&s->ready, &s->deferred[k]) != HEAP_OK && rc == SCHED_OK) {
            rc = SCHED_ERR_NOMEM;
        }
    }
    return rc;
}

/* Deadlock guard: nothing runs but tasks are ready (all were deferred). Force the
 * top task onto the idle core with the smallest EFT (ties: smaller core id). */
static int force_dispatch(SimState *s)
{
    ReadyItem it;
    if (heap_pop(&s->ready, &it) != HEAP_OK) {
        return SCHED_ERR_VALUE;
    }
    int best = -1;
    double best_eft = 0.0;
    for (int j = 0; j < s->n_cores; j++) {
        if (s->cores[j].busy) {
            continue;
        }
        double eft = sim_eft(s, it.task, j);
        if (best < 0 || eft < best_eft) {
            best = j;
            best_eft = eft;
        }
    }
    SCHED_CHECK(best >= 0);
    return best < 0 ? SCHED_ERR_VALUE : dispatch(s, it.task, best);
}

static int decide(SimState *s)
{
    for (;;) {
        int rc = dispatch_by_policy(s);
        if (rc != SCHED_OK) {
            return rc;
        }
        if (heap_len(&s->events) > 0 || heap_len(&s->ready) == 0) {
            return SCHED_OK;
        }
        if (s->cfg->table != NULL) {
            return SCHED_ERR_DEADLOCK; /* forcing would break the table order */
        }
        rc = force_dispatch(s);
        if (rc != SCHED_OK) {
            return rc;
        }
    }
}

static int log_ok(int printed)
{
    return printed >= 0 ? SCHED_OK : SCHED_ERR_IO;
}

static int flush_batch(SimState *s, FILE *log)
{
    int rc = SCHED_OK;
    for (int k = 0; k < s->n_batch && rc == SCHED_OK && log != NULL; k++) {
        const TaskState *t = &s->ts[s->batch[k]];
        rc = log_ok(fprintf(log,
                            "t=" SCHED_TFMT " DISPATCH task=%d core=%d start=" SCHED_TFMT
                            " finish=" SCHED_TFMT "\n",
                            s->now, s->batch[k], t->core, t->act_start, t->act_finish));
    }
    s->n_batch = 0;
    return rc;
}

static double elapsed_ns(const struct timespec *a, const struct timespec *b)
{
    return (double)(b->tv_sec - a->tv_sec) * 1e9 + (double)(b->tv_nsec - a->tv_nsec);
}

/* Timed decision (excludes log output, which is flushed afterwards). */
static int decide_and_log(SimState *s, FILE *log, double *sched_ns)
{
    struct timespec t0;
    struct timespec t1;
    int have_clock = clock_gettime(CLOCK_MONOTONIC, &t0) == 0;
    int rc = decide(s);
    if (have_clock && clock_gettime(CLOCK_MONOTONIC, &t1) == 0) {
        *sched_ns += elapsed_ns(&t0, &t1);
    }
    int lrc = flush_batch(s, log);
    return rc != SCHED_OK ? rc : lrc;
}

/* r += lambda * (actual / est - r). Uses the stored duration: finish - start is
 * rounded and would drift r away from 1.0 even without any error. Tasks with a
 * zero estimate (virtual entry/exit) teach nothing. */
static void learn(SimState *s, int task, int core)
{
    const TaskState *t = &s->ts[task];
    if (s->ema != NULL && t->est > 0.0) {
        double *r = &s->ema[type_kind(s, task, core)];
        *r += s->ema_lambda * (t->dur / t->est - *r);
    }
}

static int handle_finish(SimState *s, const Event *ev, FILE *log)
{
    SCHED_CHECK(!(ev->time < s->now));
    s->now = ev->time;
    TaskState *t = &s->ts[ev->task];
    SCHED_CHECK(t->state == TS_RUNNING);
    int core = t->core;
    t->state = TS_DONE;
    s->cores[core].busy = 0;
    s->cores[core].running = -1;
    s->cores[core].free_at = s->now;
    s->n_idle++;
    s->n_done++;
    learn(s, ev->task, core);

    int rc = SCHED_OK;
    if (log != NULL) {
        rc = log_ok(
            fprintf(log, "t=" SCHED_TFMT " FINISH task=%d core=%d\n", s->now, ev->task, core));
    }
    const Policy *pol = s->pol;
    if (rc == SCHED_OK && pol->on_finish != NULL) {
        pol->on_finish(s, ev->task, core, t->act_finish - t->act_start, pol->ctx);
    }
    const Dag *d = s->dag;
    for (int k = d->succ_off[ev->task]; rc == SCHED_OK && k < d->succ_off[ev->task + 1]; k++) {
        TaskState *c = &s->ts[d->succ[k]];
        if (--c->remaining == 0) {
            rc = make_ready(s, d->succ[k]);
        }
    }
    return rc;
}

static int handle_event(SimState *s, const Event *ev, FILE *log)
{
    if (ev->type == EV_RELEASE) {
        SCHED_CHECK(!(ev->time < s->now) && s->ts[ev->task].state == TS_READY);
        s->now = ev->time;
        return release_task(s, ev->task);
    }
    return handle_finish(s, ev, log);
}

/* G5 invariants: ready <= dispatch <= start <= finish, data_ready <= start, and
 * per core the waiting plus computing time fits in the makespan. Every task adds
 * a few rounding errors to that sum, so the tolerance grows with their number. */
static void check_timelines(const SimState *s, double makespan)
{
#ifdef SCHED_CHECKS
    for (int i = 0; i < s->dag->v; i++) {
        const TaskState *t = &s->ts[i];
        SCHED_CHECK(!(t->t_dispatch < t->t_ready) && !(t->act_start < t->t_dispatch));
        SCHED_CHECK(!(t->act_finish < t->act_start) && !(t->act_start < t->t_data_ready));
    }
    for (int j = 0; j < s->n_cores; j++) {
        const Core *c = &s->cores[j];
        SCHED_CHECK(!(c->wait_time < 0.0) && !(c->busy_time < 0.0));
        double tol = 1e-12 + 4.0 * DBL_EPSILON * (double)s->core_dispatched[j];
        SCHED_CHECK(!(c->wait_time + c->busy_time > makespan * (1.0 + tol)));
    }
#else
    (void)s;
    (void)makespan;
#endif
}

/* ---------- entry point ---------- */

/* LFT = D * ratio rounds differently from summed finish times, so a task that is
 * exactly on time needs a tolerance; both errors scale with the whole schedule. */
static int is_late(double finish, double lft, double makespan)
{
    return lft + 1e-9 * makespan < finish;
}

static void fill_result(const SimState *s, double sched_ns, Result *out)
{
    const Dag *d = s->dag;
    double makespan = 0.0;
    int miss = 0;
    for (int i = 0; i < d->v; i++) {
        double f = s->ts[i].act_finish;
        if (makespan < f) {
            makespan = f;
        }
    }
    for (int i = 0; d->deadline != NULL && i < d->v; i++) {
        miss += is_late(s->ts[i].act_finish, d->deadline[i], makespan);
    }
    out->makespan = makespan;
    out->energy = s->energy;
    out->sched_time_us = sched_ns / 1e3;
    out->migrations = s->migrations;
    out->deadline_miss = miss;
}

/* The core draws idle power whenever it is not computing, waiting for data included. */
static double idle_energy(const SimState *s, int core, double makespan)
{
    if (s->idle_power == NULL) {
        return (double)NAN;
    }
    const double time = makespan - s->cores[core].busy_time;
    return time > 0.0 ? s->idle_power[core] * time : 0.0; /* never negative */
}

static double total_idle_energy(const SimState *s, double makespan)
{
    double sum = 0.0;
    for (int j = 0; j < s->n_cores; j++) {
        sum += idle_energy(s, j, makespan);
    }
    return sum;
}

static void trace_tasks(const SimState *s, double makespan, RunTrace *tr)
{
    const Dag *d = s->dag;
    tr->task_miss = -1;
    tr->dag_miss = -1;
    for (int i = 0; i < d->v; i++) {
        const TaskState *t = &s->ts[i];
        /* Transfers are recomputed below; they must give the times the run used. */
        SCHED_CHECK(!(sim_data_ready(s, i, t->core) < t->t_data_ready) &&
                    !(t->t_data_ready < sim_data_ready(s, i, t->core)));
        TaskTrace *o = &tr->tasks[i];
        o->ready = t->t_ready;
        o->dispatch = t->t_dispatch;
        o->data_ready = t->t_data_ready;
        o->start = t->act_start;
        o->finish = t->act_finish;
        o->est = t->est;
        o->est_ema = t->est_ema;
        o->bias = t->bias;
        o->energy = t->energy;
        o->core = t->core;
        tr->cores[t->core].n_tasks++;
        if (d->deadline == NULL || !isfinite(d->deadline[i])) {
            o->lft = (double)INFINITY;
            o->miss = -1;
            continue;
        }
        o->lft = d->deadline[i];
        o->miss = is_late(o->finish, o->lft, makespan);
        tr->task_miss = (tr->task_miss < 0 ? 0 : tr->task_miss) + o->miss;
        if (d->succ_off[i] == d->succ_off[i + 1] && tr->dag_miss < o->miss) {
            tr->dag_miss = o->miss;
        }
    }
}

/* One record per edge in succ order; needs tr->tasks. */
static void trace_transfers(const SimState *s, RunTrace *tr)
{
    const Dag *d = s->dag;
    int n_cross = 0;
    for (int u = 0; u < d->v; u++) {
        for (int k = d->succ_off[u]; k < d->succ_off[u + 1]; k++) {
            TransferTrace *o = &tr->transfers[k];
            o->src = u;
            o->dst = d->succ[k];
            o->src_core = tr->tasks[u].core;
            o->dst_core = tr->tasks[o->dst].core;
            o->bytes = d->edge_data != NULL ? d->edge_data[k] : 0.0;
            o->start = tr->tasks[u].finish;
            o->arrive = o->start;
            if (o->src_core != o->dst_core) {
                o->arrive += comm_time(o->src_core, o->dst_core, o->bytes);
                tr->transfer_volume += o->bytes;
                n_cross++;
            }
        }
    }
    SCHED_CHECK(n_cross == s->migrations);
    (void)n_cross;
}

static void fill_trace(const SimState *s, double makespan, RunTrace *tr)
{
    for (int j = 0; j < s->n_cores; j++) {
        const Core *c = &s->cores[j];
        CoreTrace *o = &tr->cores[j];
        double idle = makespan - c->busy_time - c->wait_time;
        o->is_perf = sim_core_is_perf(s, j);
        o->busy = c->busy_time;
        o->wait = c->wait_time;
        o->idle = idle > 0.0 ? idle : 0.0; /* rounding can leave a tiny negative rest */
        o->energy = c->energy;
        o->energy_idle = idle_energy(s, j, makespan);
    }
    tr->energy_idle = total_idle_energy(s, makespan);
    trace_tasks(s, makespan, tr);
    trace_transfers(s, tr);
}

int run(const Config *cfg, Result *out, FILE *event_log)
{
    return run_traced(cfg, out, event_log, NULL);
}

int run_traced(const Config *cfg, Result *out, FILE *event_log, RunTrace *trace)
{
    return run_with(cfg, NULL, out, event_log, trace);
}

int run_with(const Config *cfg, const RunOptions *opts, Result *out, FILE *event_log,
             RunTrace *trace)
{
    if (trace != NULL) {
        memset(trace, 0, sizeof *trace);
    }
    if (cfg == NULL || out == NULL || cfg->dag == NULL) {
        return SCHED_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    int rc = validate(cfg);
    if (rc == SCHED_OK && opts != NULL) {
        rc = validate_options(cfg, opts);
    }
    if (rc != SCHED_OK) {
        return rc;
    }
    SimState *s = NULL;
    rc = sim_create(cfg, opts, &s);
    if (rc != SCHED_OK) {
        return rc;
    }
    if (trace != NULL) {
        rc = run_trace_alloc(trace, cfg->dag->v, s->n_cores, cfg->dag->e);
    }

    double sched_ns = 0.0;
    for (int i = 0; rc == SCHED_OK && i < cfg->dag->v; i++) {
        if (s->ts[i].remaining == 0) {
            rc = make_ready(s, i);
        }
    }

    /* SCHED_MAIN_LOOP_BEGIN — no dynamic allocation between these markers
     * (enforced by scripts/ci/check_no_malloc_in_loop.sh). */
    if (rc == SCHED_OK) {
        rc = decide_and_log(s, event_log, &sched_ns);
    }
    while (rc == SCHED_OK && heap_len(&s->events) > 0) {
        Event ev;
        if (heap_pop(&s->events, &ev) != HEAP_OK) {
            rc = SCHED_ERR_VALUE;
            break;
        }
        rc = handle_event(s, &ev, event_log);
        /* G4: drain every event at this same timestamp before deciding. */
        Event next;
        while (rc == SCHED_OK && heap_peek(&s->events, &next) == HEAP_OK &&
               !(ev.time < next.time) && !(next.time < ev.time)) {
            rc = heap_pop(&s->events, &ev) == HEAP_OK ? handle_event(s, &ev, event_log)
                                                      : SCHED_ERR_VALUE;
        }
        if (rc == SCHED_OK) {
            rc = decide_and_log(s, event_log, &sched_ns);
        }
    }
    /* SCHED_MAIN_LOOP_END */

    if (rc == SCHED_OK && s->n_done < cfg->dag->v) {
        rc = SCHED_ERR_DEADLOCK;
    }
    /* A buffered stream reports a full disk only when it is flushed. */
    if (rc == SCHED_OK && event_log != NULL && (fflush(event_log) != 0 || ferror(event_log))) {
        rc = SCHED_ERR_IO;
    }
    if (rc == SCHED_OK) {
        SCHED_CHECK(heap_len(&s->ready) == 0 && s->n_idle == s->n_cores);
        fill_result(s, sched_ns, out);
        check_timelines(s, out->makespan);
        if (isinf(total_idle_energy(s, out->makespan))) {
            rc = SCHED_ERR_VALUE; /* with or without a trace, like any other overflow */
        }
    }
    if (rc != SCHED_OK) {
        memset(out, 0, sizeof *out);
        run_trace_free(trace);
    } else if (trace != NULL) {
        fill_trace(s, out->makespan, trace);
    }
    sim_destroy(s);
    return rc;
}
