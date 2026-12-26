#include "sched_heft.h"

#include "heap.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    double rank;
    int task;
} ReadyTask;

typedef struct {
    int src;
    int next;
} IncomingEdge;

typedef struct {
    int first_pred;
    int remaining_preds;
    int remaining_succs;
    int core;
    int next_on_core;
    int on_critical_path;
} Task;

typedef struct {
    Task *tasks;
    IncomingEdge *incoming;
    int *core_head;
    const double *rank;
    double *oct;
    int critical_core;
    Heap ready;
} StaticWork;

typedef struct {
    double start, finish;
    int core;
    int *link; /* The core head or previous task's next_on_core. */
} Placement;

typedef enum { STATIC_HEFT, STATIC_PEFT, STATIC_CPOP } StaticPolicy;

static int higher_rank(const void *left, const void *right)
{
    const ReadyTask *a = left;
    const ReadyTask *b = right;
    if (a->rank > b->rank) {
        return 1;
    }
    if (a->rank < b->rank) {
        return 0;
    }
    return a->task < b->task;
}

static void push_ready(StaticWork *work, int task)
{
    const ReadyTask item = {work->rank[task], task};
    (void)heap_push(&work->ready, &item); /* Capacity is v, and each task is queued once. */
}

static double edge_bytes(const Dag *dag, int edge)
{
    return dag->edge_data != NULL ? dag->edge_data[edge] : 0.0;
}

static int init_graph(const Dag *dag, StaticWork *work)
{
    for (int task = 0; task < dag->v; task++) {
        if (dag->succ_off[task] > dag->succ_off[task + 1]) {
            return SCHED_ERR_ARG;
        }
        work->tasks[task].first_pred = -1;
        work->tasks[task].remaining_succs = dag->succ_off[task + 1] - dag->succ_off[task];
    }
    for (int src = 0; src < dag->v; src++) {
        for (int k = dag->succ_off[src]; k < dag->succ_off[src + 1]; k++) {
            int dst = dag->succ[k];
            double bytes = edge_bytes(dag, k);
            if (dst < 0 || dst >= dag->v || !isfinite(bytes) || bytes < 0.0) {
                return SCHED_ERR_ARG;
            }
            Task *task = &work->tasks[dst];
            work->incoming[k] = (IncomingEdge){src, task->first_pred};
            task->first_pred = k;
            task->remaining_preds++;
        }
    }
    return SCHED_OK;
}

/* Equation (7) charges the average cross-core delay in the OCT. Actual slots
 * still use the particular sending and receiving cores in data_ready(). */
static double average_comm(int n_cores, double bytes)
{
    double mean = 0.0;
    double count = 0.0;
    for (int src = 0; src < n_cores; src++) {
        for (int dst = 0; dst < n_cores; dst++) {
            if (src == dst) {
                continue;
            }
            double delay = comm_time(src, dst, bytes);
            if (!isfinite(delay) || delay < 0.0) {
                return (double)NAN;
            }
            count += 1.0;
            mean += (delay - mean) / count;
        }
    }
    return mean;
}

typedef struct {
    double mean, up, down;
    int next;
} CpopCost;

static int cpop_ranks(const Dag *dag, StaticWork *work, int n_cores, int *order, CpopCost *costs,
                      double *rank)
{
    int count = 0;
    for (int i = 0; i < dag->v; i++) {
        work->tasks[i].remaining_succs = work->tasks[i].remaining_preds;
        if (work->tasks[i].remaining_preds == 0) {
            order[count++] = i;
        }
        for (int core = 0; core < n_cores; core++) {
            double w = est_time(i, core);
            if (!isfinite(w) || w < 0.0) {
                return SCHED_ERR_VALUE;
            }
            costs[i].mean += w / (double)n_cores;
        }
    }
    for (int i = 0; i < count; i++) {
        int src = order[i];
        for (int k = dag->succ_off[src]; k < dag->succ_off[src + 1]; k++) {
            int dst = dag->succ[k];
            if (--work->tasks[dst].remaining_succs == 0) {
                order[count++] = dst;
            }
            double comm = average_comm(n_cores, edge_bytes(dag, k));
            double down = costs[src].down + costs[src].mean + comm;
            if (!isfinite(down)) {
                return SCHED_ERR_VALUE;
            }
            costs[dst].down = fmax(costs[dst].down, down);
        }
    }
    if (count != dag->v) {
        return SCHED_ERR_DEADLOCK;
    }
    for (int i = count - 1; i >= 0; i--) {
        int src = order[i];
        int next = -1;
        double tail = 0.0;
        for (int k = dag->succ_off[src]; k < dag->succ_off[src + 1]; k++) {
            int dst = dag->succ[k];
            double candidate = average_comm(n_cores, edge_bytes(dag, k)) + costs[dst].up;
            if (next < 0 || candidate > tail || (!(candidate < tail) && dst < next)) {
                tail = candidate;
                next = dst;
            }
        }
        costs[src].next = next;
        costs[src].up = costs[src].mean + tail;
        rank[src] = costs[src].up + costs[src].down;
        if (!isfinite(rank[src])) {
            return SCHED_ERR_VALUE;
        }
    }
    return SCHED_OK;
}

