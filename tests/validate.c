/* validate.c — see validate.h. */
#include "validate.h"

#include "noise.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_PRINTED = 5 };

typedef struct {
    const Config *cfg;
    const RunOptions *opts;
    const Dag *d;
    const RunTrace *tr;
    const Result *r;
    int nc;
    double makespan; /* recomputed */
    double *noise;   /* [v] */
    int *order;      /* [v] scratch */
    double *arrive;  /* [v] scratch */
    double *best;    /* [v] smallest actual time over the cores */
    int bad;
} Ctx;

static void expect(Ctx *c, int ok, const char *rule, int id)
{
    if (!ok && c->bad++ < MAX_PRINTED) {
        (void)fprintf(stderr, "  schedule rule broken: %s (id %d)\n", rule, id);
    }
}

static int same(double a, double b)
{
    return !(a < b) && !(b < a) && !isnan(a) && !isnan(b);
}

/* For sums that are added up in a different order here. */
static int near(const Ctx *c, double a, double b)
{
    return fabs(a - b) <= 1e-9 * (fabs(a) + fabs(b) + c->makespan);
}

static double max2(double a, double b)
{
    return a < b ? b : a;
}

static int slot(const Ctx *c, int task, int core)
{
    const int type = c->d->task_type != NULL ? c->d->task_type[task] : 0;
    return type * c->nc + core;
}

/* EMA: one ratio per task type for the P-cores, one for the E-cores. */
static int ema_slot(const Ctx *c, int task, int core)
{
    const int type = c->d->task_type != NULL ? c->d->task_type[task] : 0;
    return 2 * type + (core >= c->cfg->n_p);
}

static double bias_of(const Ctx *c, int task, int core)
{
    return c->opts != NULL && c->opts->bias != NULL ? c->opts->bias[slot(c, task, core)] : 1.0;
}

static double actual(const Ctx *c, int task, int core)
{
    const double est = est_time(task, core);
    return est * bias_of(c, task, core) * c->noise[task];
}

/* ---- sorting task ids; qsort has no context argument ---- */
static const TaskTrace *sort_tasks;

static int cmp(double a, double b)
{
    return (b < a) - (a < b);
}

static int by_core(const void *pa, const void *pb)
{
    const TaskTrace *a = &sort_tasks[*(const int *)pa];
    const TaskTrace *b = &sort_tasks[*(const int *)pb];
    int k = (a->core > b->core) - (a->core < b->core);
    k = k != 0 ? k : cmp(a->dispatch, b->dispatch);
    return k != 0 ? k : cmp(a->finish, b->finish); /* a zero-length task goes first */
}

static int by_finish(const void *pa, const void *pb)
{
    const int a = *(const int *)pa;
    const int b = *(const int *)pb;
    const int k = cmp(sort_tasks[a].finish, sort_tasks[b].finish);
    return k != 0 ? k : (a > b) - (a < b); /* the engine's event order */
}

static int by_dispatch(const void *pa, const void *pb)
{
    return cmp(sort_tasks[*(const int *)pa].dispatch, sort_tasks[*(const int *)pb].dispatch);
}

static void sort_ids(const Ctx *c, int *ids, int (*less)(const void *, const void *))
{
    for (int i = 0; i < c->d->v; i++) {
        ids[i] = i;
    }
    sort_tasks = c->tr->tasks;
    qsort(ids, (size_t)c->d->v, sizeof *ids, less);
}

/* ---- rules ---- */

