/*
 * prop_sched.c — properties that must hold for every graph and every policy, on
 * random DAGs from fixed seeds:
 *   valid        the schedule follows the rules (validate.c), makespan bounds included
 *   replay       the run repeated as a static table is not slower; the same if the
 *                policy never waits. With not_before = the original starts, the
 *                original times come back exactly
 *   no foresight a task's real duration changes nothing before the task finishes
 *   same graph   redundant edges and new task numbers do not change the schedule
 *   decisions    round-robin and EFT ask the policy exactly once per task
 *   accessors    a policy sees a task's finish time only after the finish
 * Besides the built-in policies, two odd ones that a user could write: `stubborn` names
 * one core per task even while that core is busy, `defer` never names any.
 *
 * Deliberately absent, because they are FALSE for list scheduling (Graham's
 * anomalies): more cores, shorter tasks, fewer edges or free communication never
 * make the makespan longer.
 *
 * Usage: prop_sched            the properties on N_GRAPHS small graphs
 *        prop_sched large <v>  only `valid`, on two graphs of v tasks
 *        prop_sched tolerance  100000 tasks, where the engine's own invariants need a
 *                              tolerance that grows with the number of tasks
 *        prop_sched dump       results in %a, to compare two compilers
 */
#include "noise.h"
#include "sched_cost.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "sched_trace.h"
#include "validate.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { N_GRAPHS = 200, MAX_SMALL = 40, N_TYPES = 3, MAX_CORES = 8 };

typedef struct {
    int v, e, nc;
    int latency;    /* 1: a transfer costs extra time unless it is empty */
    int whole;      /* times and bytes are whole numbers, so sums have no rounding */
    double *w;      /* [v * nc] est_time */
    int *from, *to; /* [e] edge list, input of finish_graph() */
    double *size;   /* [e] bytes, aligned with the edge list */
    int *succ_off, *succ, *pred_off, *pred;
    double *bytes; /* aligned with succ */
    int *type;
    double *deadline, *rank;
    Dag dag;
} Graph;

static const Graph *cur; /* what B's functions answer for */

/* ---- B test doubles ---- */
double est_time(int task, int core)
{
    return cur->w[task * cur->nc + core];
}
double actual_time(int task, int core)
{
    return est_time(task, core);
}
double energy(int task, int core, double dur)
{
    (void)task;
    return dur * (core == 0 ? 3.0 : 1.0);
}
/* Nothing to send costs nothing: with a latency here a redundant empty edge could
 * delay a task, and `same graph` would not hold. */
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core || !(bytes > 0.0) ? 0.0 : (double)cur->latency + bytes;
}
double cost(const SimState *s, int task, int core)
{
    return sim_eft(s, task, core);
}
void ema_update(int task, int core, double actual)
{
    (void)task;
    (void)core;
    (void)actual;
}

/* ---- reporting ---- */
static int failures;
static char where[96]; /* graph and policy of the current check */

static void check(int ok, const char *what)
{
    if (!ok && ++failures <= 20) {
        (void)fprintf(stderr, "FAILED: %s [%s]\n", what, where);
    }
}

static void *must(void *p)
{
    if (p == NULL) {
        (void)fprintf(stderr, "prop_sched: out of memory\n");
        abort();
    }
    return p;
}

static int same(double a, double b)
{
    return !(a < b) && !(b < a);
}

/* ---- graphs ---- */
static int pick(Rng *r, int n) /* 0 .. n-1 */
{
    return (int)(rng_next(r) % (uint64_t)n);
}

static Graph new_graph(int v, int max_e, int nc)
{
    Graph g = {.v = v, .nc = nc};
    g.w = must(calloc((size_t)v * (size_t)nc, sizeof *g.w));
    g.from = must(calloc((size_t)max_e + 1, sizeof *g.from));
    g.to = must(calloc((size_t)max_e + 1, sizeof *g.to));
    g.size = must(calloc((size_t)max_e + 1, sizeof *g.size));
    g.type = must(calloc((size_t)v, sizeof *g.type));
    g.deadline = must(calloc((size_t)v, sizeof *g.deadline));
    g.rank = must(calloc((size_t)v, sizeof *g.rank));
    return g;
}