static int init_cpop(const Dag *dag, StaticWork *work, int n_cores, int *order, double *rank)
{
    CpopCost *costs = calloc((size_t)dag->v, sizeof *costs);
    if (costs == NULL) {
        return SCHED_ERR_NOMEM;
    }
    int rc = cpop_ranks(dag, work, n_cores, order, costs, rank);
    if (rc == SCHED_OK) {
        int root = order[0];
        for (int i = 0; i < dag->v; i++) {
            if (work->tasks[i].remaining_preds == 0 &&
                (costs[i].up > costs[root].up || (!(costs[i].up < costs[root].up) && i < root))) {
                root = i;
            }
        }
        double critical_rank = costs[root].up;
        for (int i = root; i >= 0; i = costs[i].next) {
            work->tasks[i].on_critical_path = 1;
            rank[i] = critical_rank;
        }
        for (int i = 0; i < dag->v; i++) {
            /* Equal mathematical ranks may differ by a few ULPs. */
            if (fabs(rank[i] - critical_rank) <= 8.0 * DBL_EPSILON * critical_rank) {
                rank[i] = critical_rank;
            }
        }
        double best = (double)INFINITY;
        for (int core = 0; core < n_cores; core++) {
            double sum = 0.0;
            for (int i = root; i >= 0; i = costs[i].next) {
                sum += est_time(i, core);
            }
            if (sum < best) {
                best = sum;
                work->critical_core = core;
            }
        }
        if (!isfinite(best)) {
            rc = SCHED_ERR_VALUE;
        }
    }
    free(costs);
    return rc;
}

static void add_successor_cost(double *oct, const double *tail, int n_cores, double comm)
{
    /* The smallest and next smallest child tails give the best other core
     * for every possible parent core in two scans. */
    int min_core = -1;
    double min_tail = (double)INFINITY;
    double next_tail = (double)INFINITY;
    for (int core = 0; core < n_cores; core++) {
        if (tail[core] < min_tail) {
            next_tail = min_tail;
            min_tail = tail[core];
            min_core = core;
        } else if (tail[core] < next_tail) {
            next_tail = tail[core];
        }
    }
    for (int core = 0; core < n_cores; core++) {
        double other = core == min_core ? next_tail : min_tail;
        oct[core] = fmax(oct[core], fmin(tail[core], other + comm));
    }
}

static int build_oct(const Dag *dag, StaticWork *work, int n_cores, int *queue, double *tail,
                     double *rank)
{
    size_t stride = (size_t)n_cores;
    int count = 0;
    for (int task = 0; task < dag->v; task++) {
        if (work->tasks[task].remaining_succs == 0) {
            queue[count++] = task;
        }
    }
    for (int i = 0; i < count; i++) {
        int task = queue[i];
        size_t row = (size_t)task * stride;
        for (int k = dag->succ_off[task]; k < dag->succ_off[task + 1]; k++) {
            double comm = average_comm(n_cores, edge_bytes(dag, k));
            if (!isfinite(comm)) {
                return SCHED_ERR_VALUE;
            }
            const double *child = tail + (size_t)dag->succ[k] * stride;
            add_successor_cost(work->oct + row, child, n_cores, comm);
        }
        for (size_t core = 0; core < stride; core++) {
            size_t cell = row + core;
            double duration = est_time(task, (int)core);
            tail[cell] = duration + work->oct[cell];
            if (!isfinite(tail[cell]) || duration < 0.0) {
                return SCHED_ERR_VALUE;
            }
            rank[task] += work->oct[cell] / (double)n_cores;
        }
        for (int k = work->tasks[task].first_pred; k >= 0; k = work->incoming[k].next) {
            int src = work->incoming[k].src;
            work->tasks[src].remaining_succs--;
            if (work->tasks[src].remaining_succs == 0) {
                queue[count++] = src;
            }
        }
    }
    return count == dag->v ? SCHED_OK : SCHED_ERR_DEADLOCK;
}