/* Arrival of the input data: every edge once, both in the transfer list and here. */
static void check_edges(Ctx *c)
{
    const Dag *d = c->d;
    const TaskTrace *t = c->tr->tasks;
    double *ready = c->best; /* scratch until min_times() */
    double volume = 0;
    int cross = 0;
    for (int i = 0; i < d->v; i++) {
        ready[i] = 0;
        c->arrive[i] = 0;
    }
    for (int u = 0; u < d->v; u++) {
        for (int k = d->succ_off[u]; k < d->succ_off[u + 1]; k++) {
            const int w = d->succ[k];
            const double bytes = d->edge_data != NULL ? d->edge_data[k] : 0.0;
            double at = t[u].finish;
            if (t[u].core != t[w].core) {
                at += comm_time(t[u].core, t[w].core, bytes);
                volume += bytes;
                cross++;
            }
            ready[w] = max2(ready[w], t[u].finish);
            c->arrive[w] = max2(c->arrive[w], at);
            const TransferTrace *x = &c->tr->transfers[k];
            expect(c, x->src == u && x->dst == w, "transfer names its edge", k);
            expect(c, x->src_core == t[u].core && x->dst_core == t[w].core, "transfer cores", k);
            expect(c, same(x->bytes, bytes) && same(x->start, t[u].finish) && same(x->arrive, at),
                   "transfer times", k);
        }
    }
    for (int i = 0; i < d->v; i++) {
        expect(c, same(t[i].ready, ready[i]), "ready = last predecessor's finish", i);
        expect(c, same(t[i].data_ready, c->arrive[i]), "data_ready = last arrival", i);
    }
    expect(c, near(c, c->tr->transfer_volume, volume), "transfer volume", 0);
    expect(c, c->r->migrations == cross, "cross-core edges", 0);
}

static void check_tasks(Ctx *c)
{
    const Dag *d = c->d;
    int task_miss = -1;
    int dag_miss = -1;
    double total = 0;
    for (int i = 0; i < d->v; i++) {
        const TaskTrace *t = &c->tr->tasks[i];
        const double dur = actual(c, i, t->core);
        const double finish = t->start + dur;
        expect(c, !(t->dispatch < t->ready), "dispatched only when ready", i);
        expect(c, same(t->start, max2(t->dispatch, t->data_ready)), "start = max(dispatch, data)",
               i);
        expect(c, same(t->finish, finish), "finish = start + est * bias * noise", i);
        expect(c, same(t->est, est_time(i, t->core)), "est = est_time", i);
        expect(c, same(t->bias, bias_of(c, i, t->core)), "bias", i);
        expect(c, same(t->energy, energy(i, t->core, dur)), "energy of the computing part", i);
        total += t->energy;

        const double lft = d->deadline != NULL ? d->deadline[i] : (double)INFINITY;
        const int miss = isinf(lft) ? -1 : t->finish > lft + 1e-9 * c->makespan;
        expect(c, same(t->lft, lft) && t->miss == miss, "deadline miss", i);
        if (miss >= 0) {
            task_miss = (task_miss < 0 ? 0 : task_miss) + miss;
            if (d->succ_off[i] == d->succ_off[i + 1] && dag_miss < miss) {
                dag_miss = miss;
            }
        }
    }
    expect(c, near(c, c->r->energy, total), "total energy", 0);
    expect(c, c->tr->task_miss == task_miss && c->tr->dag_miss == dag_miss, "miss totals", 0);
    expect(c, c->r->deadline_miss == (task_miss < 0 ? 0 : task_miss), "Result.deadline_miss", 0);
}

/* A core is reserved from dispatch to finish and never for two tasks at once. */
static void check_cores(Ctx *c)
{
    const TaskTrace *t = c->tr->tasks;
    const double *power = c->opts != NULL ? c->opts->idle_power : NULL;
    double total = 0;
    int k = 0;
    sort_ids(c, c->order, by_core);
    for (int j = 0; j < c->nc; j++) {
        const CoreTrace *o = &c->tr->cores[j];
        double busy = 0;
        double wait = 0;
        double idle = 0;
        double en = 0;
        double last = 0;
        int n = 0;
        for (; k < c->d->v && t[c->order[k]].core == j; k++, n++) {
            const TaskTrace *x = &t[c->order[k]];
            expect(c, !(x->dispatch < last), "no overlap on a core", c->order[k]);
            busy += x->finish - x->start;
            wait += x->start - x->dispatch;
            idle += x->dispatch - last;
            en += x->energy;
            last = x->finish;
        }
        idle += c->makespan - last;
        expect(c, o->n_tasks == n && o->is_perf == (j < c->cfg->n_p), "core row", j);
        expect(c, near(c, o->busy, busy) && near(c, o->wait, wait), "busy and wait sums", j);
        expect(c, near(c, o->idle, idle) && near(c, o->energy, en), "idle and energy sums", j);
        const double en_idle = power != NULL ? power[j] * (wait + idle) : (double)NAN;
        expect(c, power != NULL ? near(c, o->energy_idle, en_idle) : isnan(o->energy_idle),
               "idle energy = idle power * (wait + idle)", j);
        total += en_idle;
    }
    expect(c, power != NULL ? near(c, c->tr->energy_idle, total) : isnan(c->tr->energy_idle),
           "total idle energy", 0);
}