static void free_graph(Graph *g)
{
    free(g->w);
    free(g->from);
    free(g->to);
    free(g->size);
    free(g->succ_off);
    free(g->succ);
    free(g->pred_off);
    free(g->pred);
    free(g->bytes);
    free(g->type);
    free(g->deadline);
    free(g->rank);
}

static void add_edge(Graph *g, int u, int w, double bytes)
{
    g->from[g->e] = u;
    g->to[g->e] = w;
    g->size[g->e++] = bytes;
}

/* CSR in both directions; edges of one task keep their order in the list. */
static void finish_graph(Graph *g)
{
    const size_t n = (size_t)g->v + 1;
    const size_t m = (size_t)g->e + 1;
    g->succ_off = must(calloc(n, sizeof *g->succ_off));
    g->pred_off = must(calloc(n, sizeof *g->pred_off));
    g->succ = must(calloc(m, sizeof *g->succ));
    g->pred = must(calloc(m, sizeof *g->pred));
    g->bytes = must(calloc(m, sizeof *g->bytes));
    int *at = must(calloc(n * 2, sizeof *at));
    for (int k = 0; k < g->e; k++) {
        g->succ_off[g->from[k] + 1]++;
        g->pred_off[g->to[k] + 1]++;
    }
    for (int i = 0; i < g->v; i++) {
        g->succ_off[i + 1] += g->succ_off[i];
        g->pred_off[i + 1] += g->pred_off[i];
        at[i] = g->succ_off[i];
        at[(int)n + i] = g->pred_off[i];
    }
    for (int k = 0; k < g->e; k++) {
        const int s = at[g->from[k]]++;
        g->succ[s] = g->to[k];
        g->bytes[s] = g->size[k];
        g->pred[at[(int)n + g->to[k]]++] = g->from[k];
    }
    free(at);
    g->dag = (Dag){g->v,    g->e,     g->succ_off, g->succ,     g->pred_off,
                   g->pred, g->bytes, g->type,     g->deadline, g->rank};
}

/* rank_u with plain means. Only for graphs whose edges go from smaller to larger ids. */
static void set_ranks(Graph *g)
{
    for (int u = g->v - 1; u >= 0; u--) {
        double tail = 0;
        for (int k = g->succ_off[u]; k < g->succ_off[u + 1]; k++) {
            tail = fmax(tail, g->bytes[k] + g->rank[g->succ[k]]);
        }
        double sum = 0;
        for (int j = 0; j < g->nc; j++) {
            sum += g->w[u * g->nc + j];
        }
        g->rank[u] = sum / g->nc + tail;
    }
}

static void set_costs(Graph *g, Rng *r, int free_percent)
{
    for (int i = 0; i < g->v; i++) {
        const int is_free = pick(r, 100) < free_percent; /* like virtual entry and exit tasks */
        const double base = g->whole ? 1 + pick(r, 20) : 20 * rng_uniform_pos(r);
        for (int j = 0; j < g->nc; j++) {
            /* Later cores are slower, by a factor that depends on the task. */
            const double extra =
                g->whole ? pick(r, 3 * j + 1) : 0.5 * j * base * rng_uniform_pos(r);
            g->w[i * g->nc + j] = is_free ? 0.0 : base + extra;
        }
        g->type[i] = pick(r, N_TYPES);
        g->deadline[i] = pick(r, 4) == 0 ? (double)INFINITY : (double)(10 + pick(r, 150));
    }
}

static double some_bytes(const Graph *g, Rng *r)
{
    if (pick(r, 5) == 0) {
        return 0;
    }
    return g->whole ? 1 + pick(r, 15) : 15 * rng_uniform_pos(r);
}

static Graph small_graph(int id)
{
    Rng r;
    rng_seed(&r, 0x5eed0000U + (uint64_t)id);
    const int v = 1 + pick(&r, MAX_SMALL);
    Graph g = new_graph(v, v * v / 2, 1 + pick(&r, 5));
    g.latency = id % 2;
    g.whole = id % 4 < 2;
    const int percent = 2 + pick(&r, 30); /* the denser graphs have in-degrees above 10 */
    for (int u = 0; u < v; u++) {
        for (int w = u + 1; w < v; w++) {
            if (pick(&r, 100) < percent) {
                add_edge(&g, u, w, some_bytes(&g, &r));
            }
        }
    }
    set_costs(&g, &r, id % 3 == 0 ? 30 : 0);
    finish_graph(&g);
    set_ranks(&g);
    return g;
}