static int init_peft(const Dag *dag, StaticWork *work, int n_cores, int *queue, double *rank)
{
    if ((size_t)dag->v > SIZE_MAX / (size_t)n_cores) {
        return SCHED_ERR_NOMEM;
    }
    size_t cells = (size_t)dag->v * (size_t)n_cores;
    work->oct = calloc(cells, sizeof *work->oct);
    double *tail = calloc(cells, sizeof *tail);
    int rc = SCHED_ERR_NOMEM;
    if (work->oct != NULL && tail != NULL) {
        rc = build_oct(dag, work, n_cores, queue, tail, rank);
    }
    free(tail);
    return rc;
}

static double data_ready(const Dag *dag, const StaticWork *work, const StaticPlan *plan, int task,
                         int core)
{
    double ready = 0.0;
    for (int k = work->tasks[task].first_pred; k >= 0; k = work->incoming[k].next) {
        int src = work->incoming[k].src;
        double arrive = plan->planned_finish[src];
        if (work->tasks[src].core != core) {
            double delay = comm_time(work->tasks[src].core, core, edge_bytes(dag, k));
            if (!isfinite(delay) || delay < 0.0) {
                return (double)INFINITY;
            }
            arrive += delay;
        }
        ready = fmax(ready, arrive);
    }
    return ready;
}

static Placement first_gap(StaticWork *work, const StaticPlan *plan, int core, double start,
                           double duration)
{
    int *link = &work->core_head[core];
    while (*link >= 0) {
        int next = *link;
        /* Leave zero-length tasks already placed at this time ahead of this one.
         * An equal-time predecessor must stay before its successor in the table. */
        if (start + duration <= plan->planned_start[next] && start < plan->planned_finish[next]) {
            break;
        }
        start = fmax(start, plan->planned_finish[next]);
        link = &work->tasks[next].next_on_core;
    }
    return (Placement){start, start + duration, core, link};
}

static int place_task(const Dag *dag, StaticWork *work, StaticPlan *plan, int task)
{
    Placement best = {0};
    double best_cost = (double)INFINITY;
    size_t row = (size_t)task * (size_t)plan->table.n_cores;
    int first = work->tasks[task].on_critical_path ? work->critical_core : 0;
    int limit = work->tasks[task].on_critical_path ? first + 1 : plan->table.n_cores;
    for (int core = first; core < limit; core++) {
        double duration = est_time(task, core);
        double ready = data_ready(dag, work, plan, task, core);
        if (!isfinite(duration) || duration < 0.0 || !isfinite(ready)) {
            return SCHED_ERR_VALUE;
        }
        Placement slot = first_gap(work, plan, core, ready, duration);
        double cost = slot.finish;
        if (work->oct != NULL) {
            cost += work->oct[row + (size_t)core];
        }
        if (cost < best_cost) {
            best = slot;
            best_cost = cost;
        }
    }
    if (best.link == NULL) {
        return SCHED_ERR_VALUE; /* Every candidate cost overflowed. */
    }
    work->tasks[task].core = best.core;
    work->tasks[task].next_on_core = *best.link;
    *best.link = task;
    plan->planned_start[task] = best.start;
    plan->planned_finish[task] = best.finish;
    plan->makespan = fmax(plan->makespan, best.finish);

    for (int k = dag->succ_off[task]; k < dag->succ_off[task + 1]; k++) {
        int dst = dag->succ[k];
        work->tasks[dst].remaining_preds--;
        if (work->tasks[dst].remaining_preds == 0) {
            push_ready(work, dst);
        }
    }
    return SCHED_OK;
}

static int build_plan(const Dag *dag, StaticWork *work, StaticPlan *plan)
{
    for (int task = 0; task < dag->v; task++) {
        if (!isfinite(work->rank[task]) || work->rank[task] < 0.0) {
            return SCHED_ERR_VALUE;
        }
        if (work->tasks[task].remaining_preds == 0) {
            push_ready(work, task);
        }
    }
    for (int core = 0; core < plan->table.n_cores; core++) {
        work->core_head[core] = -1;
    }
    for (int i = 0; i < dag->v; i++) {
        ReadyTask item;
        if (heap_pop(&work->ready, &item) != HEAP_OK) {
            return SCHED_ERR_DEADLOCK;
        }
        int rc = place_task(dag, work, plan, item.task);
        if (rc != SCHED_OK) {
            return rc;
        }
    }
    return SCHED_OK;
}