/* A table run waits for nothing else: each task goes as soon as it is ready, the task
 * before it on its core is done and its not_before has come. */
static void check_table(Ctx *c)
{
    const StaticSchedule *t = c->cfg->table;
    const double *limit = c->opts != NULL ? c->opts->not_before : NULL;
    for (int j = 0; j < c->nc; j++) {
        double last = 0;
        for (int k = t->core_off[j]; k < t->core_off[j + 1]; k++) {
            const int i = t->seq[k];
            const TaskTrace *x = &c->tr->tasks[i];
            const double from = max2(max2(x->ready, last), limit != NULL ? limit[i] : 0);
            expect(c, x->core == j, "table: core", i);
            expect(c, same(x->dispatch, from), "table: dispatch as early as allowed", i);
            last = x->finish;
        }
    }
}

/* While a task is ready but not dispatched, every core must be reserved. */
static void check_no_wait(Ctx *c) /* needs c->order from check_cores() */
{
    const TaskTrace *t = c->tr->tasks;
    int k = 0;
    for (int j = 0; j < c->nc; j++) {
        double from = 0;
        int more = 1;
        while (more) { /* every idle gap [from, to) of core j */
            more = k < c->d->v && t[c->order[k]].core == j;
            const double to = more ? t[c->order[k]].dispatch : (double)INFINITY;
            for (int i = 0; from < to && i < c->d->v; i++) {
                expect(c, !(max2(from, t[i].ready) < fmin(to, t[i].dispatch)),
                       "no idle core while a task is ready", i);
            }
            if (more) {
                from = t[c->order[k++]].finish;
            }
        }
    }
}

/* The estimate at dispatch: the EMA ratio after every task finished by then. */
static void check_ema(Ctx *c)
{
    const TaskTrace *t = c->tr->tasks;
    const double lambda = c->opts != NULL ? c->opts->ema_lambda : 0.0;
    const int types = c->opts != NULL && c->opts->n_types > 0 ? c->opts->n_types : 1;
    double *ratio = malloc((size_t)types * 2 * sizeof *ratio); /* P and E, see ema_slot() */
    int *fin = malloc((size_t)c->d->v * sizeof *fin);
    expect(c, ratio != NULL && fin != NULL, "out of memory in the validator", 0);
    if (ratio != NULL && fin != NULL) {
        for (int k = 0; k < types; k++) {
            ratio[(size_t)k * 2] = 1.0;
            ratio[(size_t)k * 2 + 1] = 1.0;
        }
        sort_ids(c, fin, by_finish);
        sort_ids(c, c->order, by_dispatch);
        int f = 0;
        for (int k = 0; k < c->d->v; k++) {
            const int i = c->order[k];
            for (; f < c->d->v && !(t[i].dispatch < t[fin[f]].finish); f++) {
                const int x = fin[f];
                if (lambda > 0.0 && t[x].est > 0.0) {
                    double *r = &ratio[ema_slot(c, x, t[x].core)];
                    *r += lambda * (actual(c, x, t[x].core) / t[x].est - *r);
                }
            }
            const double r = lambda > 0.0 ? ratio[ema_slot(c, i, t[i].core)] : 1.0;
            expect(c, fabs(t[i].est_ema - t[i].est * r) <= 1e-12 * t[i].est_ema,
                   "estimate at dispatch", i);
        }
    }
    free(ratio);
    free(fin);
}