/* ---- running one case ---- */
enum {
    RR,
    EFT,
    WEIGHTED,
    PEFT,
    EFT_WAIT,
    PEFT_WAIT,
    WEIGHTED_WAIT,
    STUBBORN,
    DEFER,
    N_POLICIES,
    FIRST_WAITING = EFT_WAIT
};

static PeftOct cur_oct; /* of `cur`, for the two PEFT policies only */

static const CostParams idle_only = {0.5, 0.7, 1, 0, NULL};
static const CostParams may_wait = {0.5, 0.7, 1, 1, NULL};

static int stubborn_select(const SimState *s, int task, void *ctx)
{
    (void)ctx;
    return task % sim_n_cores(s);
}

static int defer_select(const SimState *s, int task, void *ctx)
{
    (void)s;
    (void)task;
    (void)ctx;
    return -1;
}

static Policy policy(int p)
{
    Policy odd = sched_policy_eft; /* priority rank_u */
    switch (p) {
    case RR:
        return sched_policy_rr;
    case EFT:
        return sched_policy_eft;
    case EFT_WAIT:
        return sched_policy_eft_wait;
    case PEFT:
    case PEFT_WAIT:
        return sched_policy_peft(&cur_oct, p == PEFT_WAIT);
    case STUBBORN:
        odd.name = "stubborn";
        odd.select_core = stubborn_select;
        return odd;
    case DEFER:
        odd.name = "defer";
        odd.select_core = defer_select;
        return odd;
    default:
        return sched_policy_weighted(p == WEIGHTED ? &idle_only : &may_wait);
    }
}

/* [type * nc + core]; the last type is used by check_no_foresight() only */
typedef struct {
    double bias[(N_TYPES + 1) * MAX_CORES];
    double idle_power[MAX_CORES];
    RunOptions opts;
} Options;

static void set_options(Options *o, int id, int nc)
{
    Rng r;
    rng_seed(&r, 0xb1a50000U + (uint64_t)id);
    for (int k = 0; k < (N_TYPES + 1) * nc; k++) {
        o->bias[k] = 0.5 * (1 + pick(&r, 4));
    }
    for (int j = 0; j < nc; j++) {
        o->idle_power[j] = 0.1 * pick(&r, 4); /* 0 included */
    }
    o->opts = (RunOptions){id % 4 >= 2 ? 0.3 : 0.0, id % 4 % 2 == 1 ? o->bias : NULL, N_TYPES + 1,
                           NULL, id % 3 != 0 ? o->idle_power : NULL};
}

static int run_order[1 << 20];       /* tasks in the order they finished */
static double run_finish[MAX_SMALL]; /* small graphs: when a task finished; < 0 = not yet */
static int run_len;
static int run_calls;
static int (*inner_select)(const SimState *, int, void *);

static void record_finish(const SimState *s, int task, int core, double dur, void *ctx)
{
    (void)dur;
    (void)ctx;
    run_order[run_len++] = task;
    if (cur->v <= MAX_SMALL) {
        run_finish[task] = sim_now(s);
        check(sim_task_core(s, task) == core, "sim_task_core after the finish");
    }
}

/* What a policy may know when it is asked about `asked`. */
static void check_accessors(const SimState *s, int asked)
{
    for (int i = 0; i < cur->v; i++) {
        const int done = !(run_finish[i] < 0);
        int open = i == asked; /* certainly not dispatched yet */
        for (int k = cur->pred_off[i]; k < cur->pred_off[i + 1]; k++) {
            open |= run_finish[cur->pred[k]] < 0;
        }
        check(same(sim_task_finish(s, i), done ? run_finish[i] : (double)INFINITY),
              "sim_task_finish is unknown until the finish");
        check(!open || sim_task_core(s, i) == -1, "sim_task_core is -1 until dispatched");
    }
}

