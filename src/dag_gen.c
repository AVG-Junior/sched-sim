#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag_gen.h"

#include "dag_algo.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------------- Deterministic PRNG (splitmix64 + xorshift64*) ---------------- */

static uint64_t splitmix64_step(uint64_t *x)
{
    uint64_t z = (*x += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

void dag_rng_seed(DagRng *rng, uint64_t seed)
{
    if (rng == NULL) {
        return;
    }
    uint64_t s = seed;
    uint64_t init = splitmix64_step(&s);
    if (init == 0) {
        init = UINT64_C(0x9e3779b97f4a7c15);
    }
    rng->state = init;
}

uint64_t dag_rng_next_u64(DagRng *rng)
{
    if (rng == NULL) {
        return 0;
    }
    uint64_t x = rng->state;
    if (x == 0) {
        x = UINT64_C(0x9e3779b97f4a7c15);
    }
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng->state = x;
    return x * UINT64_C(0x2545F4914F6CDD1D);
}

double dag_rng_uniform(DagRng *rng, double lo, double hi)
{
    if (hi <= lo) {
        return lo;
    }
    /* Map top 53 bits to [0.0, 1.0) uniformly. */
    double u = (double)(dag_rng_next_u64(rng) >> 11) * (1.0 / 9007199254740992.0);
    return lo + u * (hi - lo);
}

int dag_rng_int(DagRng *rng, int lo, int hi)
{
    if (hi <= lo) {
        return lo;
    }
    uint64_t span = (uint64_t)((int64_t)hi - (int64_t)lo + 1);
    if (span <= 1) {
        return lo;
    }
    uint64_t limit = (UINT64_MAX / span) * span;
    uint64_t r;
    do {
        r = dag_rng_next_u64(rng);
    } while (r >= limit);
    return (int)((int64_t)lo + (int64_t)(r % span));
}

/* ---------------- Shared Cost & CCR Calibration Helpers ---------------- */

static void set_out_status(DAGStatus *out, DAGStatus st)
{
    if (out != NULL) {
        *out = st;
    }
}

static DAGStatus populate_task_costs(DAG *dag, int start_id, int count, double min_w, double max_w,
                                     double heterogeneity, DagRng *rng)
{
    double *costs = (double *)malloc((size_t)dag->num_core_types * sizeof(double));
    if (costs == NULL) {
        return DAG_ERR_ALLOC;
    }

    for (int offset = 0; offset < count; ++offset) {
        int id = start_id + offset;
        TaskClass tclass = (TaskClass)dag_rng_int(rng, TASK_GENERIC, TASK_MEMORY_BOUND);
        double workload = dag_rng_uniform(rng, min_w, max_w);

        /*
         * Core 0 acts as reference P-core baseline; additional cores reflect
         * TaskClass sensitivity.
         */
        costs[0] = workload * dag_rng_uniform(rng, 0.9, 1.1);
        for (int c = 1; c < dag->num_core_types; ++c) {
            double ratio_lo = 1.0;
            double ratio_hi = heterogeneity;
            if (tclass == TASK_COMPUTE_BOUND && heterogeneity > 1.25) {
                ratio_lo = 1.25;
            } else if (tclass == TASK_MEMORY_BOUND && heterogeneity > 1.35) {
                ratio_hi = 1.35;
            }
            double factor = dag_rng_uniform(rng, ratio_lo, ratio_hi);
            costs[c] = costs[0] * factor;
        }

        DAGStatus st = dag_set_task(dag, id, tclass, workload, -1.0, costs);
        if (st != DAG_OK) {
            free(costs);
            return st;
        }
    }

    free(costs);
    return DAG_OK;
}

/*
 * Scale all edges so that sum(L + bytes / bw) = target_ccr * total work. An edge of 0 bytes
 * costs nothing, not L, so target_ccr = 0 sets every edge to 0 bytes. A target that the
 * latency alone reaches has no solution: DAG_ERR_INVALID_ARG, edges unchanged.
 */
static DAGStatus scale_edges_to_ccr_model(DAG *dag, double target_ccr, double comm_latency,
                                          double comm_bandwidth)
{
    if (dag == NULL || !isfinite(comm_bandwidth) || comm_bandwidth <= 0.0 ||
        !isfinite(comm_latency) || comm_latency < 0.0) {
        return DAG_ERR_INVALID_ARG;
    }
    if (dag->num_edges == 0) {
        return DAG_OK;
    }

    if (target_ccr <= 0.0) {
        for (int i = 0; i < dag->num_tasks; ++i) {
            for (AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
                e->data_size = 0.0;
            }
            for (AdjEdge *e = dag->nodes[i].pred_head; e != NULL; e = e->next) {
                e->data_size = 0.0;
            }
        }
        return DAG_OK;
    }

    double total_work = 0.0;
    double raw_comm = 0.0;
    for (int i = 0; i < dag->num_tasks; ++i) {
        total_work += dag_avg_exec_cost(dag, i);
        for (const AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
            raw_comm += e->data_size;
        }
    }

    if (raw_comm <= 0.0 || total_work <= 0.0) {
        return DAG_OK;
    }

    double target_comm_time = target_ccr * total_work;
    double latency_total = (double)dag->num_edges * comm_latency;
    if (latency_total > 0.0 && latency_total >= target_comm_time) {
        return DAG_ERR_INVALID_ARG;
    }
    double target_transfer_time = target_comm_time - latency_total;
    double scale = (target_transfer_time * comm_bandwidth) / raw_comm;
    for (int i = 0; i < dag->num_tasks; ++i) {
        for (AdjEdge *e = dag->nodes[i].succ_head; e != NULL; e = e->next) {
            e->data_size *= scale;
        }
        for (AdjEdge *e = dag->nodes[i].pred_head; e != NULL; e = e->next) {
            e->data_size *= scale;
        }
    }
    return DAG_OK;
}

static DAGStatus scale_edges_to_ccr(DAG *dag, double target_ccr)
{
    return scale_edges_to_ccr_model(dag, target_ccr, 0.0, 1.0);
}

/* ---------------- Random Layer-by-Layer DAG Generator ---------------- */

/* Leaves room for the two virtual tasks: num_tasks + 2 must fit in an int. */
#define MAX_RANDOM_TASKS (INT_MAX - 2)

DagRandomConfig dag_random_config_default(void)
{
    DagRandomConfig cfg;
    cfg.num_tasks = 20;
    cfg.num_core_types = 2;
    cfg.fat = 0.5;
    cfg.regularity = 0.8;
    cfg.density = 0.5;
    cfg.jump = 2;
    cfg.ccr = 1.0;
    cfg.min_workload = 10.0;
    cfg.max_workload = 50.0;
    cfg.heterogeneity = 2.0;
    cfg.add_virtual_entry_exit = false;
    cfg.seed = 42;
    return cfg;
}

DAG *dag_gen_random(const DagRandomConfig *cfg, DAGStatus *out_status)
{
    if (cfg == NULL || cfg->num_tasks <= 0 || cfg->num_tasks > MAX_RANDOM_TASKS ||
        cfg->num_core_types <= 0 || !isfinite(cfg->fat) || cfg->fat <= 0.0 ||
        !isfinite(cfg->regularity) || cfg->regularity < 0.0 || cfg->regularity > 1.0 ||
        !isfinite(cfg->density) || cfg->density < 0.0 || cfg->density > 1.0 || cfg->jump < 1 ||
        !isfinite(cfg->ccr) || cfg->ccr < 0.0 || !isfinite(cfg->min_workload) ||
        cfg->min_workload <= 0.0 || !isfinite(cfg->max_workload) ||
        cfg->max_workload < cfg->min_workload || !isfinite(cfg->heterogeneity) ||
        cfg->heterogeneity < 1.0) {
        set_out_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    int real_v = cfg->num_tasks;
    int base_id = cfg->add_virtual_entry_exit ? 1 : 0;
    int total_v = real_v + (cfg->add_virtual_entry_exit ? 2 : 0);

    DAG *dag = dag_create(total_v, cfg->num_core_types);
    if (dag == NULL) {
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    dag->seed = cfg->seed;

    char desc_buf[DAG_DESC_MAX_LEN];
    (void)snprintf(desc_buf, sizeof(desc_buf), "random_v%d_fat%.2f_den%.2f_jmp%d_ccr%.2f_seed%llu",
                   real_v, cfg->fat, cfg->density, cfg->jump, cfg->ccr,
                   (unsigned long long)cfg->seed);
    dag_set_desc(dag, desc_buf);

    DagRng rng;
    dag_rng_seed(&rng, cfg->seed);

    DAGStatus st = populate_task_costs(dag, base_id, real_v, cfg->min_workload, cfg->max_workload,
                                       cfg->heterogeneity, &rng);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    int *layer_start = (int *)malloc((size_t)(real_v + 1) * sizeof(int));
    int *layer_size = (int *)malloc((size_t)real_v * sizeof(int));
    int *mark = (int *)malloc((size_t)total_v * sizeof(int));
    if (layer_start == NULL || layer_size == NULL || mark == NULL) {
        free(layer_start);
        free(layer_size);
        free(mark);
        dag_destroy(dag);
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    for (int i = 0; i < total_v; ++i) {
        mark[i] = -1;
    }

    /* Partition real_v tasks into layers. */
    double avg_width = cfg->fat * sqrt((double)real_v);
    if (avg_width < 1.0) {
        avg_width = 1.0;
    }
    if (avg_width > (double)real_v) {
        avg_width = (double)real_v;
    }
    double lo_w = avg_width * cfg->regularity;
    double hi_w = avg_width * (2.0 - cfg->regularity);
    if (lo_w < 1.0) {
        lo_w = 1.0;
    }
    if (hi_w < lo_w) {
        hi_w = lo_w;
    }

    int num_layers = 0;
    int assigned = 0;
    while (assigned < real_v) {
        int rem = real_v - assigned;
        double sample_w = dag_rng_uniform(&rng, lo_w, hi_w);
        int sz = (int)llround(sample_w);
        if (sz < 1) {
            sz = 1;
        }
        /* Keep at least 2 layers when real_v >= 2 and fat does not force a single flat layer. */
        if (num_layers == 0 && real_v >= 2 && sz >= rem && avg_width < (double)real_v) {
            sz = rem - 1;
        }
        if (sz > rem) {
            sz = rem;
        }
        layer_start[num_layers] = assigned;
        layer_size[num_layers] = sz;
        assigned += sz;
        num_layers++;
    }
    layer_start[num_layers] = real_v;

    /* Connect each layer L >= 1 to ancestor layers within [L - jump, L - 1]. */
    for (int L = 1; L < num_layers; ++L) {
        int first_prev_L = (L - cfg->jump > 0) ? (L - cfg->jump) : 0;
        int pool_start = layer_start[first_prev_L];
        int pool_end = layer_start[L];
        int pool_count = pool_end - pool_start;

        int cur_start = layer_start[L];
        int cur_end = layer_start[L + 1];

        for (int idx = cur_start; idx < cur_end; ++idx) {
            int dst = base_id + idx;

            /* Guarantee at least one parent so no mid-graph orphan root appears. */
            int req_p = base_id + dag_rng_int(&rng, pool_start, pool_end - 1);
            mark[req_p] = dst;
            st = dag_add_edge(dag, req_p, dst, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto fail_cleanup;
            }

            if (cfg->density >= 1.0 - 1e-12) {
                for (int p_idx = pool_start; p_idx < pool_end; ++p_idx) {
                    int p = base_id + p_idx;
                    if (mark[p] == dst) {
                        continue;
                    }
                    mark[p] = dst;
                    st = dag_add_edge(dag, p, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                    if (st != DAG_OK) {
                        goto fail_cleanup;
                    }
                }
            } else if (cfg->density > 0.0 && pool_count > 1) {
                if (pool_count <= 256) {
                    for (int p_idx = pool_start; p_idx < pool_end; ++p_idx) {
                        int p = base_id + p_idx;
                        if (mark[p] == dst) {
                            continue;
                        }
                        if (dag_rng_uniform(&rng, 0.0, 1.0) < cfg->density) {
                            mark[p] = dst;
                            st = dag_add_edge(dag, p, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                            if (st != DAG_OK) {
                                goto fail_cleanup;
                            }
                        }
                    }
                } else {
                    /* Geometric skipping keeps Bernoulli(density) sampling O(actual_edges). */
                    double log_q = log(1.0 - cfg->density);
                    int pos = pool_start - 1;
                    for (;;) {
                        double u = dag_rng_uniform(&rng, 1e-12, 1.0);
                        double raw_skip = floor(log(u) / log_q);
                        if (!isfinite(raw_skip) || raw_skip >= (double)(pool_end - pos)) {
                            break;
                        }
                        pos += 1 + (int)raw_skip;
                        if (pos >= pool_end) {
                            break;
                        }
                        int p = base_id + pos;
                        if (mark[p] != dst) {
                            mark[p] = dst;
                            st = dag_add_edge(dag, p, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                            if (st != DAG_OK) {
                                goto fail_cleanup;
                            }
                        }
                    }
                }
            }
        }
    }

    /* Repair intermediate layer dead-ends so tasks flow toward downstream layers. */
    for (int L = 0; L < num_layers - 1; ++L) {
        /* Compare the distance: L + jump overflows for a very large jump. */
        int last_L = num_layers - 1;
        int max_next_L = (cfg->jump < last_L - L) ? (L + cfg->jump) : last_L;
        int next_pool_start = layer_start[L + 1];
        int next_pool_end = layer_start[max_next_L + 1];

        for (int idx = layer_start[L]; idx < layer_start[L + 1]; ++idx) {
            int src = base_id + idx;
            if (dag->nodes[src].out_degree == 0) {
                int dst = base_id + dag_rng_int(&rng, next_pool_start, next_pool_end - 1);
                st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                if (st != DAG_OK) {
                    goto fail_cleanup;
                }
            }
        }
    }

    /* Calibrate communication volume against total work BEFORE adding zero-weight virtual edges. */
    st = scale_edges_to_ccr(dag, cfg->ccr);
    if (st != DAG_OK) {
        goto fail_cleanup;
    }

    if (cfg->add_virtual_entry_exit) {
        int v_entry = 0;
        int v_exit = total_v - 1;
        for (int i = base_id; i < base_id + real_v; ++i) {
            if (dag->nodes[i].in_degree == 0) {
                st = dag_add_edge(dag, v_entry, i, 0.0);
                if (st != DAG_OK) {
                    goto fail_cleanup;
                }
            }
            if (dag->nodes[i].out_degree == 0) {
                st = dag_add_edge(dag, i, v_exit, 0.0);
                if (st != DAG_OK) {
                    goto fail_cleanup;
                }
            }
        }
    }

    st = dag_kahn_sort(dag);
    if (st != DAG_OK) {
        goto fail_cleanup;
    }

    free(layer_start);
    free(layer_size);
    free(mark);
    set_out_status(out_status, DAG_OK);
    return dag;

fail_cleanup:
    free(layer_start);
    free(layer_size);
    free(mark);
    dag_destroy(dag);
    set_out_status(out_status, st);
    return NULL;
}

/* ---------------- HEFT-Parameterized Random DAG Generator (A3) ---------------- */

DagHeftRandomConfig dag_heft_random_config_default(void)
{
    DagHeftRandomConfig cfg;
    cfg.num_tasks = 20;
    cfg.num_core_types = 2;
    cfg.alpha = 1.0;
    cfg.max_out_degree = 3;
    cfg.ccr = 1.0;
    cfg.beta = 0.5;
    cfg.min_avg_cost = 10.0;
    cfg.max_avg_cost = 50.0;
    cfg.speed_ratio = 0.0;
    cfg.comm_latency = 0.0;
    cfg.comm_bandwidth = 1.0;
    cfg.add_virtual_entry_exit = false;
    cfg.seed = 42;
    return cfg;
}

DagHeftRandomConfig dag_main_experiment_config(void)
{
    DagHeftRandomConfig cfg = dag_heft_random_config_default();
    cfg.num_tasks = 100;
    cfg.max_out_degree = 4;
    cfg.speed_ratio = 2.0;
    return cfg;
}

/*
 * One task's slowdown on a non-P type. The extra time (ratio - 1) is scaled by a factor
 * whose mean is 1.4, 1.0 or 0.6 by class. Classes are equally likely, so the overall mean
 * is the requested ratio.
 */
static double draw_slowdown(TaskClass tclass, double ratio, DagRng *rng)
{
    double mid = 1.0;
    if (tclass == TASK_COMPUTE_BOUND) {
        mid = 1.4;
    } else if (tclass == TASK_MEMORY_BOUND) {
        mid = 0.6;
    }
    return 1.0 + (ratio - 1.0) * dag_rng_uniform(rng, mid - 0.2, mid + 0.2);
}

static DAGStatus populate_heft_costs(DAG *dag, int start_id, int count,
                                     const DagHeftRandomConfig *cfg, DagRng *rng)
{
    double *costs = (double *)malloc((size_t)dag->num_core_types * sizeof(double));
    if (costs == NULL) {
        return DAG_ERR_ALLOC;
    }

    double lo_factor = 1.0 - 0.5 * cfg->beta;
    double hi_factor = 1.0 + 0.5 * cfg->beta;

    for (int offset = 0; offset < count; ++offset) {
        int id = start_id + offset;
        TaskClass tclass = (TaskClass)dag_rng_int(rng, TASK_GENERIC, TASK_MEMORY_BOUND);
        double avg_w = dag_rng_uniform(rng, cfg->min_avg_cost, cfg->max_avg_cost);

        for (int c = 0; c < dag->num_core_types; ++c) {
            double f = 1.0;
            if (cfg->speed_ratio < 1.0) {
                f = dag_rng_uniform(rng, lo_factor, hi_factor);
            } else if (c > 0) {
                f = draw_slowdown(tclass, cfg->speed_ratio, rng);
            }
            costs[c] = avg_w * f;
        }

        DAGStatus st = dag_set_task(dag, id, tclass, avg_w, -1.0, costs);
        if (st != DAG_OK) {
            free(costs);
            return st;
        }
    }

    free(costs);
    return DAG_OK;
}

DAG *dag_gen_heft_random(const DagHeftRandomConfig *cfg, DAGStatus *out_status)
{
    if (cfg == NULL || cfg->num_tasks <= 0 || cfg->num_tasks > MAX_RANDOM_TASKS ||
        cfg->num_core_types <= 0 || !isfinite(cfg->alpha) || cfg->alpha <= 0.0 ||
        cfg->max_out_degree < 1 || !isfinite(cfg->ccr) || cfg->ccr < 0.0 || !isfinite(cfg->beta) ||
        cfg->beta < 0.0 || cfg->beta >= 2.0 || !isfinite(cfg->min_avg_cost) ||
        cfg->min_avg_cost <= 0.0 || !isfinite(cfg->max_avg_cost) ||
        cfg->max_avg_cost < cfg->min_avg_cost || !isfinite(cfg->comm_latency) ||
        cfg->comm_latency < 0.0 || !isfinite(cfg->comm_bandwidth) || cfg->comm_bandwidth <= 0.0 ||
        !isfinite(cfg->speed_ratio) || cfg->speed_ratio < 0.0 ||
        (cfg->speed_ratio > 0.0 && cfg->speed_ratio < 1.0)) {
        set_out_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    int real_v = cfg->num_tasks;
    int base_id = cfg->add_virtual_entry_exit ? 1 : 0;
    int total_v = real_v + (cfg->add_virtual_entry_exit ? 2 : 0);

    DAG *dag = dag_create(total_v, cfg->num_core_types);
    if (dag == NULL) {
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    dag->seed = cfg->seed;

    char desc_buf[DAG_DESC_MAX_LEN];
    (void)snprintf(desc_buf, sizeof(desc_buf), "heft_rand_v%d_a%.2f_deg%d_ccr%.2f_b%.2f_s%llu",
                   real_v, cfg->alpha, cfg->max_out_degree, cfg->ccr, cfg->beta,
                   (unsigned long long)cfg->seed);
    if (cfg->speed_ratio >= 1.0) {
        (void)snprintf(desc_buf, sizeof(desc_buf), "main_v%d_a%.2f_deg%d_ccr%.2f_ep%.2f_s%llu",
                       real_v, cfg->alpha, cfg->max_out_degree, cfg->ccr, cfg->speed_ratio,
                       (unsigned long long)cfg->seed);
    }
    dag_set_desc(dag, desc_buf);

    DagRng rng;
    dag_rng_seed(&rng, cfg->seed);

    DAGStatus st = populate_heft_costs(dag, base_id, real_v, cfg, &rng);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    int *layer_start = (int *)malloc((size_t)(real_v + 1) * sizeof(int));
    int *layer_of = (int *)malloc((size_t)real_v * sizeof(int));
    int *mark = (int *)malloc((size_t)total_v * sizeof(int));
    if (layer_start == NULL || layer_of == NULL || mark == NULL) {
        free(layer_start);
        free(layer_of);
        free(mark);
        dag_destroy(dag);
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    for (int i = 0; i < total_v; ++i) {
        mark[i] = -1;
    }

    double avg_width = cfg->alpha * sqrt((double)real_v);
    if (avg_width < 1.0) {
        avg_width = 1.0;
    }
    if (avg_width > (double)real_v) {
        avg_width = (double)real_v;
    }
    double lo_w = avg_width * 0.5;
    double hi_w = avg_width * 1.5;
    if (lo_w < 1.0) {
        lo_w = 1.0;
    }
    if (hi_w < lo_w) {
        hi_w = lo_w;
    }

    int num_layers = 0;
    int assigned = 0;
    while (assigned < real_v) {
        int rem = real_v - assigned;
        int sz = (int)llround(dag_rng_uniform(&rng, lo_w, hi_w));
        if (sz < 1) {
            sz = 1;
        }
        if (num_layers == 0 && real_v >= 2 && sz >= rem && avg_width < (double)real_v) {
            sz = rem - 1;
        }
        if (sz > rem) {
            sz = rem;
        }
        layer_start[num_layers] = assigned;
        for (int idx = assigned; idx < assigned + sz; ++idx) {
            layer_of[idx] = num_layers;
        }
        assigned += sz;
        num_layers++;
    }
    layer_start[num_layers] = real_v;

    for (int L = 0; L < num_layers - 1; ++L) {
        int pool_start = layer_start[L + 1];
        int pool_end = real_v;
        int pool_sz = pool_end - pool_start;
        int max_k = (cfg->max_out_degree < pool_sz) ? cfg->max_out_degree : pool_sz;

        for (int idx = layer_start[L]; idx < layer_start[L + 1]; ++idx) {
            int src = base_id + idx;
            int deg = dag_rng_int(&rng, 1, max_k);
            if (deg == pool_sz) {
                for (int d_idx = pool_start; d_idx < pool_end; ++d_idx) {
                    int dst = base_id + d_idx;
                    mark[dst] = src;
                    st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                    if (st != DAG_OK) {
                        goto heft_rand_fail;
                    }
                }
            } else if (deg * 2 <= pool_sz) {
                for (int k = 0; k < deg; ++k) {
                    int dst;
                    do {
                        dst = base_id + dag_rng_int(&rng, pool_start, pool_end - 1);
                    } while (mark[dst] == src);
                    mark[dst] = src;
                    st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                    if (st != DAG_OK) {
                        goto heft_rand_fail;
                    }
                }
            } else {
                int need = deg;
                int rem_pool = pool_sz;
                for (int d_idx = pool_start; d_idx < pool_end && need > 0; ++d_idx) {
                    double prob = (double)need / (double)rem_pool;
                    if (dag_rng_uniform(&rng, 0.0, 1.0) < prob) {
                        int dst = base_id + d_idx;
                        mark[dst] = src;
                        st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                        if (st != DAG_OK) {
                            goto heft_rand_fail;
                        }
                        need--;
                    }
                    rem_pool--;
                }
            }
        }
    }

    for (int idx = layer_start[1]; idx < real_v; ++idx) {
        int dst = base_id + idx;
        if (dag->nodes[dst].in_degree == 0) {
            int up_end = layer_start[layer_of[idx]];
            int src = base_id + dag_rng_int(&rng, 0, up_end - 1);
            st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto heft_rand_fail;
            }
        }
    }

    st = scale_edges_to_ccr_model(dag, cfg->ccr, cfg->comm_latency, cfg->comm_bandwidth);
    if (st != DAG_OK) {
        goto heft_rand_fail;
    }

    if (cfg->add_virtual_entry_exit) {
        int v_entry = 0;
        int v_exit = total_v - 1;
        for (int i = base_id; i < base_id + real_v; ++i) {
            if (dag->nodes[i].in_degree == 0) {
                st = dag_add_edge(dag, v_entry, i, 0.0);
                if (st != DAG_OK) {
                    goto heft_rand_fail;
                }
            }
            if (dag->nodes[i].out_degree == 0) {
                st = dag_add_edge(dag, i, v_exit, 0.0);
                if (st != DAG_OK) {
                    goto heft_rand_fail;
                }
            }
        }
    }

    st = dag_kahn_sort(dag);
    if (st != DAG_OK) {
        goto heft_rand_fail;
    }

    free(layer_start);
    free(layer_of);
    free(mark);
    set_out_status(out_status, DAG_OK);
    return dag;

heft_rand_fail:
    free(layer_start);
    free(layer_of);
    free(mark);
    dag_destroy(dag);
    set_out_status(out_status, st);
    return NULL;
}

/* ---------------- Deterministic Structural Generators (Gaussian / FFT) ---------------- */

DAG *dag_gen_gaussian(int matrix_size, int num_core_types, double ccr, double heterogeneity,
                      uint64_t seed, DAGStatus *out_status)
{
    if (matrix_size < 2 || matrix_size > 20000 || num_core_types <= 0 || !isfinite(ccr) ||
        ccr < 0.0 || !isfinite(heterogeneity) || heterogeneity < 1.0) {
        set_out_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    int m = matrix_size;
    int num_tasks = (m * m + m - 2) / 2;

    DAG *dag = dag_create(num_tasks, num_core_types);
    if (dag == NULL) {
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    dag->seed = seed;

    char desc_buf[DAG_DESC_MAX_LEN];
    (void)snprintf(desc_buf, sizeof(desc_buf), "gaussian_m%d_ccr%.2f_seed%llu", m, ccr,
                   (unsigned long long)seed);
    dag_set_desc(dag, desc_buf);

    DagRng rng;
    dag_rng_seed(&rng, seed);

    DAGStatus st = populate_task_costs(dag, 0, num_tasks, 10.0, 50.0, heterogeneity, &rng);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    int stride = m + 1;
    int *id_table = (int *)malloc((size_t)stride * (size_t)stride * sizeof(int));
    if (id_table == NULL) {
        dag_destroy(dag);
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    for (int i = 0; i < stride * stride; ++i) {
        id_table[i] = -1;
    }

    int next_id = 0;
    for (int k = 1; k <= m - 1; ++k) {
        for (int j = k; j <= m; ++j) {
            id_table[k * stride + j] = next_id++;
        }
    }

    for (int k = 1; k <= m - 1; ++k) {
        int pivot = id_table[k * stride + k];
        for (int j = k + 1; j <= m; ++j) {
            int elim = id_table[k * stride + j];
            st = dag_add_edge(dag, pivot, elim, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto gauss_fail;
            }
        }
        if (k < m - 1) {
            int next_pivot_src = id_table[k * stride + (k + 1)];
            int next_pivot_dst = id_table[(k + 1) * stride + (k + 1)];
            st = dag_add_edge(dag, next_pivot_src, next_pivot_dst, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto gauss_fail;
            }
            for (int j = k + 2; j <= m; ++j) {
                int src = id_table[k * stride + j];
                int dst = id_table[(k + 1) * stride + j];
                st = dag_add_edge(dag, src, dst, dag_rng_uniform(&rng, 0.5, 1.5));
                if (st != DAG_OK) {
                    goto gauss_fail;
                }
            }
        }
    }

    free(id_table);
    st = scale_edges_to_ccr(dag, ccr);
    if (st == DAG_OK) {
        st = dag_kahn_sort(dag);
    }
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    set_out_status(out_status, DAG_OK);
    return dag;

gauss_fail:
    free(id_table);
    dag_destroy(dag);
    set_out_status(out_status, st);
    return NULL;
}

DAG *dag_gen_fft(int num_points, int num_core_types, double ccr, double heterogeneity,
                 uint64_t seed, DAGStatus *out_status)
{
    if (num_points < 2 || num_points > (1 << 20) || (num_points & (num_points - 1)) != 0 ||
        num_core_types <= 0 || !isfinite(ccr) || ccr < 0.0 || !isfinite(heterogeneity) ||
        heterogeneity < 1.0) {
        set_out_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    int p = 0;
    for (int tmp = num_points; tmp > 1; tmp >>= 1) {
        p++;
    }

    int upper_tasks = 2 * num_points - 1;
    int lower_tasks = num_points * p;
    int total_tasks = upper_tasks + lower_tasks;

    DAG *dag = dag_create(total_tasks, num_core_types);
    if (dag == NULL) {
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    dag->seed = seed;

    char desc_buf[DAG_DESC_MAX_LEN];
    (void)snprintf(desc_buf, sizeof(desc_buf), "fft_n%d_ccr%.2f_seed%llu", num_points, ccr,
                   (unsigned long long)seed);
    dag_set_desc(dag, desc_buf);

    DagRng rng;
    dag_rng_seed(&rng, seed);

    DAGStatus st = populate_task_costs(dag, 0, total_tasks, 10.0, 50.0, heterogeneity, &rng);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    /* Upper recursive binary decomposition tree. */
    for (int level = 0; level < p; ++level) {
        int level_start = (1 << level) - 1;
        int next_start = (1 << (level + 1)) - 1;
        int level_count = 1 << level;
        for (int i = 0; i < level_count; ++i) {
            int parent = level_start + i;
            int left = next_start + 2 * i;
            int right = left + 1;
            st = dag_add_edge(dag, parent, left, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto fft_fail;
            }
            st = dag_add_edge(dag, parent, right, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto fft_fail;
            }
        }
    }

    /* Lower butterfly computation stages. */
    for (int s = 0; s < p; ++s) {
        int prev_base = (s == 0) ? (num_points - 1) : (upper_tasks + (s - 1) * num_points);
        int cur_base = upper_tasks + s * num_points;
        int stride = 1 << (p - 1 - s);

        for (int i = 0; i < num_points; ++i) {
            int dst = cur_base + i;
            int src1 = prev_base + i;
            int src2 = prev_base + (i ^ stride);

            st = dag_add_edge(dag, src1, dst, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto fft_fail;
            }
            st = dag_add_edge(dag, src2, dst, dag_rng_uniform(&rng, 0.5, 1.5));
            if (st != DAG_OK) {
                goto fft_fail;
            }
        }
    }

    st = scale_edges_to_ccr(dag, ccr);
    if (st != DAG_OK) {
        goto fft_fail;
    }

    st = dag_kahn_sort(dag);
    if (st != DAG_OK) {
        goto fft_fail;
    }

    set_out_status(out_status, DAG_OK);
    return dag;

fft_fail:
    dag_destroy(dag);
    set_out_status(out_status, st);
    return NULL;
}

/* ---------------- Classic HEFT Paper 10-Node Benchmark ---------------- */

DAG *dag_gen_heft_example(DAGStatus *out_status)
{
    /* Topcuoglu, Hariri, Wu, IEEE TPDS 13(3), 2002, Fig. 1 & Table 1 */
    static const double w[10][3] = {
        {14.0, 16.0, 9.0},  /* n1 (id 0) */
        {13.0, 19.0, 18.0}, /* n2 (id 1) */
        {11.0, 13.0, 19.0}, /* n3 (id 2) */
        {13.0, 8.0, 17.0},  /* n4 (id 3) */
        {12.0, 13.0, 10.0}, /* n5 (id 4) */
        {13.0, 16.0, 9.0},  /* n6 (id 5) */
        {7.0, 15.0, 11.0},  /* n7 (id 6) */
        {5.0, 11.0, 14.0},  /* n8 (id 7) */
        {18.0, 12.0, 20.0}, /* n9 (id 8) */
        {21.0, 7.0, 16.0}   /* n10 (id 9) */
    };

    typedef struct {
        int src;
        int dst;
        double data;
    } HeftEdgeSpec;

    static const HeftEdgeSpec edges[] = {{0, 1, 18.0}, {0, 2, 12.0}, {0, 3, 9.0},  {0, 4, 11.0},
                                         {0, 5, 14.0}, {1, 7, 19.0}, {1, 8, 16.0}, {2, 6, 23.0},
                                         {3, 7, 27.0}, {3, 8, 23.0}, {4, 8, 13.0}, {5, 7, 15.0},
                                         {6, 9, 17.0}, {7, 9, 11.0}, {8, 9, 13.0}};

    DAG *dag = dag_create(10, 3);
    if (dag == NULL) {
        set_out_status(out_status, DAG_ERR_ALLOC);
        return NULL;
    }
    dag->seed = 0;
    dag_set_desc(dag, "heft_tpds2002_fig1_10nodes");

    for (int i = 0; i < 10; ++i) {
        double avg_w = (w[i][0] + w[i][1] + w[i][2]) / 3.0;
        DAGStatus st = dag_set_task(dag, i, TASK_GENERIC, avg_w, -1.0, w[i]);
        if (st != DAG_OK) {
            dag_destroy(dag);
            set_out_status(out_status, st);
            return NULL;
        }
    }

    int edge_count = (int)(sizeof(edges) / sizeof(edges[0]));
    for (int e = 0; e < edge_count; ++e) {
        DAGStatus st = dag_add_edge(dag, edges[e].src, edges[e].dst, edges[e].data);
        if (st != DAG_OK) {
            dag_destroy(dag);
            set_out_status(out_status, st);
            return NULL;
        }
    }

    DAGStatus st = dag_kahn_sort(dag);
    if (st != DAG_OK) {
        dag_destroy(dag);
        set_out_status(out_status, st);
        return NULL;
    }

    set_out_status(out_status, DAG_OK);
    return dag;
}
