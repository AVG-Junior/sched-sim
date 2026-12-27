#include "sched_heft.h"
#include "sched_peft.h"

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
    const double *oct;
    int critical_core;
    Heap ready;
} StaticWork;

typedef struct {
    double start, finish;
    int core;
    int *link; /* The core head or previous task's next_on_core. */
} Placement;

typedef enum { STATIC_HEFT, STATIC_PEFT, STATIC_CPOP, STATIC_PETS } StaticPolicy;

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

static int dag_order(const Dag *dag, int *order, int *indegree)
{
    for (int task = 0; task < dag->v; task++) {
        if (dag->succ_off[task] > dag->succ_off[task + 1]) {
            return SCHED_ERR_ARG;
        }
    }
    for (int k = 0; k < dag->e; k++) {
        int dst = dag->succ[k];
        double bytes = edge_bytes(dag, k);
        if (dst < 0 || dst >= dag->v || !isfinite(bytes) || bytes < 0.0) {
            return SCHED_ERR_ARG;
        }
        indegree[dst]++;
    }
    int count = 0;
    for (int task = 0; task < dag->v; task++) {
        if (indegree[task] == 0) {
            order[count++] = task;
        }
    }
    for (int i = 0; i < count; i++) {
        int task = order[i];
        for (int k = dag->succ_off[task]; k < dag->succ_off[task + 1]; k++) {
            int dst = dag->succ[k];
            if (--indegree[dst] == 0) {
                order[count++] = dst;
            }
        }
    }
    return count == dag->v ? SCHED_OK : SCHED_ERR_DEADLOCK;
}

/* Match A's round_ranks(): use one 40-bit scale derived from the largest rank.
 * Keep the original OCT costs for processor selection. */
static void round_oct_ranks(double *rank, int tasks, double max_rank)
{
    if (max_rank <= 0.0) {
        return;
    }
    enum { RANK_BITS = 40 };
    int exponent;
    (void)frexp(max_rank, &exponent);
    int shift = RANK_BITS - exponent;
    for (int task = 0; task < tasks; task++) {
        double rounded = ldexp(nearbyint(ldexp(rank[task], shift)), -shift);
        if (isfinite(rounded)) {
            rank[task] = rounded;
        }
    }
}

typedef struct {
    int task, level;
    double acc, score;
} PetsPriority;

static int compare_pets_priority(const void *left, const void *right)
{
    const PetsPriority *a = left;
    const PetsPriority *b = right;
    if (a->level != b->level) {
        return a->level < b->level ? -1 : 1;
    }
    if (a->score > b->score) {
        return -1;
    }
    if (a->score < b->score) {
        return 1;
    }
    if (a->acc < b->acc) {
        return -1;
    }
    if (a->acc > b->acc) {
        return 1;
    }
    return a->task - b->task;
}

static int pets_priorities(const Dag *dag, const StaticWork *work, int n_cores, const int *order,
                           PetsPriority *priorities)
{
    for (int i = 0; i < dag->v; i++) {
        int task = order[i];
        PetsPriority *entry = &priorities[task];
        entry->task = task;
        for (int core = 0; core < n_cores; core++) {
            double duration = est_time(task, core);
            if (!isfinite(duration) || duration < 0.0) {
                return SCHED_ERR_VALUE;
            }
            entry->acc += duration / (double)n_cores;
        }
        double dtc = 0.0;
        for (int k = dag->succ_off[task]; k < dag->succ_off[task + 1]; k++) {
            dtc += average_comm(n_cores, edge_bytes(dag, k));
        }
        double predecessor_rank = 0.0;
        for (int k = work->tasks[task].first_pred; k >= 0; k = work->incoming[k].next) {
            const PetsPriority *parent = &priorities[work->incoming[k].src];
            if (entry->level <= parent->level) {
                entry->level = parent->level + 1;
            }
            predecessor_rank = fmax(predecessor_rank, parent->score);
        }
        entry->score = entry->acc + dtc + predecessor_rank;
        if (!isfinite(entry->score)) {
            return SCHED_ERR_VALUE;
        }
    }
    return SCHED_OK;
}

static int init_pets(const Dag *dag, const StaticWork *work, int n_cores, int *order, double *rank)
{
    size_t tasks = (size_t)dag->v;
    int *indegree = calloc(tasks, sizeof *indegree);
    PetsPriority *priorities = calloc(tasks, sizeof *priorities);
    int rc = SCHED_ERR_NOMEM;
    if (indegree != NULL && priorities != NULL) {
        rc = dag_order(dag, order, indegree);
        if (rc == SCHED_OK) {
            rc = pets_priorities(dag, work, n_cores, order, priorities);
        }
        if (rc == SCHED_OK) {
            double max_score = 0.0, max_acc = 0.0;
            for (size_t i = 0; i < tasks; i++) {
                max_score = fmax(max_score, priorities[i].score);
                max_acc = fmax(max_acc, priorities[i].acc);
            }
            int score_exp = 0, acc_exp = 0;
            (void)frexp(max_score, &score_exp);
            (void)frexp(max_acc, &acc_exp);
            int score_shift = 40 - score_exp;
            int acc_shift = 40 - acc_exp;
            for (size_t i = 0; i < tasks; i++) {
                priorities[i].score =
                    ldexp(nearbyint(ldexp(priorities[i].score, score_shift)), -score_shift);
                priorities[i].acc =
                    ldexp(nearbyint(ldexp(priorities[i].acc, acc_shift)), -acc_shift);
            }
            qsort(priorities, tasks, sizeof *priorities, compare_pets_priority);
            for (int i = 0; i < dag->v; i++) {
                rank[priorities[i].task] = (double)(dag->v - i);
            }
        }
    }
    free(priorities);
    free(indegree);
    return rc;
}