static int counted_select(const SimState *s, int task, void *ctx)
{
    run_calls++;
    if (cur->v <= MAX_SMALL) {
        check_accessors(s, task);
    }
    return inner_select(s, task, ctx);
}

/* Runs graph g and validates the schedule; the caller frees *tr. */
static int run_case(const Graph *g, int p, const Config *base, const RunOptions *opts, Result *r,
                    RunTrace *tr)
{
    Config cfg = *base;
    Policy pol = policy(p);
    pol.on_finish = record_finish;
    if (p != WEIGHTED && p != WEIGHTED_WAIT) { /* those two must not be wrapped */
        inner_select = pol.select_core;
        pol.select_core = counted_select;
    }
    cfg.dag = &g->dag;
    if (cfg.table == NULL) {
        cfg.policy = &pol;
    }
    cur = g;
    run_len = 0;
    run_calls = 0;
    for (int i = 0; i < MAX_SMALL; i++) {
        run_finish[i] = -1;
    }
    if (p == PEFT || p == PEFT_WAIT) {
        check(sched_peft_oct_build(&g->dag, g->nc, &cur_oct) == SCHED_OK, "OCT is built");
    }
    const int rc = run_with(&cfg, opts, r, NULL, tr);
    sched_peft_oct_free(&cur_oct);
    check(rc == SCHED_OK, "run succeeds");
    if (rc != SCHED_OK) {
        return 0;
    }
    const int strict = cfg.table == NULL && p < FIRST_WAITING && g->v <= MAX_SMALL;
    check(validate_run(&cfg, opts, r, tr, strict ? VALIDATE_NO_WAIT : 0) == 0, "valid schedule");
    return 1;
}

/* ---- the other properties ---- */
static int n_held; /* tasks that not_before delayed */
static int n_strictly_faster, n_changed_later, n_redundant, n_renumbered; /* not vacuous? */

static int same_times(const TaskTrace *a, const TaskTrace *b)
{
    return a->core == b->core && same(a->ready, b->ready) && same(a->dispatch, b->dispatch) &&
           same(a->start, b->start) && same(a->finish, b->finish);
}

/* Same cores, order and durations: starting every task as early as possible can
 * only help. The order on one core is the order in which its tasks finished.
 * If no task may start before its original start, the original times come back
 * exactly, whatever the policy; an earlier limit gives something in between. */
static void check_replay(const Graph *g, int p, const Config *base, const RunOptions *opts,
                         const RunTrace *tr)
{
    int off[MAX_CORES + 1] = {0};
    int *seq = must(calloc((size_t)g->v, sizeof *seq));
    int n = 0;
    check(run_len == g->v, "on_finish called once per task");
    for (int j = 0; j < g->nc; j++) {
        for (int k = 0; k < run_len; k++) {
            if (tr->tasks[run_order[k]].core == j) {
                seq[n++] = run_order[k];
            }
        }
        off[j + 1] = n;
    }
    const StaticSchedule table = {g->v, g->nc, off, seq};
    Config cfg = *base;
    cfg.table = &table;
    Result r;
    RunTrace again;
    if (n == g->v && run_case(g, p, &cfg, opts, &r, &again)) {
        for (int i = 0; i < g->v; i++) {
            const TaskTrace *a = &tr->tasks[i];
            const TaskTrace *b = &again.tasks[i];
            check(a->core == b->core && !(a->finish < b->finish), "replay is not slower");
            check(p >= FIRST_WAITING || same_times(a, b),
                  "replay of a non-waiting policy is equal");
            n_strictly_faster += b->finish < a->finish;
        }
        double *limit = must(malloc((size_t)g->v * sizeof *limit));
        RunOptions held = *opts;
        RunTrace late;
        held.not_before = limit;
        for (int early = 0; early < 2; early++) {
            for (int i = 0; i < g->v; i++) {
                limit[i] = tr->tasks[i].start * (early ? 0.25 * (i % 5) : 1);
            }
            if (!run_case(g, p, &cfg, &held, &r, &late)) {
                continue;
            }
            for (int i = 0; i < g->v; i++) {
                const TaskTrace *a = &tr->tasks[i];
                const TaskTrace *x = &late.tasks[i];
                check(!(x->start < limit[i]), "no start before not_before");
                check(early ? !(a->finish < x->finish) && !(x->finish < again.tasks[i].finish)
                            : same(a->start, x->start) && same(a->finish, x->finish),
                      early ? "between the eager and the original run"
                            : "not_before = original start gives the original times");
                n_held += again.tasks[i].start < x->start;
            }
            run_trace_free(&late);
        }
        free(limit);
        run_trace_free(&again);
    }
    free(seq);
}