static int build_static(const Dag *dag, int n_cores, StaticPlan *out, StaticPolicy policy)
{
    if (out == NULL) {
        return SCHED_ERR_ARG;
    }
    *out = (StaticPlan){0};
    if (dag == NULL || dag->v <= 0 || dag->e < 0 || n_cores <= 0 ||
        (policy == STATIC_HEFT && dag->rank_u == NULL) || dag->succ_off == NULL ||
        (dag->e > 0 && dag->succ == NULL) || dag->succ_off[0] != 0 ||
        dag->succ_off[dag->v] != dag->e) {
        return SCHED_ERR_ARG;
    }

    struct timespec begin, end;
    const int timed = clock_gettime(CLOCK_MONOTONIC, &begin) == 0;
    StaticWork work = {0};
    work.tasks = calloc((size_t)dag->v, sizeof *work.tasks);
    work.incoming = dag->e > 0 ? calloc((size_t)dag->e, sizeof *work.incoming) : NULL;
    work.core_head = calloc((size_t)n_cores, sizeof *work.core_head);
    int *core_off = calloc((size_t)n_cores + 1, sizeof *core_off);
    int *seq = calloc((size_t)dag->v, sizeof *seq);
    double *rank = policy == STATIC_HEFT ? NULL : calloc((size_t)dag->v, sizeof *rank);
    work.rank = policy == STATIC_HEFT ? dag->rank_u : rank;
    StaticPlan plan = {.table = {dag->v, n_cores, core_off, seq}};
    plan.planned_start = calloc((size_t)dag->v, sizeof *plan.planned_start);
    plan.planned_finish = calloc((size_t)dag->v, sizeof *plan.planned_finish);

    int rc = SCHED_ERR_NOMEM;
    if (work.tasks != NULL && (dag->e == 0 || work.incoming != NULL) && work.core_head != NULL &&
        core_off != NULL && seq != NULL && plan.planned_start != NULL &&
        plan.planned_finish != NULL && work.rank != NULL &&
        heap_init(&work.ready, sizeof(ReadyTask), (size_t)dag->v, higher_rank) == HEAP_OK) {
        rc = init_graph(dag, &work);
    }
    /* seq doubles as the topological queue until the schedule is built. */
    if (rc == SCHED_OK && policy == STATIC_PEFT) {
        rc = init_peft(dag, &work, n_cores, seq, rank);
    }
    if (rc == SCHED_OK && policy == STATIC_CPOP) {
        rc = init_cpop(dag, &work, n_cores, seq, rank);
    }
    if (rc == SCHED_OK) {
        rc = build_plan(dag, &work, &plan);
    }
    if (rc == SCHED_OK) {
        int pos = 0;
        for (int core = 0; core < n_cores; core++) {
            core_off[core] = pos;
            for (int task = work.core_head[core]; task >= 0; task = work.tasks[task].next_on_core) {
                seq[pos++] = task;
            }
        }
        core_off[n_cores] = pos;
        *out = plan;
    } else {
        sched_static_free(&plan);
    }
    heap_free(&work.ready);
    free(rank);
    free(work.oct);
    free(work.core_head);
    free(work.incoming);
    free(work.tasks);
    if (rc == SCHED_OK) {
        out->offline_plan_us = (double)NAN;
        if (timed && clock_gettime(CLOCK_MONOTONIC, &end) == 0) {
            out->offline_plan_us = (double)(end.tv_sec - begin.tv_sec) * 1e6 +
                                   (double)(end.tv_nsec - begin.tv_nsec) / 1e3;
        }
    }
    return rc;
}

int sched_heft_build(const Dag *dag, int n_cores, HeftSchedule *out)
{
    return build_static(dag, n_cores, out, STATIC_HEFT);
}

int sched_peft_build(const Dag *dag, int n_cores, StaticPlan *out)
{
    return build_static(dag, n_cores, out, STATIC_PEFT);
}

int sched_cpop_build(const Dag *dag, int n_cores, StaticPlan *out)
{
    return build_static(dag, n_cores, out, STATIC_CPOP);
}

void sched_heft_free(HeftSchedule *plan)
{
    sched_static_free(plan);
}

void sched_static_free(StaticPlan *plan)
{
    if (plan != NULL) {
        free((void *)plan->table.core_off);
        free((void *)plan->table.seq);
        free(plan->planned_start);
        free(plan->planned_finish);
        *plan = (StaticPlan){0};
    }
}