static int fill_oct(const Dag *dag, int n_cores, const int *order, double *tail, double *cost,
                    double *rank)
{
    size_t stride = (size_t)n_cores;
    double max_rank = 0.0;
    for (int i = dag->v - 1; i >= 0; i--) {
        int task = order[i];
        size_t row = (size_t)task * stride;
        for (int k = dag->succ_off[task]; k < dag->succ_off[task + 1]; k++) {
            double comm = average_comm(n_cores, edge_bytes(dag, k));
            if (!isfinite(comm)) {
                return SCHED_ERR_VALUE;
            }
            const double *child = tail + (size_t)dag->succ[k] * stride;
            add_successor_cost(cost + row, child, n_cores, comm);
        }
        for (size_t core = 0; core < stride; core++) {
            size_t cell = row + core;
            double duration = est_time(task, (int)core);
            tail[cell] = duration + cost[cell];
            if (!isfinite(tail[cell]) || duration < 0.0) {
                return SCHED_ERR_VALUE;
            }
            rank[task] += cost[cell] / (double)n_cores;
        }
        if (!isfinite(rank[task])) {
            return SCHED_ERR_VALUE;
        }
        max_rank = fmax(max_rank, rank[task]);
    }
    round_oct_ranks(rank, dag->v, max_rank);
    return SCHED_OK;
}

int sched_peft_oct_build(const Dag *dag, int n_cores, PeftOct *out)
{
    if (out == NULL) {
        return SCHED_ERR_ARG;
    }
    *out = (PeftOct){0};
    if (dag == NULL || dag->v <= 0 || dag->e < 0 || n_cores <= 0 || dag->succ_off == NULL ||
        (dag->e > 0 && dag->succ == NULL) || dag->succ_off[0] != 0 ||
        dag->succ_off[dag->v] != dag->e) {
        return SCHED_ERR_ARG;
    }
    size_t tasks = (size_t)dag->v;
    if (tasks > SIZE_MAX / sizeof(double) / (size_t)n_cores) {
        return SCHED_ERR_NOMEM;
    }
    size_t cells = tasks * (size_t)n_cores;
    int *order = calloc(tasks, sizeof *order);
    int *indegree = calloc(tasks, sizeof *indegree);
    double *cost = calloc(cells, sizeof *cost);
    double *rank = calloc(tasks, sizeof *rank);
    double *tail = calloc(cells, sizeof *tail);
    int rc = SCHED_ERR_NOMEM;
    if (order != NULL && indegree != NULL && cost != NULL && rank != NULL && tail != NULL) {
        rc = dag_order(dag, order, indegree);
        if (rc == SCHED_OK) {
            rc = fill_oct(dag, n_cores, order, tail, cost, rank);
        }
    }
    free(tail);
    free(indegree);
    free(order);
    if (rc == SCHED_OK) {
        *out = (PeftOct){dag->v, n_cores, cost, rank};
    } else {
        free(rank);
        free(cost);
    }
    return rc;
}

void sched_peft_oct_free(PeftOct *oct)
{
    if (oct != NULL) {
        free((void *)oct->rank);
        free((void *)oct->cost);
        *oct = (PeftOct){0};
    }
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
    PeftOct oct = {0};
    int needs_rank = policy == STATIC_CPOP || policy == STATIC_PETS;
    double *rank = needs_rank ? calloc((size_t)dag->v, sizeof *rank) : NULL;
    work.rank = policy == STATIC_HEFT ? dag->rank_u : rank;
    StaticPlan plan = {.table = {dag->v, n_cores, core_off, seq}};
    plan.planned_start = calloc((size_t)dag->v, sizeof *plan.planned_start);
    plan.planned_finish = calloc((size_t)dag->v, sizeof *plan.planned_finish);

    int rc = SCHED_ERR_NOMEM;
    if (work.tasks != NULL && (dag->e == 0 || work.incoming != NULL) && work.core_head != NULL &&
        core_off != NULL && seq != NULL && plan.planned_start != NULL &&
        plan.planned_finish != NULL && (!needs_rank || rank != NULL) &&
        heap_init(&work.ready, sizeof(ReadyTask), (size_t)dag->v, higher_rank) == HEAP_OK) {
        rc = init_graph(dag, &work);
    }
    if (rc == SCHED_OK && policy == STATIC_PEFT) {
        rc = sched_peft_oct_build(dag, n_cores, &oct);
        work.oct = oct.cost;
        work.rank = oct.rank;
    }
    if (rc == SCHED_OK && policy == STATIC_CPOP) {
        rc = init_cpop(dag, &work, n_cores, seq, rank);
    }
    if (rc == SCHED_OK && policy == STATIC_PETS) {
        rc = init_pets(dag, &work, n_cores, seq, rank);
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
    sched_peft_oct_free(&oct);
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

int sched_pets_build(const Dag *dag, int n_cores, StaticPlan *out)
{
    return build_static(dag, n_cores, out, STATIC_PETS);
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