/* Task k alone gets a type of its own, and runs three times as long the second time. */
static void check_no_foresight(Graph *g, int p, const Config *base, const Options *o, int k)
{
    if (!(est_time(k, 0) > 0.0)) {
        return;
    }
    Options slow = *o;
    const int old = g->type[k];
    g->type[k] = N_TYPES;
    slow.opts.bias = slow.bias;
    for (int j = 0; j < g->nc; j++) {
        slow.bias[N_TYPES * g->nc + j] = 1;
    }
    Result r;
    RunTrace a;
    RunTrace b;
    const int ok_a = run_case(g, p, base, &slow.opts, &r, &a);
    for (int j = 0; j < g->nc; j++) {
        slow.bias[N_TYPES * g->nc + j] = 3;
    }
    const int ok_b = run_case(g, p, base, &slow.opts, &r, &b);
    if (ok_a && ok_b) {
        const double end = fmin(a.tasks[k].finish, b.tasks[k].finish);
        for (int i = 0; i < g->v; i++) {
            const TaskTrace *x = &a.tasks[i];
            const TaskTrace *y = &b.tasks[i];
            if (x->dispatch < end || y->dispatch < end) {
                check(x->core == y->core && same(x->ready, y->ready) &&
                          same(x->dispatch, y->dispatch) && same(x->start, y->start) &&
                          same(x->est_ema, y->est_ema),
                      "no decision depends on a duration not yet known");
            } else {
                n_changed_later += x->core != y->core;
            }
        }
    }
    run_trace_free(&a);
    run_trace_free(&b);
    g->type[k] = old;
}

static void copy_tasks(const Graph *g, Graph *h, const int *id)
{
    h->latency = g->latency;
    h->whole = g->whole;
    for (int i = 0; i < g->v; i++) {
        for (int j = 0; j < g->nc; j++) {
            h->w[id[i] * g->nc + j] = g->w[i * g->nc + j];
        }
        h->type[id[i]] = g->type[i];
        h->deadline[id[i]] = g->deadline[i];
        h->rank[id[i]] = g->rank[i];
    }
}

static void compare(const Graph *g, const Graph *h, const int *id, int p, const Config *base,
                    const RunOptions *opts, const char *what)
{
    Result r;
    RunTrace a;
    RunTrace b;
    const int ok_a = run_case(g, p, base, opts, &r, &a);
    const int ok_b = run_case(h, p, base, opts, &r, &b);
    for (int i = 0; ok_a && ok_b && i < g->v; i++) {
        check(same_times(&a.tasks[i], &b.tasks[id[i]]), what);
    }
    run_trace_free(&a);
    run_trace_free(&b);
}

/* u -> w -> x: an empty edge u -> x says nothing new. */
static void check_redundant_edges(const Graph *g, int p, const Config *base, const RunOptions *opts)
{
    int id[MAX_SMALL] = {0};
    Graph h = new_graph(g->v, g->e + g->v, g->nc);
    for (int i = 0; i < g->v; i++) {
        id[i] = i;
    }
    copy_tasks(g, &h, id);
    for (int k = 0; k < g->e; k++) {
        add_edge(&h, g->from[k], g->to[k], g->size[k]);
    }
    for (int u = 0; u < g->v; u++) {
        int x = u; /* two or more steps down the last successors */
        for (int steps = 0; g->succ_off[x] < g->succ_off[x + 1] && steps < 2 + u % 3; steps++) {
            x = g->succ[g->succ_off[x + 1] - 1];
            if (steps == 1 + u % 3) {
                add_edge(&h, u, x, 0);
                n_redundant++;
            }
        }
    }
    finish_graph(&h);
    compare(g, &h, id, p, base, opts, "redundant edges change nothing");
    free_graph(&h);
}