/* makespan >= longest path and >= total work / cores, every task at its actual time
 * on its fastest core. With sigma = 0 and no bias: CP_MIN and sum(min w) / cores. */
static void check_bounds(Ctx *c)
{
    const Dag *d = c->d;
    double work = 0;
    double path = 0;
    for (int i = 0; i < d->v; i++) {
        c->best[i] = actual(c, i, 0);
        for (int j = 1; j < c->nc; j++) {
            c->best[i] = fmin(c->best[i], actual(c, i, j));
        }
        work += c->best[i];
        c->arrive[i] = 0; /* longest path to the start of i */
        c->order[i] = d->pred_off[i + 1] - d->pred_off[i];
    }
    /* Kahn's algorithm, the queue at the front of `queue`. */
    int *queue = malloc((size_t)d->v * sizeof *queue);
    expect(c, queue != NULL, "out of memory in the validator", 0);
    int n = 0;
    for (int i = 0; queue != NULL && i < d->v; i++) {
        if (c->order[i] == 0) {
            queue[n++] = i;
        }
    }
    for (int q = 0; q < n; q++) {
        const int u = queue[q];
        const double end = c->arrive[u] + c->best[u];
        path = max2(path, end);
        for (int k = d->succ_off[u]; k < d->succ_off[u + 1]; k++) {
            c->arrive[d->succ[k]] = max2(c->arrive[d->succ[k]], end);
            if (--c->order[d->succ[k]] == 0) {
                queue[n++] = d->succ[k];
            }
        }
    }
    free(queue);
    const double slack = 1 + 1e-9;
    expect(c, n == d->v, "every task on a path", n);
    expect(c, c->makespan * slack >= path, "makespan >= critical path", 0);
    expect(c, c->makespan * slack >= work / c->nc, "makespan >= work / cores", 0);
}

int validate_run(const Config *cfg, const RunOptions *opts, const Result *r, const RunTrace *tr,
                 int flags)
{
    Ctx c = {.cfg = cfg, .opts = opts, .d = cfg->dag, .tr = tr, .r = r, .nc = cfg->n_p + cfg->n_e};
    const int v = cfg->dag->v;
    expect(&c, tr->v == v && tr->e == cfg->dag->e && tr->n_cores == c.nc, "trace sizes", 0);
    for (int i = 0; c.bad == 0 && i < v; i++) {
        const TaskTrace *t = &tr->tasks[i];
        expect(&c, t->core >= 0 && t->core < c.nc, "every task ran on a core", i);
        expect(&c, isfinite(t->dispatch) && isfinite(t->finish), "finite times", i);
        c.makespan = max2(c.makespan, t->finish);
    }
    if (c.bad != 0) {
        return c.bad;
    }
    c.noise = malloc((size_t)v * sizeof *c.noise);
    c.order = malloc((size_t)v * sizeof *c.order);
    c.arrive = malloc((size_t)v * sizeof *c.arrive);
    c.best = malloc((size_t)v * sizeof *c.best);
    if (c.noise == NULL || c.order == NULL || c.arrive == NULL || c.best == NULL ||
        noise_build(cfg->seed, cfg->sigma, (size_t)v, c.noise) != NOISE_OK) {
        expect(&c, 0, "validator could not start", 0);
    } else {
        expect(&c, same(r->makespan, c.makespan), "makespan = last finish", 0);
        check_edges(&c);
        check_tasks(&c);
        check_cores(&c);
        if (cfg->table != NULL) {
            check_table(&c);
        }
        if ((flags & VALIDATE_NO_WAIT) != 0) {
            check_no_wait(&c);
        }
        check_ema(&c);
        check_bounds(&c);
    }
    free(c.noise);
    free(c.order);
    free(c.arrive);
    free(c.best);
    return c.bad;
}
