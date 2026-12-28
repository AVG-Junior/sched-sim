#ifndef DAG_GEN_H
#define DAG_GEN_H

#include "dag.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Portable deterministic PRNG (splitmix64 seeding + xorshift64*) so identical
 * seeds yield identical graphs across Windows, Linux, and macOS.
 */
typedef struct DagRng {
    uint64_t state;
} DagRng;

void dag_rng_seed(DagRng *rng, uint64_t seed);
uint64_t dag_rng_next_u64(DagRng *rng);
double dag_rng_uniform(DagRng *rng, double lo, double hi);
int dag_rng_int(DagRng *rng, int lo, int hi);

/**
 * Configuration parameters for the layer-by-layer random DAG generator
 * (modeled after DAGGEN parameters).
 */
typedef struct DagRandomConfig {
    int num_tasks;               /**< Number of real tasks (1 .. INT_MAX - 2). */
    int num_core_types;          /**< Number of heterogeneous core types (>= 1). */
    double fat;                  /**< Width factor relative to sqrt(num_tasks), e.g., 0.5. */
    double regularity;           /**< Layer size uniformity in [0.0, 1.0]. */
    double density;              /**< Inter-layer edge probability/density in [0.0, 1.0]. */
    int jump;                    /**< Maximum layer span for directed edges (>= 1). */
    double ccr;                  /**< Target Communication-to-Computation Ratio (>= 0.0). */
    double min_workload;         /**< Minimum baseline task workload (> 0.0). */
    double max_workload;         /**< Maximum baseline task workload (>= min_workload). */
    double heterogeneity;        /**< Max core speed disparity factor (>= 1.0). */
    bool add_virtual_entry_exit; /**< Wraps roots/sinks with 2 zero-cost virtual nodes. */
    uint64_t seed;               /**< Fixed deterministic random seed. */
} DagRandomConfig;

/**
 * Configuration matching HEFT paper (Topcuoglu et al., TPDS 2002) parameters:
 * v, shape alpha, max_out_degree, CCR, heterogeneity beta, and B6 comm model.
 */
typedef struct DagHeftRandomConfig {
    int num_tasks;       /**< v: number of real tasks (1 .. INT_MAX - 2). */
    int num_core_types;  /**< Number of heterogeneous core types (>= 1). */
    double alpha;        /**< Shape parameter: width ~ alpha * sqrt(v), height ~ sqrt(v) / alpha. */
    int max_out_degree;  /**< Maximum out-degree sampled per non-sink node (>= 1). */
    double ccr;          /**< Target Communication-to-Computation Ratio (>= 0.0). */
    double beta;         /**< Heterogeneity factor in [0.0, 2.0): cost in w * (1 +/- beta/2). */
    double min_avg_cost; /**< Minimum task mean execution cost (> 0.0). */
    double max_avg_cost; /**< Maximum task mean execution cost (>= min_avg_cost). */
    /**
     * Mean E/P time ratio (>= 1.0), or 0.0 for the paper's cost model (default). When set,
     * beta is unused, min/max_avg_cost bound the P-core time (type 0), and every other
     * type is never faster than P. Compute-bound tasks slow down most, memory-bound least.
     */
    double speed_ratio;
    double comm_latency;         /**< B6 startup latency L (>= 0.0) used in CCR calibration. */
    double comm_bandwidth;       /**< B6 bandwidth (> 0.0) used in CCR calibration. */
    bool add_virtual_entry_exit; /**< Wraps roots/sinks with 2 zero-cost virtual nodes. */
    uint64_t seed;               /**< Fixed deterministic random seed. */
} DagHeftRandomConfig;

/**
 * Return a DagRandomConfig initialized with balanced default parameters.
 */
DagRandomConfig dag_random_config_default(void);

/**
 * Return a DagHeftRandomConfig initialized with HEFT-style defaults.
 */
DagHeftRandomConfig dag_heft_random_config_default(void);

/**
 * Settings of the main experiment: HEFT-shaped graph, 100 tasks, out-degree up to 4,
 * CCR 1, types {P, E} with E taking twice as long on average. Vary fields from here.
 */
DagHeftRandomConfig dag_main_experiment_config(void);

/**
 * Generate a layer-by-layer random DAG with a fixed seed.
 * If cfg->add_virtual_entry_exit is true, total tasks in the returned DAG is
 * cfg->num_tasks + 2 (index 0 = virtual entry, index num_tasks + 1 = virtual exit).
 */
DAG *dag_gen_random(const DagRandomConfig *cfg, DAGStatus *out_status);

/**
 * Generate a random DAG using HEFT paper parameters (v, alpha, out_degree,
 * CCR, beta, seed) and B6 (L, bw) communication CCR calibration. Set speed_ratio for
 * P/E cores: with beta alone, each type is drawn independently and P is often slower.
 *
 * Every edge that carries data costs at least L, so with comm_latency > 0 a CCR is only
 * possible if num_edges * L < ccr * (sum of mean task costs). Otherwise returns NULL with
 * DAG_ERR_INVALID_ARG: raise ccr or lower L. ccr = 0 is always valid: all edges carry
 * 0 bytes and cost nothing, not even L.
 */
DAG *dag_gen_heft_random(const DagHeftRandomConfig *cfg, DAGStatus *out_status);

/**
 * Generate a Gaussian Elimination task graph for matrix dimension m >= 2.
 * Total tasks = (m^2 + m - 2) / 2, total edges = m^2 - m - 1.
 */
DAG *dag_gen_gaussian(int matrix_size, int num_core_types, double ccr, double heterogeneity,
                      uint64_t seed, DAGStatus *out_status);

/**
 * Generate an FFT task graph for num_points = 2^p (power of two >= 2).
 * Total tasks = (2*N - 1) + N*log2(N), total edges = (2*N - 2) + 2*N*log2(N).
 */
DAG *dag_gen_fft(int num_points, int num_core_types, double ccr, double heterogeneity,
                 uint64_t seed, DAGStatus *out_status);

/**
 * Generate the classic 10-task, 3-processor benchmark DAG from Topcuoglu et al.
 * (IEEE TPDS 13(3), 2002, Fig. 1 / Table 1), with 0-based task IDs 0..9.
 */
DAG *dag_gen_heft_example(DAGStatus *out_status);

#ifdef __cplusplus
}
#endif

#endif /* DAG_GEN_H */