/* Task ids matter only for ties. Skipped if two ranks are equal, for round-robin
 * and `stubborn` (they use the ids), for PEFT (every exit task has rank 0), and without whole
 * numbers for the weighted policies, whose means would be added up in another order. */
static void check_new_numbers(const Graph *g, int p, const Config *base, const RunOptions *opts)
{
    for (int i = 0; i < g->v; i++) {
        for (int k = 0; k < i; k++) {
            if (same(g->rank[i], g->rank[k])) {
                return;
            }
        }
    }
    if (p == PEFT || p == PEFT_WAIT || p == RR || p == STUBBORN || g->v < 2 ||
        ((p == WEIGHTED || p == WEIGHTED_WAIT) && !g->whole)) {
        return;
    }
    Rng r;
    int id[MAX_SMALL] = {0};
    rng_seed(&r, (uint64_t)g->v);
    for (int i = 0; i < g->v; i++) {
        const int k = pick(&r, i + 1);
        id[i] = id[k];
        id[k] = i;
    }
    Graph h = new_graph(g->v, g->e, g->nc);
    copy_tasks(g, &h, id);
    for (int k = g->e - 1; k >= 0; k--) {
        add_edge(&h, id[g->from[k]], id[g->to[k]], g->size[k]);
    }
    finish_graph(&h);
    Config cfg = *base;
    RunOptions no_ema = *opts; /* equal finish times are learned from in id order */
    cfg.sigma = 0;             /* the noise belongs to the task id */
    no_ema.ema_lambda = 0;
    compare(g, &h, id, p, &cfg, &no_ema, "new task numbers change nothing");
    n_renumbered++;
    free_graph(&h);
}

static Config base_config(const Graph *g, int id)
{
    static const double sigmas[3] = {0, 0.3, 0.8};
    const int n_p = (g->nc + 1) / 2;
    return (Config){&g->dag, n_p, g->nc - n_p, (uint64_t)id, sigmas[id % 3], NULL, NULL};
}

static void small_graphs(void)
{
    for (int id = 0; id < N_GRAPHS; id++) {
        Graph g = small_graph(id);
        Options o;
        set_options(&o, id, g.nc);
        const Config cfg = base_config(&g, id);
        for (int p = 0; p < N_POLICIES; p++) {
            Result r;
            RunTrace tr;
            (void)snprintf(where, sizeof where, "graph %d, v=%d, cores=%d, policy %s", id, g.v,
                           g.nc, policy(p).name);
            if (!run_case(&g, p, &cfg, &o.opts, &r, &tr)) {
                continue;
            }
            check((p != RR && p != EFT) || run_calls == g.v, "one decision per task");
            check_replay(&g, p, &cfg, &o.opts, &tr);
            run_trace_free(&tr);
            check_no_foresight(&g, p, &cfg, &o, id % g.v);
            check_redundant_edges(&g, p, &cfg, &o.opts);
            check_new_numbers(&g, p, &cfg, &o.opts);
        }
        free_graph(&g);
    }
    (void)snprintf(where, sizeof where, "all graphs");
    check(n_held > 1000, "not_before delays tasks");
    check(n_strictly_faster > 100, "replay sometimes beats a waiting policy");
    check(n_changed_later > 100, "the longer task changes later decisions");
    check(n_redundant > 1000 && n_renumbered > 100, "enough graphs were transformed");
    (void)printf("%d graphs: %d tasks faster in replay, %d held by not_before, %d moved after a "
                 "longer task, %d redundant edges, %d renumbered runs\n",
                 N_GRAPHS, n_strictly_faster, n_held, n_changed_later, n_redundant, n_renumbered);
}

/* ---- large graphs ---- */
static void run_large(Graph *g, const char *name)
{
    Options o;
    set_options(&o, 3, g->nc); /* bias and EMA */
    Config cfg = base_config(g, 1);
    for (int p = 0; p < N_POLICIES; p++) {
        Result r;
        RunTrace tr;
        (void)snprintf(where, sizeof where, "%s, v=%d, policy %s", name, g->v, policy(p).name);
        if (run_case(g, p, &cfg, &o.opts, &r, &tr)) {
            run_trace_free(&tr);
        }
        cfg.sigma = 0;
        if (run_case(g, p, &cfg, NULL, &r, &tr)) {
            run_trace_free(&tr);
        }
        cfg.sigma = 0.3;
    }
}

/* Two cores that are never idle: every task sends to both tasks of the next layer.
 * Rounding errors add up over the whole run in the engine's per-core time sums. */
static Graph two_busy_cores(int v)
{
    Graph x = new_graph(v / 2 * 2, 2 * v, 2);
    for (int u = 0; u + 2 < x.v; u++) {
        add_edge(&x, u, u / 2 * 2 + 2, 0.7);
        add_edge(&x, u, u / 2 * 2 + 3, 0.7);
    }
    for (int k = 0; k < x.v * x.nc; k++) {
        x.w[k] = 0.7;
    }
    finish_graph(&x);
    set_ranks(&x);
    return x;
}

/* With a fixed tolerance of 1e-12 the engine aborted this correct run (SCHED_CHECKS). */
static void tolerance(void)
{
    Graph x = two_busy_cores(100000);
    const Config cfg = {&x.dag, 1, 1, 1, 0, NULL, NULL};
    Result r;
    RunTrace tr;
    (void)snprintf(where, sizeof where, "tolerance");
    if (run_case(&x, RR, &cfg, NULL, &r, &tr)) {
        run_trace_free(&tr);
    }
    free_graph(&x);
}

static void large_graphs(int v)
{
    Rng r;
    rng_seed(&r, 42);
    Graph g = new_graph(v, 4 * v, 6); /* 3 inputs from the 48 tasks before, one join of v / 10 */
    g.latency = 1;
    for (int w = 1; w < v; w++) {
        for (int k = 0; k < 3 && w >= 60; k++) {
            add_edge(&g, w - 1 - pick(&r, 16) - 16 * k, w, some_bytes(&g, &r));
        }
        if (w < v - 1 && w % 10 == 0) {
            add_edge(&g, w, v - 1, some_bytes(&g, &r));
        }
    }
    set_costs(&g, &r, 0);
    finish_graph(&g);
    set_ranks(&g);
    run_large(&g, "random");
    free_graph(&g);

    Graph x = two_busy_cores(v);
    run_large(&x, "two busy cores");
    free_graph(&x);
}

/* ---- dump ---- */
static void dump(void)
{
    for (int id = 0; id < N_GRAPHS; id++) {
        Graph g = small_graph(id);
        Options o;
        set_options(&o, id, g.nc);
        const Config cfg = base_config(&g, id);
        for (int p = 0; p < N_POLICIES; p++) {
            Result r;
            RunTrace tr;
            if (run_case(&g, p, &cfg, &o.opts, &r, &tr)) {
                (void)printf("graph %d policy %d makespan=%a energy=%a", id, p, r.makespan,
                             r.energy);
                for (int i = 0; i < g.v; i++) {
                    (void)printf(" %d@%a", tr.tasks[i].core, tr.tasks[i].finish);
                }
                (void)printf("\n");
                run_trace_free(&tr);
            }
        }
        free_graph(&g);
    }
}

int main(int argc, char **argv)
{
    if (argc == 1) {
        small_graphs();
    } else if (argc == 2 && strcmp(argv[1], "dump") == 0) {
        dump();
    } else if (argc == 2 && strcmp(argv[1], "tolerance") == 0) {
        tolerance();
    } else if (argc == 3 && strcmp(argv[1], "large") == 0) {
        const long v = strtol(argv[2], NULL, 10);
        if (v < 100 || v > (long)(sizeof run_order / sizeof *run_order)) {
            (void)fprintf(stderr, "prop_sched: v out of range\n");
            return 2;
        }
        large_graphs((int)v);
    } else {
        (void)fprintf(stderr, "usage: prop_sched [dump | tolerance | large <v>]\n");
        return 2;
    }
    if (failures != 0) {
        (void)fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
